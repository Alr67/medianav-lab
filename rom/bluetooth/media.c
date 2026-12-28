/* SPDX-License-Identifier: MIT
 * AVDTP 1.2 source (initiator and acceptor) and a pass-through AVRCP 1.0 target.
 */
#include "media.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum {
    DISCOVER = 1, GET_CAPABILITIES, SET_CONFIGURATION, GET_CONFIGURATION, RECONFIGURE, OPEN, START,
    CLOSE, SUSPEND, ABORT,
};
enum { COMMAND = 0, GENERAL_REJECT, ACCEPT, REJECT };
/* AVDTP error codes. */
enum { BAD_LENGTH = 0x11, BAD_ACP_SEID = 0x12, NOT_SUPPORTED = 0x19, UNSUPPORTED_CONFIGURATION = 0x29,
       BAD_STATE = 0x31 };
enum {
    SEID = 1,
    FRAMES = 6,                 /* per media packet, two periods of the tone loop */
    PACKET_SAMPLES = FRAMES * 128,
    PACKET_MS = PACKET_SAMPLES / 48,
    FRAME_BYTES = 45,
    RETRY_MS = 2000,
};

/* Media Transport, then SBC: 48 kHz joint stereo, 16 blocks, 8 subbands, loudness, bitpool 16. */
static const uint8_t configuration[] = {1, 0, 7, 6, 0, 0, 0x11, 0x15, 16, 16};

/*
 * A 1 kHz half-scale sine repeats every 384 samples at 48 kHz, so three steady-state frames loop
 * seamlessly. Frames 30..32 of:
 * ffmpeg -v error -f lavfi -i 'aevalsrc=0.5*sin(2*PI*1000*t)|0.5*sin(2*PI*1000*t):s=48000:d=1' -ac 2 -c:a sbc -q:a 16 -f sbc pipe:1
 */
static const uint8_t tone[3][FRAME_BYTES] = {
    {0x9c, 0xfd, 0x10, 0x7f, 0xf0, 0xd2, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb7, 0x85,
     0x37, 0xea, 0x00, 0x51, 0x48, 0x55, 0xc7, 0xf0, 0xff, 0x89, 0xb7, 0x85, 0x37, 0xea, 0x00,
     0x51, 0x48, 0x55, 0xc7, 0xf0, 0xff, 0x89, 0xb7, 0x85, 0x37, 0xea, 0x00, 0x51, 0x48, 0x55},
    {0x9c, 0xfd, 0x10, 0x7f, 0xf0, 0xd2, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc7, 0xf0,
     0xff, 0x89, 0xb7, 0x85, 0x37, 0xea, 0x00, 0x51, 0x48, 0x55, 0xc7, 0xf0, 0xff, 0x89, 0xb7,
     0x85, 0x37, 0xea, 0x00, 0x51, 0x48, 0x55, 0xc7, 0xf0, 0xff, 0x89, 0xb7, 0x85, 0x37, 0xea},
    {0x9c, 0xfd, 0x10, 0x7f, 0xf0, 0xd2, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x51,
     0x48, 0x55, 0xc7, 0xf0, 0xff, 0x89, 0xb7, 0x85, 0x37, 0xea, 0x00, 0x51, 0x48, 0x55, 0xc7,
     0xf0, 0xff, 0x89, 0xb7, 0x85, 0x37, 0xea, 0x00, 0x51, 0x48, 0x55, 0xc7, 0xf0, 0xff, 0x89},
};

static struct {
    enum { IDLE, CONFIGURED, OPENED, STREAMING } stream;
    bool up[3], initiator;
    bool discovered;            /* initiate once per session, never after the peer closes */
    bool autostart;             /* one START per OPEN */
    unsigned expect, label;     /* pending command: signal id (0 = none) and transaction label */
    unsigned remote;            /* peer SEID */
    uint8_t sinks[8];
    unsigned sink_count, sink;
    unsigned now, idle_since, open_since, retry[3];
    unsigned start_ms, sent, total;
    uint16_t sequence;
    uint32_t timestamp;
} state;

