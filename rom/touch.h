/* SPDX-License-Identifier: MIT */
#ifndef MEDIANAV_TOUCH_H
#define MEDIANAV_TOUCH_H

#include "qemu/typedefs.h"

typedef struct MediaNavTouch MediaNavTouch;

MediaNavTouch *medianav_touch_init(qemu_irq irq);
bool medianav_touch_down(const MediaNavTouch *touch);
bool medianav_touch_transfer(MediaNavTouch *touch, const uint32_t *tx,
                             unsigned count, uint8_t rx[2], uint8_t *rx_count);

#endif
