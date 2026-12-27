/* SPDX-License-Identifier: MIT
 * Au13xx descriptor DMA for SD0, the primary I2S controller and PSC0.
 */
#include "qemu/osdep.h"
#include "qemu/audio.h"
#include "chardev/char-fe.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "system/runstate.h"
#include "system/system.h"
#include "dma.h"

#define UART  0x10100000
#define SD    0x10600000
#define PSC0_DATA 0x10a0001c
#define PSC2_DATA 0x10a0201c
#define CHAN  0x14002000
#define DDMA  0x14003000

/* Single-stride, interrupting descriptors with valid-bit clearing. */
#define FROM_CARD 0x93fa1904
#define TO_CARD   0xbe8a1904
#define TO_PSC2   0xbf251904
#define FROM_PSC2 0xa7f51904
#define TO_PSC0   0xbee51904
#define FROM_PSC0 0x9ff51904

/* PSC0 runs at 8,000 frames of 4 bytes per second. */
#define PSC0_NS_PER_BYTE (NANOSECONDS_PER_SECOND / (8000 * 4))

/* One PSC0 direction, a descriptor that completes on the sample clock. */
typedef struct {
    QEMUTimer *timer;
    bool run;
    unsigned channel;
    uint32_t length, next;
    int64_t end, left;
} Psc0Stream;

struct MediaNavDma {
    MediaNavStorage *storage;
    uint8_t *ram;
    uint64_t ram_size;
    qemu_irq dma_line;
    uint32_t ddma[4], chan[16][3], cursor[16];

    Notifier cleanup;
    AudioBackend *backend;
    SWVoiceOut *voice;
    unsigned tx_rate, voice_rate, channel;
    int64_t play_end, tail_end;
    uint32_t next, offset, length;
    uint8_t pcm[4096], tail[4096];
    uint32_t tail_left;

    QEMUTimer *capture;
    int64_t rx_end;
    bool mic_tone;
    unsigned rx_rate, rx_channel, phase, frames;
    uint32_t rx_dest, rx_length, rx_next;

    Psc0Stream psc0_tx, psc0_rx;
    CharFrontend psc0_sink;
    unsigned psc0_phase, psc0_frames;
    uint32_t psc0_dest;
    uint8_t psc0_pcm[4096];
};

static void record(void *opaque);
static void psc0_tx_done(void *opaque);
static void psc0_rx_done(void *opaque);

MediaNavDma *medianav_dma_init(MemoryRegion *ram, MediaNavStorage *storage,
                               qemu_irq irq, bool mic_tone)
{
    MediaNavDma *s = g_new0(MediaNavDma, 1);
    Chardev *sink = qemu_chr_find("psc0-tx");
    if (sink && !object_dynamic_cast(OBJECT(sink), TYPE_CHARDEV_FILE)) {
        error_report("psc0-tx requires a file chardev");
        exit(1);
    }
    s->capture = timer_new_ns(QEMU_CLOCK_VIRTUAL, record, s);
    s->psc0_tx.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, psc0_tx_done, s);
    s->psc0_rx.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, psc0_rx_done, s);
    /* Playback is discarded unless a "psc0-tx" chardev exists. */
    qemu_chr_fe_init(&s->psc0_sink, sink, &error_fatal);
    s->mic_tone = mic_tone;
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

/* Squares at hz on the right and ratio * hz on the left expose swaps and mixing. */
static void mic_tones(uint8_t *samples, uint32_t length, unsigned rate, unsigned hz,
                      unsigned ratio, unsigned *phase, unsigned *frames, unsigned block)
{
    for (unsigned i = 0; i < length; i += 4) {
        /* Number the blocks so loss or replay survives the CE mono mix. */
        int tag = block ? ((*frames)++ / block % 64) * 16 : 0;
        bool left = *phase * ratio % (2 * rate) < rate;
        stw_le_p(samples + i, tag + (left ? 8192 : -8192));
        stw_le_p(samples + i + 2, tag + (*phase < rate ? 4096 : -4096));
        *phase = (*phase + 2 * hz) % (2 * rate);
    }
}