void media_reset(void)
{
    unsigned now = state.now;
    memset(&state, 0, sizeof state);
    state.now = now;
}

static void command(unsigned signal, const uint8_t *data, size_t n)
{
    uint8_t packet[16];

    state.label = (state.label + 1) & 15;
    packet[0] = state.label << 4;
    packet[1] = signal;
    if (n) {
        memcpy(packet + 2, data, n);
    }
    state.expect = signal;
    media_send(MEDIA_SIGNALLING, packet, n + 2);
}

static void seid_command(unsigned signal)
{
    const uint8_t seid = state.remote << 2;
    command(signal, &seid, 1);
}

static void response(uint8_t label, unsigned type, unsigned signal, const uint8_t *data, size_t n)
{
    uint8_t packet[16] = {(label & 0xf0) | type, signal};

    if (n) {
        memcpy(packet + 2, data, n);
    }
    media_send(MEDIA_SIGNALLING, packet, n + 2);
}

static void streaming(bool on)
{
    state.stream = on ? STREAMING : OPENED;
    state.start_ms = state.now;
    state.sent = 0;
    fprintf(stderr, on ? "CTLAB a2dp_streaming\n" : "CTLAB a2dp_suspended\n");
}

static void opened(void)
{
    state.stream = OPENED;
    state.autostart = true;
    state.open_since = state.now;
    state.retry[MEDIA_CONTROL] = state.now; /* let the peer open AVCTP first */
}

/* Returns 0 or the AVDTP error for a command from the peer. Fills the accept payload. */
static unsigned handle(unsigned signal, const uint8_t *p, size_t n, uint8_t *out, size_t *length)
{
    if (signal == DISCOVER) {
        out[0] = SEID << 2 | (state.stream != IDLE) << 1;
        out[1] = 0; /* audio source */
        *length = 2;
        return 0;
    }
    if (signal < DISCOVER || signal > ABORT || signal == RECONFIGURE) {
        return NOT_SUPPORTED;
    }
    if (!n) {
        return BAD_LENGTH;
    }
    if (p[0] >> 2 != SEID) {
        return BAD_ACP_SEID;
    }
    switch (signal) {
    case GET_CONFIGURATION:
        if (state.stream == IDLE) {
            return BAD_STATE;
        }
        /* fall through */
    case GET_CAPABILITIES:
        memcpy(out, configuration, sizeof configuration);
        *length = sizeof configuration;
        return 0;
    case SET_CONFIGURATION:
        if (state.stream != IDLE) {
            return BAD_STATE;
        }
        if (n != 2 + sizeof configuration || memcmp(p + 2, configuration, sizeof configuration)) {
            return UNSUPPORTED_CONFIGURATION;
        }
        state.remote = p[1] >> 2;
        state.stream = CONFIGURED;
        state.initiator = false;
        state.expect = 0; /* the peer drives the setup */
        fprintf(stderr, "CTLAB a2dp_configured role=acceptor\n");
        return 0;
    case OPEN:
        if (state.stream != CONFIGURED) {
            return BAD_STATE;
        }
        opened();
        return 0;
    case START:
        if (state.stream != OPENED || !state.up[MEDIA_STREAM]) {
            return BAD_STATE;
        }
        state.autostart = false;
        state.expect = 0;
        streaming(true);
        return 0;
    case SUSPEND:
        if (state.stream != STREAMING) {
            return BAD_STATE;
        }
        streaming(false);
        return 0;
    case CLOSE:
        if (state.stream < OPENED) {
            return BAD_STATE;
        }
        /* fall through */
    default: /* CLOSE and ABORT */
        state.stream = IDLE;
        state.up[MEDIA_STREAM] = false;
        state.discovered = true;
        state.expect = 0;
        fprintf(stderr, "CTLAB a2dp_closed\n");
        return 0;
    }
}

