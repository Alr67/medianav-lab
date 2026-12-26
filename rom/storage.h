/* SPDX-License-Identifier: MIT */
#ifndef MEDIANAV_STORAGE_H
#define MEDIANAV_STORAGE_H

#include "qemu/typedefs.h"

typedef struct MediaNavStorage MediaNavStorage;

MediaNavStorage *medianav_storage_init(qemu_irq sd_line);
bool medianav_storage_pending(MediaNavStorage *s);
bool medianav_storage_transfer(MediaNavStorage *s, bool write, uint8_t *source,
                               uint32_t dest, uint32_t length);
bool medianav_storage_read(MediaNavStorage *s, uint64_t addr, uint32_t *value);
bool medianav_storage_write(MediaNavStorage *s, uint64_t addr, uint32_t value);

#endif