static void record(void *opaque)
{
    MediaNavDma *s = opaque;
    uint8_t samples[sizeof(s->pcm)] = {0};
    if (s->mic_tone) {
        mic_tones(samples, s->rx_length, s->rx_rate, 500, 2, &s->phase, &s->frames,
                  s->rx_rate == 48000 ? 3072 : 0);
    }
    if (address_space_write(&address_space_memory, s->rx_dest, MEMTXATTRS_UNSPECIFIED,
                            samples, s->rx_length) != MEMTX_OK) {
        error_report("PSC2 capture DMA failed");
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_SHUTDOWN, 2);
        return;
    }
    s->rx_length = 0;
    complete(s, s->rx_channel, s->rx_next);
}

/* Carry the sample clock across an IRQ acknowledgement shorter than one block. */
static int64_t sample_start(int64_t end, int64_t duration)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    return end && now - end < duration ? end : now;
}

void medianav_dma_rx(MediaNavDma *s, unsigned rate)
{
    s->rx_rate = rate;
    if (!rate) {
        timer_del(s->capture);
        s->rx_end = 0;
        s->phase = s->frames = 0;
    } else if (s->rx_length && !timer_pending(s->capture)) {
        /* CE receives stereo frames even when waveIn requests mono. */
        int64_t delay = (int64_t)s->rx_length * NANOSECONDS_PER_SECOND / (rate * 4);
        s->rx_end = sample_start(s->rx_end, delay) + delay;
        timer_mod_ns(s->capture, s->rx_end);
    }
}

static void psc0_arm(Psc0Stream *p, int64_t start)
{
    p->end = start + p->left;
    timer_mod_ns(p->timer, p->end);
}

static void psc0_queue(Psc0Stream *p, unsigned channel, uint32_t length, uint32_t next,
                       bool chained)
{
    if (!chained || p->channel != channel) {
        p->end = 0;
    }
    p->channel = channel;
    p->length = length;
    p->next = next;
    p->left = length * PSC0_NS_PER_BYTE;
    if (p->run) {
        psc0_arm(p, sample_start(p->end, p->left));
    }
}

static void psc0_cancel(Psc0Stream *p)
{
    timer_del(p->timer);
    p->length = 0;
    p->end = 0;
}

static void psc0_finish(MediaNavDma *s, Psc0Stream *p)
{
    p->length = 0;
    complete(s, p->channel, p->next);
}

static void psc0_tx_done(void *opaque)
{
    MediaNavDma *s = opaque;
    uint32_t length = s->psc0_tx.length;
    if (qemu_chr_fe_backend_connected(&s->psc0_sink) &&
        qemu_chr_fe_write(&s->psc0_sink, s->psc0_pcm, length) != (int)length) {
        error_report("PSC0 playback capture write failed");
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_SHUTDOWN, 2);
        return;
    }
    psc0_finish(s, &s->psc0_tx);
}

static void psc0_rx_done(void *opaque)
{
    MediaNavDma *s = opaque;
    uint8_t samples[sizeof(s->psc0_pcm)] = {0};
    if (s->mic_tone) {
        /* 2 kHz left and 250 Hz right differ from PSC2. Blocks of 64 frames. */
        mic_tones(samples, s->psc0_rx.length, 8000, 250, 8, &s->psc0_phase,
                  &s->psc0_frames, 64);
    }
    if (address_space_write(&address_space_memory, s->psc0_dest, MEMTXATTRS_UNSPECIFIED,
                            samples, s->psc0_rx.length) != MEMTX_OK) {
        error_report("PSC0 capture DMA failed");
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_SHUTDOWN, 2);
        return;
    }
    psc0_finish(s, &s->psc0_rx);
}

void medianav_dma_psc0(MediaNavDma *s, bool rx, bool run)
{
    Psc0Stream *p = rx ? &s->psc0_rx : &s->psc0_tx;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (run != p->run && p->length) {
        if (run) {
            psc0_arm(p, now);
        } else {
            p->left = MAX(p->end - now, 0);
            timer_del(p->timer);
        }
    }
    if (!run) {
        p->end = 0;
        if (rx) {
            s->psc0_phase = s->psc0_frames = 0;
        }
    }
    p->run = run;
}