static bool usable(const uint8_t *p, size_t n)
{
    /* Service capabilities: category, length, data. */
    for (size_t i = 0; i + 2 <= n && i + 2 + p[i + 1] <= n; i += 2 + p[i + 1]) {
        const uint8_t *c = p + i + 2;
        if (p[i] == 7 && p[i + 1] == 6 && !(c[0] >> 4) && !c[1]) {
            fprintf(stderr, "CTLAB a2dp_sink_sbc %02x %02x %u..%u\n", c[2], c[3], c[4], c[5]);
            return (c[2] & 0x11) == 0x11 && (c[3] & 0x15) == 0x15 && c[4] <= 16 && c[5] >= 16;
        }
    }
    return false;
}

static void accepted(unsigned signal, const uint8_t *p, size_t n)
{
    switch (signal) {
    case DISCOVER:
        state.sink_count = state.sink = 0;
        for (size_t i = 0; i + 2 <= n && state.sink_count < sizeof state.sinks; i += 2) {
            /* not in use, audio, sink */
            if (!(p[i] & 2) && !(p[i + 1] >> 4) && (p[i + 1] & 8)) {
                state.sinks[state.sink_count++] = p[i] >> 2;
            }
        }
        if (state.sink_count) {
            state.remote = state.sinks[0];
            seid_command(GET_CAPABILITIES);
        } else {
            fprintf(stderr, "CTLAB a2dp_no_sink\n");
        }
        break;
    case GET_CAPABILITIES:
        if (usable(p, n)) {
            uint8_t data[2 + sizeof configuration] = {state.remote << 2, SEID << 2};
            memcpy(data + 2, configuration, sizeof configuration);
            command(SET_CONFIGURATION, data, sizeof data);
        } else if (++state.sink < state.sink_count) {
            state.remote = state.sinks[state.sink];
            seid_command(GET_CAPABILITIES);
        } else {
            fprintf(stderr, "CTLAB a2dp_no_sbc_sink\n");
        }
        break;
    case SET_CONFIGURATION:
        state.stream = CONFIGURED;
        state.initiator = true;
        fprintf(stderr, "CTLAB a2dp_configured role=initiator\n");
        seid_command(OPEN);
        break;
    case OPEN:
        opened();
        state.retry[MEDIA_STREAM] = state.now;
        media_connect(MEDIA_STREAM);
        break;
    case START:
        if (state.stream == OPENED) {
            streaming(true);
        }
        break;
    case SUSPEND:
        if (state.stream == STREAMING) {
            streaming(false);
        }
        break;
    }
}

static void signalling(const uint8_t *p, size_t n)
{
    if (n < 2 || (p[0] & 0x0c)) { /* shortcut: single packets only, all ours and the peer's fit. */
        return;
    }
    unsigned type = p[0] & 3, signal = p[1] & 0x3f;

    if (type == COMMAND) {
        uint8_t out[sizeof configuration];
        size_t length = 0;
        state.idle_since = state.now;
        unsigned error = handle(signal, p + 2, n - 2, out, &length);
        if (!error) {
            response(p[0], ACCEPT, signal, out, length);
            return;
        }
        fprintf(stderr, "CTLAB a2dp_rejected signal=%u error=%02x\n", signal, error);
        if (signal < DISCOVER || signal > ABORT) {
            response(p[0], GENERAL_REJECT, signal, NULL, 0);
        } else {
            /* Configuration rejects carry a category, stream rejects a SEID, before the error. */
            uint8_t reject[2] = {signal == START || signal == SUSPEND ? (n > 2 ? p[2] : 0) : 0, error};
            bool prefixed = signal == SET_CONFIGURATION || signal == RECONFIGURE ||
                            signal == START || signal == SUSPEND;
            response(p[0], REJECT, signal, reject + !prefixed, 1 + prefixed);
        }
    } else if (state.expect == signal && p[0] >> 4 == state.label) {
        state.expect = 0;
        if (type == ACCEPT) {
            accepted(signal, p + 2, n - 2);
        } else {
            fprintf(stderr, "CTLAB a2dp_peer_reject signal=%u error=%02x\n", signal, p[n - 1]);
        }
    }
}

