/* SPDX-License-Identifier: MIT */
#include "lab.h"

_Static_assert(sizeof(LabControl) == 24, "JavaScript reads six 32-bit fields");

static unsigned short frame[LAB_WIDTH * LAB_HEIGHT];
static LabControl control;

const unsigned short *web_pixels(void)
{
    lab_draw(frame);
    return frame;
}

const LabControl *web_control(int index)
{
    return lab_control(index, &control) ? &control : (const LabControl *)0;
}
