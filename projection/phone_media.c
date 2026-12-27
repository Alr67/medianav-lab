/* SPDX-License-Identifier: MIT */
#include "phone_media.h"

const uint32_t phone_codes[PHONE_KEY_COUNT] = {88, 85, 87, 65538};

static int supported(uint64_t code)
{
    for (unsigned i = 0; i < PHONE_KEY_COUNT; ++i)
        if (code == phone_codes[i])
            return 1 << i;
    return 0;
}

int phone_bindings(const uint8_t *message, size_t size)
{
    pb_r r;
    int keys = 0, result;
    pb_read(&r, message, size);
    while ((result = pb_next(&r)) > 0) {
        if (r.field != 1)
            continue;
        if (r.wire == 0) {
            keys |= supported(r.v);
        } else if (r.wire == 2) {
            /* A packed key list can also contain multi-byte codes we do not advertise. */
            unsigned shift = 0;
            uint64_t code = 0;
            for (size_t i = 0; i < r.len; ++i) {
                uint8_t b = r.data[i];
                if (shift == 63 && b > 1)
                    return -1;
                code |= (uint64_t)(b & 127) << shift;
                if (b & 128) {
                    shift += 7;
                } else {
                    keys |= supported(code);
                    shift = 0;
                    code = 0;
                }
            }
            if (shift)
                return -1;
        } else {
            return -1;
        }
    }
    return result < 0 ? -1 : keys;
}

int microphone_requested(const uint8_t *message, size_t size)
{
    pb_r r;
    int open = 0;
    pb_read(&r, message, size);
    while (r.p < r.end) {
        const uint8_t *field = r.p;
        if (pb_next(&r) < 1 || r.field < 1 || r.field > 0x1fffffff)
            return 0;
        if (r.field == 1) {
            /* Require one canonical open=true field, even when the request has other options. */
            if (open || r.p - field != 2 || field[0] != 8 || field[1] != 1)
                return 0;
            open = 1;
        }
    }
    return open;
}

unsigned media_playback(const uint8_t *message, size_t size)
{
    pb_r r;
    unsigned state = 0;
    int result;
    pb_read(&r, message, size);
    while ((result = pb_next(&r)) > 0) {
        if (r.field < 1 || r.field > 0x1fffffff)
            return 0;
        if (r.field == 1) {
            if (r.wire != 0 || r.v < 1 || r.v > 3)
                return 0;
            state = (unsigned)r.v;
        }
    }
    return result < 0 ? 0 : state;
}
