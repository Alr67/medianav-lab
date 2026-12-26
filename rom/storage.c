/* SPDX-License-Identifier: MIT
 * Au13xx SD0, backed by QEMU's eMMC card.
 */
#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/option.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/sd/sd.h"
#include "system/address-spaces.h"
#include "system/blockdev.h"
#include "qapi/error.h"
#include "storage.h"

#define SD    0x10600000
#define DATA_DONE (1U << 18)
#define DATA_READY 0x10000400
#define IRQ_ENABLE (1U << 15)

struct MediaNavStorage {
    SysBusDevice parent;
    SDBus *bus;
    qemu_irq sd_line;
    uint32_t sd[15], remaining;
};

static const TypeInfo storage_types[] = {
    {
        .name = "au13xx-storage",
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MediaNavStorage),
    },
};

DEFINE_TYPES(storage_types)

MediaNavStorage *medianav_storage_init(qemu_irq sd_line)
{
    DriveInfo *drive = drive_get(IF_SD, 0, 0);
    DeviceState *host = qdev_new("au13xx-storage");
    MediaNavStorage *s = (MediaNavStorage *)host;

    s->sd_line = sd_line;
    s->bus = SD_BUS(qbus_new(TYPE_SD_BUS, host, "sd-bus"));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(host), &error_fatal);
    if (drive) {
        if (g_strcmp0(qemu_opt_get(drive->opts, "snapshot"), "on")) {
            error_report("medianav requires snapshot=on for the eMMC drive");
            exit(1);
        }
        DeviceState *card = qdev_new(TYPE_EMMC);
        qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(drive),
                                &error_fatal);
        qdev_realize_and_unref(card, BUS(s->bus), &error_fatal);
    }
    return s;
}

static void sd_irq(MediaNavStorage *s)
{
    uint32_t *status = &s->sd[6];
    uint32_t mask = s->sd[2];

    if (s->remaining && sdbus_data_ready(s->bus)) {
        *status |= DATA_READY;
    } else {
        *status &= ~DATA_READY;
    }
    bool pending = (mask & IRQ_ENABLE) && (mask & *status & 0xf0400);
    *status = (*status & ~IRQ_ENABLE) | (pending ? IRQ_ENABLE : 0);
    qemu_set_irq(s->sd_line, pending);
}

bool medianav_storage_pending(MediaNavStorage *s)
{
    return s->remaining != 0;
}

bool medianav_storage_transfer(MediaNavStorage *s, bool write, uint8_t *source,
                               uint32_t dest, uint32_t length)
{
    if (!length || (length & 511) || length > 16384 || (s->remaining & 511) ||
        (write ? !sdbus_receive_ready(s->bus) : !sdbus_data_ready(s->bus))) {
        return false;
    }
    /* A final DMA buffer can be larger than the last block group. */
    length = MIN(length, s->remaining);
    if (write) {
        sdbus_write_data(s->bus, source, length);
    } else {
        uint8_t buf[16384];
        sdbus_read_data(s->bus, buf, length);
        if (address_space_write(&address_space_memory, dest,
                                MEMTXATTRS_UNSPECIFIED, buf, length) != MEMTX_OK) {
            return false;
        }
    }
    s->remaining -= length;
    if (!s->remaining) {
        s->sd[6] |= DATA_DONE;
    }
    sd_irq(s);
    return true;
}

static void sd_command(MediaNavStorage *s, uint32_t value)
{
    SDRequest req = {.cmd = (value >> 8) & 63, .arg = s->sd[9]};
    uint8_t resp[16] = {0};
    size_t len = sdbus_do_command(s->bus, &req, resp, sizeof(resp));

    if (sdbus_data_ready(s->bus) || sdbus_receive_ready(s->bus)) {
        unsigned block = (s->sd[5] & 2047) + 1;
        s->remaining = block * (((s->sd[5] >> 16) & 511) + 1);
    } else {
        s->remaining = 0;
    }
    if (len == 4) {
        s->sd[13] = ldl_be_p(resp);
        s->sd[12] = req.cmd;
    } else if (len == 16) {
        /* Long responses carry a header byte and omit the final CRC byte. */
        s->sd[10] = ldl_be_p(resp) >> 8;
        for (int i = 1; i < 4; ++i) {
            s->sd[10 + i] = ldl_be_p(resp + i * 4 - 1);
        }
    }
    s->sd[6] |= (!len && (value & 0xff0000)) ? 0x20000 : 0x10000;
    sd_irq(s);
}

bool medianav_storage_read(MediaNavStorage *s, uint64_t addr, uint32_t *value)
{
    if (addr == SD + 4 && s->remaining && sdbus_data_ready(s->bus)) {
        *value = sdbus_read_byte(s->bus);
        if (!--s->remaining || !sdbus_data_ready(s->bus)) {
            s->remaining = 0;
            s->sd[6] |= DATA_DONE;
            sd_irq(s);
        }
    } else if (addr >= SD + 8 && addr < SD + sizeof(s->sd)) {
        *value = s->sd[(addr - SD) / 4];
        if (addr == SD + 0x18) {
            *value |= 0x03000000; /* Empty transmit FIFO. */
        }
    } else {
        return false;
    }
    return true;
}

bool medianav_storage_write(MediaNavStorage *s, uint64_t addr, uint32_t value)
{
    switch (addr) {
    case SD + 0x0c: case SD + 0x10: case SD + 0x14:
    case SD + 0x24: case SD + 0x38:
        s->sd[(addr - SD) / 4] = value;
        return true;
    case SD + 0x08:
        s->sd[2] = value;
        sd_irq(s);
        return true;
    case SD + 0x18:
        s->sd[6] &= ~value;
        sd_irq(s);
        return true;
    case SD + 0x20:
        s->sd[8] = value & ~1;
        if (value & 1) {
            sd_command(s, value);
        }
        return true;
    }
    return false;
}
