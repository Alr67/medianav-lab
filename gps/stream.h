/* SPDX-License-Identifier: MIT */
#pragma once

#include "lab.h"
#include "minmea.h"

typedef struct {
    char line[83];
    unsigned length;
    bool pending;
    struct minmea_sentence_rmc rmc;
} GpsStream;

/* Feed one serial byte. Only a complete, matching simulated fix updates out. */
bool gps_byte(GpsStream *stream, char byte, LabPosition *out);
