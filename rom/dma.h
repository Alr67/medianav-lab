/* SPDX-License-Identifier: MIT */
#ifndef MEDIANAV_DMA_H
#define MEDIANAV_DMA_H

#include "storage.h"

typedef struct MediaNavDma MediaNavDma;

MediaNavDma *medianav_dma_init(MemoryRegion *ram, MediaNavStorage *storage,
                               qemu_irq irq, bool mic_tone);
bool medianav_dma_read(MediaNavDma *s, uint64_t addr, uint32_t *value);
bool medianav_dma_write(MediaNavDma *s, uint64_t addr, uint32_t value);
void medianav_dma_tx(MediaNavDma *s, unsigned rate);
void medianav_dma_rx(MediaNavDma *s, unsigned rate);
void medianav_dma_psc0(MediaNavDma *s, bool rx, bool run);

#endif
