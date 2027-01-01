/* SPDX-License-Identifier: MIT */
/* Synthetic reference files as the stand-in digest sees them: first byte, 0, length (LE). */
static const BYTE version[32] = {'V', 0, 5};
static const BYTE original[32] = {'O', 0, 0x40, 0x9c}; /* 40000: two blocks and a tail */
static const BYTE manager[32] = {'M', 0, 0, 0x40};     /* exactly one block */
static const BYTE blue[32] = {'B', 0, 1, 0x80};        /* two blocks and one byte */
static const BYTE kernel[32] = {'K', 0, 100};
