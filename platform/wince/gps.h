/* SPDX-License-Identifier: MIT */
#pragma once

#include "lab.h"

int gps_open(void);
void gps_close(void);
/* Nonblocking. Returns 1 for a new position, 0 while waiting, -1 on serial errors. */
int gps_read(LabPosition *position);
