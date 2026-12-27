/* SPDX-License-Identifier: MIT */
#include "lab.h"

_Static_assert(sizeof(LabControl) == 24, "JavaScript reads six 32-bit fields");

static unsigned short frame[LAB_WIDTH * LAB_HEIGHT];
static LabControl control;

void web_gps(int status, int utc)
{
    /* Offline preview of the same stationary location as the QEMU fixture. */
    LabPosition sample = {488584, 22945, 8, 35, utc};
    lab_set_gps(status, &sample);
}

const unsigned short *web_pixels(void)
{
    lab_draw(frame);
    return frame;
}

const LabControl *web_control(int index)
{
    return lab_control(index, &control) ? &control : (const LabControl *)0;
}

const char *web_rt(void)
{
    const RadioStation *station = lab_radio();
    return station ? station->text : 0;
}
