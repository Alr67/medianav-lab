/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>

typedef struct FILE FILE;
__declspec(dllimport) size_t fwrite(const void *, size_t, size_t, FILE *);
