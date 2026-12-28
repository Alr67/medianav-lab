/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>

void controller_tx(const uint8_t *bytes, size_t count);

size_t controller_reply(uint8_t *bytes, size_t count);
size_t controller_dma_receive(void *dma, const uint8_t *bytes, size_t count);
void controller_reply_delivered(size_t count);
