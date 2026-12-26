/* SPDX-License-Identifier: MIT */
#ifndef LAB_H
#define LAB_H

enum { LAB_WIDTH = 800, LAB_HEIGHT = 480 };

typedef struct {
    int x, y, width, height;
} LabRect;

typedef struct {
    LabRect bounds;
    const char *label;
    int selected; /* -1 for a momentary button, 0 or 1 for a selectable button. */
} LabControl;

void lab_reset(void);
int lab_tap(int x, int y); /* Nonzero asks the host to close the demo. */
void lab_draw(unsigned short *pixels);
int lab_volume(void);
int lab_control(int index, LabControl *control);

#endif