static void key(unsigned operation)
{
    bool released = operation & 0x80;

    fprintf(stderr, "CTLAB avrcp_key op=%02x released=%u\n", operation & 0x7f, released);
    if (released || state.expect) {
        return;
    }
    if ((operation == 0x45 || operation == 0x46) && state.stream == STREAMING) { /* stop, pause */
        seid_command(SUSPEND);
    } else if (operation == 0x44 && state.stream == OPENED && state.up[MEDIA_STREAM]) { /* play */
        seid_command(START);
    }
}

/* AVCTP header, PID 0x110e, then an AV/C frame: ctype, subunit, opcode, operands. */
static void control(const uint8_t *p, size_t n)
{
    uint8_t out[302];

    if (n < 3 || n > sizeof out || (p[0] & 0x0e)) { /* single command packets only */
        return;
    }
    if (p[1] != 0x11 || p[2] != 0x0e) {
        const uint8_t invalid[] = {p[0] | 3, p[1], p[2]};
        media_send(MEDIA_CONTROL, invalid, sizeof invalid);
        return;
    }
    if (n < 6) {
        return;
    }
    memcpy(out, p, n);
    out[0] |= 2;
    if (p[5] == 0x7c && p[3] == 0 && n >= 8) { /* PASS THROUGH control */
        out[3] = 0x09;
        media_send(MEDIA_CONTROL, out, n);
        key(p[6]);
    } else if ((p[5] == 0x30 || p[5] == 0x31) && p[3] == 1) { /* UNIT INFO, SUBUNIT INFO status */
        const uint8_t unit[] = {out[0], 0x11, 0x0e, 0x0c, 0xff, p[5], 0x07, 0x48, 0xff, 0xff, 0xff};
        media_send(MEDIA_CONTROL, unit, sizeof unit);
    } else {
        out[3] = 0x08; /* NOT IMPLEMENTED */
        media_send(MEDIA_CONTROL, out, n);
    }
}

void media_open(unsigned channel)
{
    if (channel > MEDIA_CONTROL || state.up[channel]) {
        return;
    }
    state.up[channel] = true;
    state.idle_since = state.open_since = state.now;
    fprintf(stderr, "CTLAB media_open channel=%u\n", channel);
}

void media_receive(unsigned channel, const uint8_t *p, size_t n)
{
    if (channel > MEDIA_CONTROL || !state.up[channel]) {
        return;
    }
    if (channel == MEDIA_SIGNALLING) {
        signalling(p, n);
    } else if (channel == MEDIA_CONTROL) {
        control(p, n);
    }
}

static void connect_every(unsigned channel)
{
    if (!state.up[channel] && state.now - state.retry[channel] >= RETRY_MS) {
        state.retry[channel] = state.now;
        media_connect(channel);
    }
}

/* RTP, one SBC payload header byte, then whole frames. */
static void send_media(void)
{
    uint8_t packet[13 + FRAMES * FRAME_BYTES] = {
        0x80, 0x60, state.sequence >> 8, state.sequence,
        state.timestamp >> 24, state.timestamp >> 16, state.timestamp >> 8, state.timestamp,
        'L', 'a', 'b', '1', FRAMES};

    for (unsigned i = 0; i < FRAMES; i++) {
        memcpy(packet + 13 + i * FRAME_BYTES, tone[i % 3], FRAME_BYTES);
    }
    state.sequence++;
    state.timestamp += PACKET_SAMPLES;
    media_send(MEDIA_STREAM, packet, sizeof packet);
    if (!(state.total++ % 64)) {
        fprintf(stderr, "CTLAB a2dp_packets=%u ms=%u\n", state.total, state.now);
    }
}

