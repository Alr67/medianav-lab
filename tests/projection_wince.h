/* SPDX-License-Identifier: MIT */
#pragma once
#include "aa.h"

enum { LAB_FRAME = 0x8001 };
int projection_start(void *window);
int projection_draw(unsigned short *pixels);
int projection_touch(int action, int x, int y);
void projection_night(int enabled);
void projection_volume(void);
void projection_media(unsigned slot);
void projection_resume(void);
void projection_tick(void);
