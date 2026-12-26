/* SPDX-License-Identifier: MIT
 * Au13xx descriptor DMA for SD0 and the primary I2S output.
 */
#include "qemu/osdep.h"
#include "qemu/audio.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "system/memory.h"
#include "system/system.h"
#include "dma.h"

#define UART  0x10100000
#define SD    0x10600000
#define PSC2_TX 0x10a0201c
#define CHAN  0x14002000
#define DDMA  0x14003000

/* Single-stride, interrupting descriptors with valid-bit clearing. */
#define FROM_CARD 0x93fa1904
#define TO_CARD   0xbe8a1904
#define TO_PSC2   0xbf251904

struct MediaNavDma {
    MediaNavStorage *storage;
    uint8_t *ram;
    uint64_t ram_size;
    qemu_irq dma_line;
    uint32_t ddma[4], chan[16][3], cursor[16];

    Notifier cleanup;
    AudioBackend *backend;
    SWVoiceOut *voice;
    bool tx;
    unsigned channel;
    uint32_t next, offset, length;
    uint8_t pcm[4096];
};

MediaNavDma *medianav_dma_init(MemoryRegion *ram, MediaNavStorage *storage, qemu_irq irq)
{
    MediaNavDma *s = g_new0(MediaNavDma, 1);
    s->storage = storage;
    s->ram = memory_region_get_ram_ptr(ram);
    s->ram_size = memory_region_size(ram);
    s->dma_line = irq;
    s->ddma[3] = 0xffff;
    return s;
}

static void dma_irq(MediaNavDma *s)
{
    qemu_set_irq(s->dma_line, !!(s->ddma[1] & s->ddma[3]));
}

static void complete(MediaNavDma *s, unsigned channel, uint32_t next)
{
    uint8_t *d = s->ram + s->cursor[channel];
    stl_le_p(d, ldl_le_p(d) & ~(1U << 31));
    s->cursor[channel] = next << 5;
    s->ddma[1] |= 1U << channel;
    dma_irq(s);
}

static void play(void *opaque, int available)
{
    MediaNavDma *s = opaque;
    if (!s->tx && (!s->length || (s->chan[s->channel][0] & 1))) {
        /* Let the backend drain its last frames before suspending the voice. */
        if (available >= audio_be_get_buffer_size_out(s->backend, s->voice)) {
            audio_be_set_active_out(s->backend, s->voice, false);
        }
        return;
    }
    if (!s->length || available < 4) {
        return;
    }
    size_t count = MIN((unsigned)available, s->length - s->offset);
    s->offset += audio_be_write(s->backend, s->voice, s->pcm + s->offset, count & ~3U);
    if (s->offset == s->length) {
        s->length = 0;
        if (s->chan[s->channel][0] & 1) {
            complete(s, s->channel, s->next);
        }
    }
}

static void close_audio(Notifier *notifier, void *data)
{
    MediaNavDma *s = container_of(notifier, MediaNavDma, cleanup);
    audio_be_close_out(s->backend, s->voice);
}

bool medianav_dma_tx(MediaNavDma *s, bool enable)
{
    if (enable && !s->voice) {
        /* shortcut: use the observed CE output format until other rates are measured. */
        const audsettings format = {48000, 2, AUDIO_FORMAT_S16, false};
        s->backend = audio_get_default_audio_be(&error_fatal);
        s->voice = audio_be_open_out(s->backend, NULL, "PSC2", s, play, &format);
        if (!s->voice) {
            error_report("Could not open PSC2 playback");
            return false;
        }
        /* Closing the voice finalizes the WAV header on QEMU exit. */
        s->cleanup.notify = close_audio;
        qemu_add_exit_notifier(&s->cleanup);
    }
    s->tx = enable;
    if (enable) {
        audio_be_set_active_out(s->backend, s->voice, true);
    }
    return true;
}