void media_tick(unsigned ms)
{
    state.now = ms;
    connect_every(MEDIA_SIGNALLING);
    if (!state.up[MEDIA_SIGNALLING]) {
        return;
    }
    /* Give the peer a chance to drive the setup before initiating it. */
    if (state.stream == IDLE && !state.discovered && ms - state.idle_since >= 1000) {
        state.discovered = true;
        command(DISCOVER, NULL, 0);
    }
    if (state.stream >= OPENED && state.initiator) {
        connect_every(MEDIA_STREAM);
    }
    if (state.stream >= OPENED) {
        connect_every(MEDIA_CONTROL);
    }
    if (state.stream == OPENED && state.up[MEDIA_STREAM] && state.autostart && !state.expect &&
        ms - state.open_since >= 500) {
        state.autostart = false;
        seid_command(START);
    }
    if (state.stream == STREAMING && (int)(ms - state.start_ms - state.sent * PACKET_MS) >= 0) {
        /* One packet per tick. Drop the backlog after a stall instead of bursting. */
        if (ms - state.start_ms - state.sent * PACKET_MS > 4 * PACKET_MS) {
            state.start_ms = ms - state.sent * PACKET_MS;
        }
        state.sent++;
        send_media();
    }
}

#ifdef MEDIA_SELFTEST
#include <assert.h>

static uint8_t last[3][302];
static size_t last_length[3];
static unsigned count[3], connects[3], clock_ms;

void media_send(unsigned channel, const uint8_t *p, size_t n)
{
    assert(channel < 3 && n <= sizeof last[0]);
    memcpy(last[channel], p, n);
    last_length[channel] = n;
    count[channel]++;
}

void media_connect(unsigned channel) { connects[channel]++; }

static void run(unsigned ms)
{
    for (unsigned end = clock_ms + ms; clock_ms < end;) {
        media_tick(clock_ms += 5);
    }
}

#define RECEIVE(channel, ...)                                                                            \
    do {                                                                                                 \
        const uint8_t r[] = {__VA_ARGS__};                                                               \
        media_receive(channel, r, sizeof r);                                                             \
    } while (0)
#define EXPECT(channel, ...)                                                                             \
    do {                                                                                                 \
        const uint8_t x[] = {__VA_ARGS__};                                                               \
        assert(last_length[channel] == sizeof x && !memcmp(last[channel], x, sizeof x));                 \
    } while (0)
#define SBC 1, 0, 7, 6, 0, 0
/* Accept the pending command, echoing its label. */
#define ANSWER(...) RECEIVE(0, state.label << 4 | ACCEPT, state.expect, __VA_ARGS__)