static void start_voice(void *opaque);

static int64_t playback_ns(MediaNavDma *s, unsigned bytes)
{
    return (int64_t)bytes * NANOSECONDS_PER_SECOND / (4 * s->voice_rate);
}

static void play(void *opaque, int available)
{
    MediaNavDma *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (s->tail_left) {
        if (available < 4) {
            return;
        }
        size_t count = MIN((unsigned)available & ~3U, s->tail_left);
        size_t wrote = audio_be_write(s->backend, s->voice,
                                      s->tail + sizeof(s->tail) - s->tail_left, count);
        if (wrote) {
            s->tail_end = MAX(now, s->tail_end) + playback_ns(s, wrote);
        }
        s->tail_left -= wrote;
        if (s->tail_left) {
            return;
        }
        available -= wrote;
    }
    if (s->tx_rate != s->voice_rate) {
        /* QEMU can reserve up to one output frame of input at an 8 kHz sink. */
        int reserve = 4 * DIV_ROUND_UP(s->voice_rate, 8000);
        if (available >= audio_be_get_buffer_size_out(s->backend, s->voice) - reserve) {
            audio_be_set_active_out(s->backend, s->voice, false);
            if (s->tx_rate) {
                /* Reopen only after leaving the mixer callback. */
                aio_bh_schedule_oneshot(qemu_get_aio_context(), start_voice, s);
            }
        }
        return;
    }
    if (!s->length) {
        return;
    }
    if (s->offset < s->length && available >= 4) {
        size_t count = MIN((unsigned)available, s->length - s->offset);
        size_t wrote = audio_be_write(s->backend, s->voice, s->pcm + s->offset, count & ~3U);
        if (!s->offset && wrote) {
            s->play_end = MAX(now, MAX(s->tail_end, s->play_end)) + playback_ns(s, s->length);
            s->tail_end = 0;
        }
        s->offset += wrote;
    }
    /* SDL drains in host time. Keep at most two mixer ticks of lead in guest time. */
    if (s->offset == s->length && now + 20 * SCALE_MS >= s->play_end) {
        s->length = 0;
        complete(s, s->channel, s->next);
    }
}

static void close_audio(Notifier *notifier, void *data)
{
    MediaNavDma *s = container_of(notifier, MediaNavDma, cleanup);
    audio_be_close_out(s->backend, s->voice);
}

static void start_voice(void *opaque)
{
    MediaNavDma *s = opaque;
    if (!s->tx_rate || (s->voice && audio_be_is_active_out(s->backend, s->voice))) {
        return;
    }
    if (!s->backend) {
        s->backend = audio_get_default_audio_be(&error_fatal);
        /* Closing the voice finalizes the WAV header on QEMU exit. */
        s->cleanup.notify = close_audio;
        qemu_add_exit_notifier(&s->cleanup);
    }
    const audsettings format = {s->tx_rate, 2, AUDIO_FORMAT_S16, false};
    s->voice = audio_be_open_out(s->backend, s->voice, "PSC2", s, play, &format);
    if (!s->voice) {
        error_report("Could not open PSC2 playback at %u Hz", s->tx_rate);
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_SHUTDOWN, 2);
        return;
    }
    s->voice_rate = s->tx_rate;
    audio_be_set_active_out(s->backend, s->voice, true);
}

void medianav_dma_tx(MediaNavDma *s, unsigned rate)
{
    /* A cancelled tail can drain only at its original rate. */
    if (rate && rate != s->voice_rate) {
        s->tail_left = 0;
        s->tail_end = 0;
    }
    /* While paused, keep the remaining time on the current descriptor. */
    if (!rate && s->tx_rate) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        s->play_end = s->length ? MAX(s->play_end - now, 0) : 0;
    } else if (rate && !s->tx_rate && s->play_end) {
        s->play_end += qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    s->tx_rate = rate;
    start_voice(s);
}

static bool psc0_buffer(MediaNavDma *s, uint32_t address, uint32_t length)
{
    return !((address | length) & 3) && length <= sizeof(s->psc0_pcm) &&
           address <= s->ram_size - length;
}