/* The CE driver alternates descriptors. Complete one per acknowledged IRQ. */
static bool dma_request(MediaNavDma *s, unsigned channel)
{
    uint32_t *ch = s->chan[channel];
    uint32_t address = s->cursor[channel];
    if (!(ch[0] & 1) || (s->ddma[1] & (1U << channel)) ||
        (s->length && s->channel == channel)) {
        return true;
    }
    if (address > s->ram_size - 32 || (address & 31)) {
        return false;
    }
    uint8_t *d = s->ram + address;
    uint32_t cmd = ldl_le_p(d);
    uint32_t source = ldl_le_p(d + 8);
    unsigned src = (cmd >> 25) & 31;
    if (!(cmd >> 31) || (src < 8 && (src & 1) &&
        source == UART + ((src >> 1) << 12))) {
        return true; /* Vacant descriptor or UART waiting for input. */
    }
    uint32_t length = ldl_le_p(d + 4);
    uint32_t dest = ldl_le_p(d + 16);
    uint32_t next = ldl_le_p(d + 28);
    if (next >= (s->ram_size >> 5) || !length || length > s->ram_size) {
        return false;
    }
    if (cmd == TO_PSC2 && dest == PSC2_TX) {
        /* A new transmitter can replace the tail of a cancelled channel. */
        if ((s->length && (s->chan[s->channel][0] & 1)) ||
            (length & 3) || length > sizeof(s->pcm) || source > s->ram_size - length) {
            return false;
        }
        memcpy(s->pcm, s->ram + source, length);
        s->channel = channel;
        s->next = next;
        s->offset = 0;
        s->length = length;
        return true;
    }
    bool write = cmd == TO_CARD && dest == SD;
    bool read = cmd == FROM_CARD && source == SD + 4;
    if ((read || write) && !medianav_storage_pending(s->storage)) {
        return true;
    }
    if ((!read && !write) || (write ? source : dest) > s->ram_size - length ||
        !medianav_storage_transfer(s->storage, write, write ? s->ram + source : NULL,
                                   dest, length)) {
        error_report("DMA %u cmd %#x length %#x source %#x destination %#x",
                     channel, cmd, length, source, dest);
        return false;
    }
    complete(s, channel, next);
    return true;
}

bool medianav_dma_read(MediaNavDma *s, uint64_t addr, uint32_t *value)
{
    if (addr >= DDMA && addr < DDMA + sizeof(s->ddma)) {
        *value = s->ddma[(addr - DDMA) / 4];
    } else if (addr >= CHAN && addr < DDMA) {
        unsigned n = (addr - CHAN) >> 8;
        uint32_t *ch = s->chan[n];
        switch (addr & 255) {
        case 0: case 4: case 8:
            *value = ch[(addr & 255) / 4];
            break;
        case 0x10:
            *value = (s->ddma[1] >> n) & 1;
            break;
        case 0x14:
            *value = !(ch[0] & 1); /* Halted only when disabled. */
            break;
        case 0x18:
            *value = 0;
            break;
        default:
            return false;
        }
    } else {
        return false;
    }
    return true;
}

bool medianav_dma_write(MediaNavDma *s, uint64_t addr, uint32_t value)
{
    switch (addr) {
    case DDMA: case DDMA + 8: case DDMA + 12:
        s->ddma[(addr - DDMA) / 4] = value;
        dma_irq(s);
        return true;
    }
    if (addr >= CHAN && addr < DDMA) {
        unsigned n = (addr - CHAN) >> 8;
        uint32_t *ch = s->chan[n];
        switch (addr & 255) {
        case 0: case 4: case 8:
            /* A disabled channel can drain the local PCM copy without touching RAM. */
            if (n == s->channel && ((addr & 255) == 4 ||
                ((addr & 255) == 0 && (value & 1) && !(ch[0] & 1)))) {
                s->length = 0;
            }
            ch[(addr & 255) / 4] = value;
            if (!(ch[0] & 1) || (addr & 255) == 4) {
                s->cursor[n] = ch[1];
            }
            return true;
        case 0x0c:
            return dma_request(s, n);
        case 0x10:
            if (!(value & 1) && (s->ddma[1] & (1U << n))) {
                s->ddma[1] &= ~(1U << n);
                dma_irq(s);
                return dma_request(s, n);
            }
            return true;
        case 0x14:
            return true;
        }
    }
    return false;
}
