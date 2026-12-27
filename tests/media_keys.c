/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include "media_keys.h"

#define BIND(data) media_bindings((const uint8_t *)(data), sizeof(data) - 1)

int main(void)
{
    assert(BIND("") == 0);
    assert(BIND("\x0a\x03\x58\x55\x57") == 7);
    assert(BIND("\x08\x55\x08\x55") == 2);
    assert(BIND("\x08\x58\x0a\x01\x57") == 5);
    /* A high byte of an unrelated key must never enable play/pause. */
    assert(BIND("\x0a\x03\x81\x55\x57") == 4);
    assert(BIND("\x0a\x02\x57\x80") < 0);
    assert(BIND("\x0a\x01\x55\x08") < 0);
    assert(BIND("\x0a\x0a\x80\x80\x80\x80\x80\x80\x80\x80\x80\x02") < 0);
    assert(BIND("\x0d\x55\x00\x00\x00") < 0);
    return 0;
}
