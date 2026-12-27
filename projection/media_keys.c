/* SPDX-License-Identifier: MIT */
#include "media_keys.h"

const uint8_t media_codes[3] = {88, 85, 87};

static int supported(uint64_t code)
{
    for (unsigned i = 0; i < sizeof media_codes; ++i)
        if (code == media_codes[i])
            return 1 << i;
    return 0;
}

int media_bindings(const uint8_t *message, size_t size)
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
