/* SPDX-License-Identifier: MIT
 * Alchemy register layout backed by QEMU's 16550A.
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/char/serial.h"
#include "uart.h"

/* Inferred from the CE divisor 0x35b at 9600 baud. */
#define BAUD_BASE (132000000 / 16)

struct MediaNavUart {
    SerialState *port;
    Chardev *sink;
    uint8_t enable, fcr;
};

MediaNavUart *medianav_uart_init(qemu_irq irq)
{
    MediaNavUart *u = g_new0(MediaNavUart, 1);
    DeviceState *dev = qdev_new(TYPE_SERIAL);

    u->port = SERIAL(dev);
    u->port->irq = irq;
    u->sink = qemu_chardev_new(NULL, TYPE_CHARDEV_NULL, NULL, NULL, &error_fatal);
    qdev_prop_set_chr(dev, "chardev", u->sink);
    qdev_prop_set_uint32(dev, "baudbase", BAUD_BASE);
    qdev_realize_and_unref(dev, NULL, &error_fatal);
    return u;
}

bool medianav_uart_read(MediaNavUart *u, unsigned offset, uint32_t *value)
{
    SerialState *s = u->port;
    switch (offset) {
    case 0x00: *value = serial_io_ops.read(s, 0, 1); break;
    case 0x08: *value = serial_io_ops.read(s, 1, 1); break;
    case 0x0c: *value = serial_io_ops.read(s, 2, 1); break;
    case 0x10: *value = u->fcr; break;
    case 0x14: case 0x18: case 0x1c: case 0x20:
        *value = serial_io_ops.read(s, offset / 4 - 2, 1);
        break;
    case 0x28: *value = s->divider; break;
    case 0x100: *value = u->enable; break;
    default: return false;
    }
    return true;
}

bool medianav_uart_write(MediaNavUart *u, unsigned offset, uint32_t value)
{
    SerialState *s = u->port;
    uint8_t lcr = s->lcr;
    switch (offset) {
    case 0x04: case 0x08:
        if (u->enable == 3) {
            serial_io_ops.write(s, offset / 4 - 1, value & 255, 1);
        }
        break;
    case 0x10:
        u->fcr = value & 0xf9; /* RX and TX reset bits self-clear. */
        serial_io_ops.write(s, 2, value & 255, 1);
        break;
    case 0x14: serial_io_ops.write(s, 3, value & 0x7f, 1); break;
    case 0x18: serial_io_ops.write(s, 4, value & 255, 1); break;
    case 0x28:
        /* The guest writes a separate divisor. Only the 16550 needs DLAB. */
        serial_io_ops.write(s, 3, lcr | 0x80, 1);
        serial_io_ops.write(s, 0, value & 255, 1);
        serial_io_ops.write(s, 1, value >> 8 & 255, 1);
        serial_io_ops.write(s, 3, lcr, 1);
        break;
    case 0x100:
        u->enable = value & 3;
        if (u->enable != 3) {
            serial_io_ops.write(s, 1, 0, 1);
            serial_io_ops.write(s, 2, 6, 1);
            serial_io_ops.read(s, 5, 1);
            u->fcr = 0;
        }
        break;
    default: return false;
    }
    return true;
}

void medianav_uart_receive(MediaNavUart *u, unsigned baud, uint8_t byte)
{
    SerialState *s = u->port;
    unsigned speed = s->divider ? BAUD_BASE / s->divider : 0;
    /* shortcut: drop mismatched 8N1 frames until framing errors are modelled. */
    if (u->enable == 3 && s->lcr == 3 && !(s->mcr & 0x10) &&
        speed >= baud * 97 / 100 && speed <= baud * 103 / 100) {
        /* No flow control. Let the serial FIFO report overrun if CE falls behind. */
        qemu_chr_be_write(u->sink, &byte, 1);
    }
}