/* The CE driver alternates descriptors. Complete one per acknowledged IRQ. */
static bool dma_request(MediaNavDma *s, unsigned channel, bool chained)
{
    uint32_t *ch = s->chan[channel];
    uint32_t address = s->cursor[channel];
    if (!(ch[0] & 1) || (s->ddma[1] & (1U << channel)) ||
        (s->length && s->channel == channel) ||
        (s->rx_length && s->rx_channel == channel) ||
        (s->psc0_tx.length && s->psc0_tx.channel == channel) ||
        (s->psc0_rx.length && s->psc0_rx.channel == channel)) {
        return true;
    }
    if (address > s->ram_size - 32 || (address & 31)) {
        return false;
    }
    uint8_t *d = s->ram + address;
    uint32_t cmd = ldl_le_p(d);
    uint32_t source = ldl_le_p(d + 8);
    unsigned src = (cmd >> 25) & 31;
    if (channel == s->rx_channel && cmd != FROM_PSC2) {
        s->rx_end = 0;
    }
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
    if (cmd == FROM_PSC2 && source == PSC2_DATA) {
        if (s->rx_length || (length & 3) || length > sizeof(s->pcm) ||
            dest > s->ram_size - length) {
            return false;
        }
        if (!chained || s->rx_channel != channel) {
            s->rx_end = 0;
        }
        s->rx_channel = channel;
        s->rx_dest = dest;
        s->rx_length = length;
        s->rx_next = next;
        medianav_dma_rx(s, s->rx_rate);
        return true;
    }
    if (cmd == TO_PSC2 && dest == PSC2_DATA) {
        if (s->length || (length & 3) || length > sizeof(s->pcm) ||
            source > s->ram_size - length) {
            return false;
        }
        memcpy(s->pcm, s->ram + source, length);
        s->channel = channel;
        s->next = next;
        s->offset = 0;
        s->length = length;
        return true;
    }
    if (cmd == TO_PSC0 && dest == PSC0_DATA) {
        if (s->psc0_tx.length || !psc0_buffer(s, source, length)) {
            return false;
        }
        memcpy(s->psc0_pcm, s->ram + source, length);
        psc0_queue(&s->psc0_tx, channel, length, next, chained);
        return true;
    }
    if (cmd == FROM_PSC0 && source == PSC0_DATA) {
        if (s->psc0_rx.length || !psc0_buffer(s, dest, length)) {
            return false;
        }
        s->psc0_dest = dest;
        psc0_queue(&s->psc0_rx, channel, length, next, chained);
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
            ch[(addr & 255) / 4] = value;
            if (!(ch[0] & 1) || (addr & 255) == 4) {
                s->cursor[n] = ch[1];
                if (n == s->channel) {
                    /* Detach one final PCM copy from its cancelled descriptor. */
                    if ((addr & 255) == 0 && s->tx_rate && s->tx_rate == s->voice_rate &&
                        !s->tail_left && s->length) {
                        s->tail_left = s->length - s->offset;
                        /* The clock already includes the part handed to the mixer. */
                        if (s->offset) {
                            s->tail_end = s->play_end - playback_ns(s, s->tail_left);
                        } else {
                            s->tail_end = MAX(s->tail_end, s->play_end);
                        }
                        memcpy(s->tail + sizeof(s->tail) - s->tail_left,
                               s->pcm + s->offset, s->tail_left);
                    }
                    s->length = 0;
                    s->play_end = 0;
                }
                if (n == s->rx_channel) {
                    timer_del(s->capture);
                    s->rx_end = 0;
                    s->rx_length = 0;
                }
                if (n == s->psc0_tx.channel) {
                    psc0_cancel(&s->psc0_tx);
                }
                if (n == s->psc0_rx.channel) {
                    psc0_cancel(&s->psc0_rx);
                }
            }
            return true;
        case 0x0c:
            return dma_request(s, n, false);
        case 0x10:
            if (!(value & 1) && (s->ddma[1] & (1U << n))) {
                s->ddma[1] &= ~(1U << n);
                dma_irq(s);
                return dma_request(s, n, true);
            }
            return true;
        case 0x14:
            return true;
        }
    }
    return false;
}