int main(void)
{
    /* Initiator: skip a sink without SBC, then configure, open and stream. */
    media_reset();
    run(4000);
    assert(connects[0] == 2 && !count[0]);
    media_open(0);
    run(1000);
    assert(state.expect == DISCOVER && count[0] == 1);
    ANSWER(2 << 2, 8, 3 << 2, 8);
    ANSWER(1, 0, 7, 6, 0, 2, 0x11, 0x15, 2, 53);
    ANSWER(SBC, 0xff, 0xff, 2, 53);
    assert(state.expect == SET_CONFIGURATION && last[0][2] == 3 << 2);
    assert(!memcmp(last[0] + 4, configuration, sizeof configuration));
    RECEIVE(0, state.label << 4 | ACCEPT, SET_CONFIGURATION);
    assert(state.expect == OPEN);
    RECEIVE(0, state.label << 4 | ACCEPT, OPEN);
    assert(connects[1] == 1);
    media_open(1);
    run(500);
    assert(state.expect == START);
    RECEIVE(0, state.label << 4 | ACCEPT, START);
    run(1600);
    assert(count[1] == 100 || count[1] == 101);
    assert(last_length[1] == 283 && last[1][12] == 6 && last[1][13] == 0x9c && last[1][15] == 16);
    assert((unsigned)(last[1][2] << 8 | last[1][3]) == count[1] - 1);
    assert(connects[2] >= 1);

    /* AVRCP: unit info, pause, play, unknown opcode, unknown profile. */
    media_open(2);
    RECEIVE(2, 0x10, 0x11, 0x0e, 1, 0xff, 0x30, 0xff, 0xff, 0xff, 0xff, 0xff);
    EXPECT(2, 0x12, 0x11, 0x0e, 0x0c, 0xff, 0x30, 7, 0x48, 0xff, 0xff, 0xff);
    RECEIVE(2, 0x20, 0x11, 0x0e, 0, 0x48, 0x7c, 0x46, 0);
    EXPECT(2, 0x22, 0x11, 0x0e, 9, 0x48, 0x7c, 0x46, 0);
    assert(state.expect == SUSPEND);
    RECEIVE(0, state.label << 4 | ACCEPT, SUSPEND);
    unsigned paused = count[1];
    run(3000);
    assert(state.stream == OPENED && count[1] == paused && !state.expect);
    RECEIVE(2, 0x30, 0x11, 0x0e, 0, 0x48, 0x7c, 0x44, 0);
    RECEIVE(0, state.label << 4 | ACCEPT, START);
    run(100);
    assert(count[1] > paused);
    RECEIVE(2, 0x40, 0x11, 0x0e, 1, 0x48, 0x00, 0, 0x19, 0x58);
    assert(last[2][3] == 8);
    RECEIVE(2, 0x50, 0x12, 0x34);
    EXPECT(2, 0x53, 0x12, 0x34);

    /* Acceptor: the peer drives everything, bad configurations are rejected. */
    media_reset();
    media_open(0);
    RECEIVE(0, 0x10, DISCOVER);
    EXPECT(0, 0x12, DISCOVER, 4, 0);
    RECEIVE(0, 0x20, GET_CAPABILITIES, 4);
    EXPECT(0, 0x22, GET_CAPABILITIES, SBC, 0x11, 0x15, 16, 16);
    RECEIVE(0, 0x30, SET_CONFIGURATION, 4, 8, SBC, 0x21, 0x15, 2, 53);
    EXPECT(0, 0x33, SET_CONFIGURATION, 0, UNSUPPORTED_CONFIGURATION);
    RECEIVE(0, 0x40, START, 4);
    EXPECT(0, 0x43, START, 4, BAD_STATE);
    RECEIVE(0, 0x50, SET_CONFIGURATION, 4, 8, SBC, 0x11, 0x15, 16, 16);
    EXPECT(0, 0x52, SET_CONFIGURATION);
    RECEIVE(0, 0x60, OPEN, 4);
    EXPECT(0, 0x62, OPEN);
    unsigned outbound = connects[1];
    media_open(1);
    RECEIVE(0, 0x70, START, 4);
    EXPECT(0, 0x72, START);
    run(100);
    assert(state.stream == STREAMING && connects[1] == outbound);
    RECEIVE(0, 0x80, CLOSE, 4);
    EXPECT(0, 0x82, CLOSE);
    run(10000);
    assert(state.stream == IDLE && !state.expect);

    /* A rejected START is not repeated. */
    media_reset();
    media_open(0);
    RECEIVE(0, 0x10, SET_CONFIGURATION, 4, 8, SBC, 0x11, 0x15, 16, 16);
    RECEIVE(0, 0x20, OPEN, 4);
    media_open(1);
    run(500);
    assert(state.expect == START);
    RECEIVE(0, state.label << 4 | REJECT, START, 4, BAD_STATE);
    unsigned sent = count[0];
    run(5000);
    assert(count[0] == sent);
    RECEIVE(0, 0x90, 0x3f);
    EXPECT(0, 0x91, 0x3f);
    puts("Media self-test passed");
}
#endif
