/* SPDX-License-Identifier: MIT */
#pragma once

#include "pb.h"

/* Bit positions and button slots are previous, play/pause, next. */
extern const uint8_t media_codes[3];
int media_bindings(const uint8_t *message, size_t size);
/* MediaPlaybackStatus.State or zero if the phone supplied no usable state. */
unsigned media_playback(const uint8_t *message, size_t size);
void aa_media_key(unsigned slot, int down);
void plat_media_keys(unsigned mask);
void plat_playback(unsigned state);
