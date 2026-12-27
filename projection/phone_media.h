/* SPDX-License-Identifier: MIT */
#pragma once

#include "pb.h"

/* Bit positions follow the dashboard actions from previous through navigation. */
enum { PHONE_KEY_COUNT = 4 };
extern const uint32_t phone_codes[PHONE_KEY_COUNT];
int phone_bindings(const uint8_t *message, size_t size);
int microphone_requested(const uint8_t *message, size_t size);
/* MediaPlaybackStatus.State or zero if the phone supplied no usable state. */
unsigned media_playback(const uint8_t *message, size_t size);
void aa_phone_key(unsigned slot, int down);
void plat_phone_keys(unsigned mask);
void plat_playback(unsigned state);
