/* SPDX-License-Identifier: MIT */
#ifndef RADIO_MICOM_H
#define RADIO_MICOM_H

#include "radio.h"

enum { MICOM_SIZE = 0xb78 };
enum MicomResult { MICOM_RETRY = -1, MICOM_UNAVAILABLE, MICOM_FM };
enum MicomResult micom_decode(RadioStation *out, const volatile unsigned char *map, unsigned size);

#endif
