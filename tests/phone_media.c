/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include "phone_media.h"

#define BIND(data) phone_bindings((const uint8_t *)(data), sizeof(data) - 1)
#define STATUS(data) media_playback((const uint8_t *)(data), sizeof(data) - 1)
#define MIC(data) microphone_requested((const uint8_t *)(data), sizeof(data) - 1)

int main(void)
{
    assert(BIND("") == 0);
    assert(BIND("\x0a\x03\x58\x55\x57") == 7);
    assert(BIND("\x0a\x03\x82\x80\x04") == 8);
    assert(BIND("\x08\x82\x80\x04\x0a\x03\x58\x55\x57") == 15);
    assert(BIND("\x0a\x02\x82\x80") < 0);
    assert(BIND("\x08\x55\x08\x55") == 2);
    assert(BIND("\x08\x58\x0a\x01\x57") == 5);
    /* A high byte of an unrelated key must never enable play/pause. */
    assert(BIND("\x0a\x03\x81\x55\x57") == 4);
    assert(BIND("\x0a\x02\x57\x80") < 0);
    assert(BIND("\x0a\x01\x55\x08") < 0);
    assert(BIND("\x0a\x0a\x80\x80\x80\x80\x80\x80\x80\x80\x80\x02") < 0);
    assert(BIND("\x0d\x55\x00\x00\x00") < 0);
    assert(STATUS("") == 0);
    assert(STATUS("\x08\x01") == 1);
    assert(STATUS("\x12\x03Lab\x08\x02\x18\x7f") == 2);
    assert(STATUS("\x08\x03") == 3);
    assert(STATUS("\x08\x04") == 0);
    assert(STATUS("\x08\x82\x80\x80\x80\x10") == 0);
    assert(STATUS("\x08\x02\x12\x03X") == 0);
    assert(STATUS("\x08\x02\x00\x01") == 0);
    assert(STATUS("\x0a\x01\x02") == 0);
    assert(MIC("\x08\x01"));
    assert(MIC("\x08\x01\x10\x00\x18\x00\x20\x02"));  /* AARE */
    assert(!MIC(""));
    assert(!MIC("\x08\x00"));
    assert(!MIC("\x08\x02"));
    assert(!MIC("\x08\x01\x08\x00"));
    assert(!MIC("\x08\x01\x08\x01"));
    assert(!MIC("\x08\x81\x00"));
    assert(!MIC("\x08\x01\x10"));
    assert(!MIC("\x0a\x01\x01"));
    return 0;
}
