/* SPDX-License-Identifier: MIT */
/* Test stand-in, not SHA-256: the "digest" records first byte, sequence breaks and length. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t length;
    uint8_t first, broken;
} br_sha256_context;

static inline void br_sha256_init(br_sha256_context *c) { memset(c, 0, sizeof *c); }

static inline void br_sha256_update(br_sha256_context *c, const void *data, size_t size)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < size; i++, c->length++) {
        if (!c->length)
            c->first = p[i];
        c->broken |= p[i] != (uint8_t)(c->first + c->length % 251);
    }
}

static inline void br_sha256_out(const br_sha256_context *c, void *out)
{
    uint8_t *d = out;
    memset(d, 0, 32);
    d[0] = c->first;
    d[1] = c->broken;
    for (int i = 0; i < 4; i++)
        d[2 + i] = (uint8_t)(c->length >> 8 * i);
}
