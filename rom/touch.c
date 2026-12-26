/* SPDX-License-Identifier: MIT
 * MAX11803 direct-mode subset on the PSC3 SMBus.
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "ui/input.h"
#include "touch.h"

#define TYPE_TOUCH "medianav-touch"
#define STOP (1U << 29)
#define RESTART (1U << 28)

struct MediaNavTouch {
    SysBusDevice parent;
    qemu_irq irq;
    bool down;
    uint16_t x, y;
};

static const TypeInfo touch_types[] = {
    {
        .name = TYPE_TOUCH,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MediaNavTouch),
    },
};

DEFINE_TYPES(touch_types)

static void touch_event(DeviceState *dev, QemuConsole *src, QemuInputEvent *evt)
{
    MediaNavTouch *t = (MediaNavTouch *)dev;

    if (evt->type == INPUT_EVENT_KIND_ABS) {
        /* shortcut: use this CE image's inverse calibration until measured. */
        int v = CLAMP(evt->abs.value, INPUT_EVENT_ABS_MIN, INPUT_EVENT_ABS_MAX);
        if (evt->abs.axis == INPUT_AXIS_X) {
            t->y = 152 + v * 3800 / INPUT_EVENT_ABS_MAX;
        } else if (evt->abs.axis == INPUT_AXIS_Y) {
            t->x = 312 + v * 3480 / INPUT_EVENT_ABS_MAX;
        }
    } else if (evt->type == INPUT_EVENT_KIND_BTN &&
               evt->btn.button == INPUT_BUTTON_LEFT && t->down != evt->btn.down) {
        t->down = evt->btn.down;
        qemu_set_irq(t->irq, t->down);
    }
}

static const QemuInputHandler touch_handler = {
    .name = "Media Nav touch panel",
    .mask = INPUT_EVENT_MASK_ABS | INPUT_EVENT_MASK_BTN,
    .event = touch_event,
};

MediaNavTouch *medianav_touch_init(qemu_irq irq)
{
    DeviceState *dev = qdev_new(TYPE_TOUCH);
    MediaNavTouch *t = (MediaNavTouch *)dev;

    t->irq = irq;
    t->x = t->y = 2040;
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    qemu_input_handler_activate(qemu_input_handler_register(dev, &touch_handler));
    return t;
}

bool medianav_touch_down(const MediaNavTouch *t)
{
    return t->down;
}

bool medianav_touch_transfer(MediaNavTouch *t, const uint32_t *tx,
                             unsigned count, uint8_t rx[2], uint8_t *rx_count)
{
    if (count < 2 || tx[0] != 0x90) {
        return false;
    }
    if (count == 3 && (tx[1] >> 1) >= 1 && (tx[1] >> 1) <= 11 &&
        (tx[2] & ~255U) == STOP) {
        return true; /* Configuration writes only. */
    }
    if (count == 2) {
        /* Panel setup, then direct measurement on one axis. */
        return tx[1] == (STOP | 0xd2) || tx[1] == (STOP | 0xd6) ||
               tx[1] == (STOP | 0xf0) || tx[1] == (STOP | 0xf4);
    }
    if (count == 5 && tx[2] == 0x91 && tx[3] == 0 && tx[4] == STOP &&
        (tx[1] == (RESTART | 0xa5) || tx[1] == (RESTART | 0xa9))) {
        /* 12-bit sample, 2-bit measurement tag, 2-bit event tag. */
        uint16_t value = tx[1] == (RESTART | 0xa5) ? t->x << 4 : (t->y << 4) | 4;
        if (!t->down) {
            value |= 2;
        }
        rx[0] = value;
        rx[1] = value >> 8;
        *rx_count = 2;
        return true;
    }
    return false;
}
