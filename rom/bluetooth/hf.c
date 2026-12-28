/* SPDX-License-Identifier: MIT
 * Offline synthetic phone: RFCOMM responder (TS 07.10 subset) and HFP Audio Gateway.
 * The peer (hands-free unit) opens the multiplexer and the channel, then drives the AT dialogue.
 */
#include "hf.h"
#include "sco.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum {
    SABM = 0x2f, UA = 0x63, DM = 0x0f, DISC = 0x43, UIH = 0xef, PF = 0x10,
    /* Multiplexer message types on DLCI 0, command form. */
    MUX_PN = 0x83, MUX_MSC = 0xe3, MUX_RPN = 0x93, MUX_RLS = 0x53, MUX_TEST = 0x23,
    MUX_FCON = 0xa3, MUX_FCOFF = 0x63, MUX_NSC = 0x11,
    MUX_CR = 0x02,
    FRAME_MAX = 127, /* largest payload with a one-byte length */
    CREDITS = 7,
    RING_MS = 3000,
};
/* French number range reserved for fiction. */
#define CALLER "\"0639980000\",129"

/* Service level connection steps, all required. */
enum { SLC_BRSF = 1, SLC_CIND_TEST = 2, SLC_CIND_READ = 4, SLC_CMER = 8, SLC_ALL = 15 };

static struct {
    unsigned channel;
    bool mux, open, credit_flow;
    unsigned tx_credits, frame_size;
    unsigned slc;
    bool slc_reported;
    char line[128];
    size_t line_length;
    bool line_overflow;
    uint8_t pending[512]; /* AT responses waiting for credits */
    size_t pending_length;
} state = { .channel = 1, .frame_size = FRAME_MAX };

/* Outlives RFCOMM sessions so that a call requested early still rings. */
static struct {
    enum { CALL_IDLE, CALL_PENDING, CALL_INCOMING, CALL_ACTIVE } stage;
    unsigned now, rang;
} call;
static bool clip, indications;

static void close_channel(void)
{
    if (call.stage == CALL_INCOMING || call.stage == CALL_ACTIVE) {
        call.stage = CALL_IDLE;
        sco_close();
        fprintf(stderr, "CTLAB call_ended by=disconnect\n");
    }
    clip = indications = false;
    state.open = state.credit_flow = state.slc_reported = state.line_overflow = false;
    state.tx_credits = state.slc = 0;
    state.frame_size = FRAME_MAX;
    state.line_length = state.pending_length = 0;
}

void hfp_start(unsigned server_channel)
{
    close_channel();
    state.mux = false;
    state.channel = server_channel;
}

/* CRC-8, reflected polynomial x^8 + x^2 + x + 1. */
static uint8_t fcs(const uint8_t *p, size_t n)
{
    uint8_t crc = 0xff;

    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = crc & 1 ? crc >> 1 ^ 0xe0 : crc >> 1;
        }
    }
    return 0xff - crc;
}

/* credits < 0 means no credit byte. n <= FRAME_MAX. */
static void send_frame(uint8_t address, uint8_t control, int credits, const uint8_t *data, size_t n)
{
    uint8_t frame[FRAME_MAX + 5];
    size_t length = 0;

    frame[length++] = address;
    frame[length++] = control;
    frame[length++] = n << 1 | 1;
    if (credits >= 0) {
        frame[length++] = credits;
    }
    if (n) {
        memcpy(frame + length, data, n);
        length += n;
    }
    frame[length++] = fcs(frame, (control & ~PF) == UIH ? 2 : 3);
    hfp_send(frame, length);
}

/* As responder, our responses carry C/R = 1 and our data frames C/R = 0. */
static void respond(unsigned dlci, uint8_t control)
{
    send_frame(dlci << 2 | 3, control | PF, -1, NULL, 0);
}

static void send_data(unsigned dlci, const uint8_t *data, size_t n)
{
    send_frame(dlci << 2 | 1, UIH, -1, data, n);
}

static void send_mux(uint8_t type, const uint8_t *value, size_t n)
{
    uint8_t message[FRAME_MAX] = { type, n << 1 | 1 };

    memcpy(message + 2, value, n);
    send_data(0, message, n + 2);
}

static void flush(void)
{
    while (state.open && state.pending_length && (!state.credit_flow || state.tx_credits)) {
        uint8_t chunk[FRAME_MAX];
        size_t n = state.pending_length < state.frame_size ? state.pending_length : state.frame_size;

        memcpy(chunk, state.pending, n);
        state.pending_length -= n;
        memmove(state.pending, state.pending + n, state.pending_length);
        if (state.credit_flow) {
            state.tx_credits--;
        }
        send_data(state.channel << 1, chunk, n);
    }
    if (state.open && !state.pending_length && state.slc == SLC_ALL && !state.slc_reported) {
        state.slc_reported = true;
        fprintf(stderr, "CTLAB hfp_slc\n");
    }
}

static void reply(const char *text)
{
    size_t n = strlen(text);

    if (n + 4 > sizeof(state.pending) - state.pending_length) {
        fprintf(stderr, "CTLAB hfp_tx_overflow\n");
        return;
    }
    memcpy(state.pending + state.pending_length, "\r\n", 2);
    memcpy(state.pending + state.pending_length + 2, text, n);
    memcpy(state.pending + state.pending_length + 2 + n, "\r\n", 2);
    state.pending_length += n + 4;
}

static bool starts(const char *line, const char *prefix)
{
    return !strncmp(line, prefix, strlen(prefix));
}

/* Indicator numbers follow the AT+CIND=? list: 2 is call, 3 is callsetup. */
static void indicator(unsigned number, unsigned value)
{
    char text[16];

    if (indications) {
        snprintf(text, sizeof(text), "+CIEV: %u,%u", number, value);
        reply(text);
    }
}

static void ring(void)
{
    call.rang = call.now;
    reply("RING");
    if (clip) {
        reply("+CLIP: " CALLER);
    }
    fprintf(stderr, "CTLAB call_ring clip=%u\n", clip);
}

static void incoming(void)
{
    call.stage = CALL_INCOMING;
    fprintf(stderr, "CTLAB call_incoming\n");
    indicator(3, 1);
    ring();
    flush();
}

static void answer(const char *by)
{
    call.stage = CALL_ACTIVE;
    fprintf(stderr, "CTLAB call_active by=%s\n", by);
    indicator(2, 1);
    indicator(3, 0);
    flush();
    sco_open();
}

static void hang_up(const char *by)
{
    if (call.stage == CALL_INCOMING) {
        indicator(3, 0);
    } else if (call.stage == CALL_ACTIVE) {
        indicator(2, 0);
    }
    if (call.stage != CALL_IDLE) {
        fprintf(stderr, "CTLAB call_ended by=%s\n", by);
    }
    call.stage = CALL_IDLE;
    flush();
    sco_close();
}

void call_start(void)
{
    if (call.stage != CALL_IDLE) {
        return;
    }
    call.stage = CALL_PENDING;
    if (state.slc_reported) {
        incoming();
    }
}

void call_answer(void)
{
    if (call.stage == CALL_INCOMING) {
        answer("phone");
    }
}

void call_end(void)
{
    hang_up("phone");
}

void call_reset(void)
{
    call.stage = CALL_IDLE;
    sco_reset();
}

void call_tick(unsigned ms)
{
    call.now = ms;
    if (call.stage == CALL_PENDING && state.slc_reported) {
        incoming();
    } else if (call.stage == CALL_INCOMING && ms - call.rang >= RING_MS) {
        ring();
        flush();
    }
    sco_tick(ms);
}

static void at_command(const char *line)
{
    static const char *const accepted[] = {
        "AT+CLIP=", "AT+CCWA=", "AT+CMEE=", "AT+NREC=", "AT+VGS=", "AT+VGM=", "AT+COPS=3,",
    };
    /* Commands whose empty answer means "no number, no held call". */
    static const char *const empty[] = { "AT+CNUM", "AT+BTRH?" };
    bool ok = false;
    char text[48];

    if (!strcmp(line, "ATA") && call.stage == CALL_INCOMING) {
        reply("OK");
        answer("guest");
        return;
    } else if (!strcmp(line, "AT+CHUP")) {
        reply("OK");
        hang_up("guest");
        return;
    } else if (!strcmp(line, "AT+CLCC")) {
        if (call.stage == CALL_INCOMING || call.stage == CALL_ACTIVE) {
            /* Index 1, incoming direction, state 4 ringing or 0 active, voice, single party. */
            snprintf(text, sizeof(text), "+CLCC: 1,1,%u,0,0," CALLER, call.stage == CALL_INCOMING ? 4 : 0);
            reply(text);
        }
        ok = true;
    } else if (starts(line, "AT+BRSF=")) {
        reply("+BRSF: 0"); /* no optional features */
        state.slc |= SLC_BRSF;
        ok = true;
    } else if (!strcmp(line, "AT+CIND=?")) {
        reply("+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0-3)),"
              "(\"callheld\",(0-2)),(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))");
        state.slc |= SLC_CIND_TEST;
        ok = true;
    } else if (!strcmp(line, "AT+CIND?")) {
        snprintf(text, sizeof(text), "+CIND: 1,%u,%u,0,5,0,5", call.stage == CALL_ACTIVE,
                 call.stage == CALL_INCOMING);
        reply(text);
        state.slc |= SLC_CIND_READ;
        ok = true;
    } else if (starts(line, "AT+CMER=")) {
        indications = starts(line, "AT+CMER=3,0,0,1");
        if (indications) {
            state.slc |= SLC_CMER;
        }
        ok = true;
    } else if (!strcmp(line, "AT+COPS?")) {
        reply("+COPS: 0,0,\"CTLab\"");
        ok = true;
    } else if (starts(line, "AT+CLIP=")) {
        clip = line[8] == '1';
    }
    for (size_t i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {
        ok |= starts(line, accepted[i]);
    }
    for (size_t i = 0; i < sizeof(empty) / sizeof(empty[0]); i++) {
        ok |= !strcmp(line, empty[i]);
    }
    if (!ok) {
        fprintf(stderr, "CTLAB hfp_at_rejected\n");
    }
    reply(ok ? "OK" : "ERROR");
}

static void at_input(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\r') {
            state.line[state.line_length] = 0;
            if (state.line_overflow) {
                reply("ERROR");
            } else if (state.line_length) {
                at_command(state.line);
            }
            state.line_length = 0;
            state.line_overflow = false;
        } else if (p[i] != '\n') {
            if (state.line_length < sizeof(state.line) - 1) {
                state.line[state.line_length++] = p[i];
            } else {
                state.line_overflow = true;
            }
        }
    }
}

/* One multiplexer message on DLCI 0. */
static void mux_input(const uint8_t *p, size_t n)
{
    if (n < 2 || n > FRAME_MAX || !(p[1] & 1) || (size_t)(p[1] >> 1) != n - 2 || !(p[0] & MUX_CR)) {
        return; /* malformed, or a response to our MSC */
    }
    const uint8_t *value = p + 2;
    size_t length = n - 2;

    switch (p[0]) {
    case MUX_PN: {
        if (length != 8) {
            return;
        }
        unsigned size = value[4] | value[5] << 8;
        bool credit_flow = (value[1] & 0xf0) == 0xf0;
        uint8_t answer[8];

        if (!size) {
            return;
        }
        if (size > FRAME_MAX) {
            size = FRAME_MAX;
        }
        if (value[0] == state.channel << 1 && !state.open) {
            state.frame_size = size;
            state.credit_flow = credit_flow;
            state.tx_credits = credit_flow ? value[7] & 7 : 0;
        }
        memcpy(answer, value, sizeof(answer));
        answer[1] = credit_flow ? 0xe0 : 0;
        answer[4] = size;
        answer[5] = 0;
        answer[7] = credit_flow ? CREDITS : 0;
        send_mux(p[0] & ~MUX_CR, answer, sizeof(answer));
        break;
    }
    case MUX_MSC:
    case MUX_RPN: /* shortcut: echoes port settings, fill in defaults if a peer queries them */
    case MUX_RLS:
    case MUX_TEST:
    case MUX_FCON:
    case MUX_FCOFF: /* shortcut: ignored, only used by peers without credit flow */
        send_mux(p[0] & ~MUX_CR, value, length);
        break;
    default:
        send_mux(MUX_NSC, p, 1);
        break;
    }
}

void hfp_receive(const uint8_t *p, size_t n)
{
    if (!p || n < 4 || !(p[0] & 1)) {
        return;
    }
    unsigned dlci = p[0] >> 2;
    uint8_t control = p[1] & ~PF;
    size_t header = 3, length = p[2] >> 1;

    if (!(p[2] & 1)) {
        if (n < 5) {
            return;
        }
        length |= (size_t)p[3] << 7;
        header = 4;
    }
    bool has_credits = control == UIH && (p[1] & PF) && dlci && state.credit_flow;

    if (n != header + has_credits + length + 1 ||
        p[n - 1] != fcs(p, control == UIH ? 2 : header)) {
        return;
    }
    const uint8_t *data = p + header + has_credits;
    bool ours = state.open && dlci == state.channel << 1;

    switch (control) {
    case SABM:
        if (!dlci) {
            close_channel();
            state.mux = true;
            respond(0, UA);
        } else if (state.mux && dlci == state.channel << 1) {
            /* The preceding parameter negotiation stays valid. */
            state.open = true;
            respond(dlci, UA);
            /* Modem status: ready to communicate, ready to receive, data valid. */
            const uint8_t status[] = { dlci << 2 | 3, 0x8d };
            send_mux(MUX_MSC, status, sizeof(status));
            fprintf(stderr, "CTLAB hfp_rfcomm_open\n");
        } else {
            respond(dlci, DM);
        }
        break;
    case DISC:
        if (ours || (!dlci && state.mux)) {
            close_channel();
            if (!dlci) {
                state.mux = false;
            }
            respond(dlci, UA);
        } else {
            respond(dlci, DM);
        }
        break;
    case UIH:
        if (!dlci) {
            if (state.mux) {
                mux_input(data, length);
            }
            break;
        }
        if (!ours) {
            break;
        }
        if (has_credits) {
            state.tx_credits += p[header];
        }
        if (length) {
            if (state.credit_flow) {
                /* Give back the credit this frame used. */
                send_frame(dlci << 2 | 1, UIH | PF, 1, NULL, 0);
            }
            at_input(data, length);
        }
        flush();
        break;
    }
}

#ifdef HFP_SELFTEST
/* The test plays the hands-free unit (RFCOMM initiator). */
#include <assert.h>

static uint8_t sent[64][FRAME_MAX + 5];
static size_t sent_length[64], sent_count;
static char text[1024];
static uint8_t event[32];
static unsigned events;

void controller_send(unsigned channel, const uint8_t *p, size_t n)
{
    assert(channel == 5 && n <= sizeof(event));
    memcpy(event, p, n);
    events++;
}

static void forget(void)
{
    sent_count = 0;
    text[0] = 0;
}

void hfp_send(const uint8_t *p, size_t n)
{
    assert(sent_count < 64 && n <= sizeof(sent[0]));
    assert(p[n - 1] == fcs(p, (p[1] & ~PF) == UIH ? 2 : 3));
    memcpy(sent[sent_count], p, n);
    sent_length[sent_count++] = n;
    if (p[0] >> 2 && p[1] == UIH) {
        strncat(text, (const char *)p + 3, p[2] >> 1);
    }
}

static void peer(uint8_t address, uint8_t control, int credits, const void *data, size_t n)
{
    uint8_t frame[FRAME_MAX + 5] = { address, control, n << 1 | 1 };
    size_t length = 3;

    if (credits >= 0) {
        frame[length++] = credits;
    }
    if (n) {
        memcpy(frame + length, data, n);
        length += n;
    }
    frame[length] = fcs(frame, (control & ~PF) == UIH ? 2 : 3);
    sent_count = 0;
    text[0] = 0;
    hfp_receive(frame, length + 1);
}

static void at(const char *command)
{
    peer(0x0b, UIH, -1, command, strlen(command));
}

int main(void)
{
    /* Published frame vectors: SABM and UA on DLCI 0. */
    static const uint8_t sabm0[] = { 0x03, 0x3f, 0x01, 0x1c }, ua0[] = { 0x03, 0x73, 0x01, 0xd7 };
    static const uint8_t pn[] = { MUX_PN, 0x11, 2, 0xf0, 7, 0, 100, 0, 0, 1 };
    static const uint8_t msc[] = { MUX_MSC, 0x05, 0x0b, 0x8d };
    uint8_t bad[sizeof(sabm0)];

    hfp_start(1);
    memcpy(bad, sabm0, sizeof(bad));
    bad[3] ^= 1;
    hfp_receive(bad, sizeof(bad));
    hfp_receive(sabm0, 3);
    peer(0x0b, SABM | PF, -1, NULL, 0); /* channel before multiplexer */
    assert(sent_count == 1 && sent[0][1] == (DM | PF));

    sent_count = 0;
    hfp_receive(sabm0, sizeof(sabm0));
    assert(sent_count == 1 && sent_length[0] == 4 && !memcmp(sent[0], ua0, 4));

    uint8_t large_mux[FRAME_MAX + 1] = { MUX_TEST, (FRAME_MAX - 1) * 2 + 1 };
    sent_count = 0;
    mux_input(large_mux, sizeof large_mux);
    assert(sent_count == 0);

    peer(0x03, UIH, -1, pn, sizeof(pn));
    assert(sent_count == 1 && sent[0][0] == 0x01 && sent[0][3] == 0x81 && sent[0][6] == 0xe0);
    assert(sent[0][9] == 100 && sent[0][12] == CREDITS);

    peer(0x0b, SABM | PF, -1, NULL, 0);
    assert(sent_count == 2 && sent[0][0] == 0x0b && sent[0][1] == (UA | PF));
    assert(sent[1][3] == MUX_MSC && sent[1][5] == 0x0b && sent[1][6] == 0x8d);

    peer(0x03, UIH, -1, msc, sizeof(msc));
    assert(sent_count == 1 && sent[0][3] == 0xe1 && sent[0][5] == 0x0b);

    at("AT+BR");
    assert(!text[0] && sent_count == 1); /* only the returned credit */
    at("SF=63\r");
    assert(!strcmp(text, "\r\n+BRSF: 0\r\n\r\nOK\r\n"));

    /* The one initial credit is spent: the next answer waits. */
    at("AT+CIND=?\r");
    assert(!text[0]);
    peer(0x0b, UIH | PF, 1, NULL, 0);
    assert(sent_count == 1 && sent_length[0] == 100 + 4);
    peer(0x0b, UIH | PF, 20, NULL, 0);
    assert(strstr(text, "battchg") && strstr(text, "\r\nOK\r\n"));

    at("AT+CIND?\r");
    assert(strstr(text, "+CIND: 1,0,0,0,5,0,5"));
    at("AT+CMER=3,0,0,0\r");
    assert(strstr(text, "OK") && !state.slc_reported);
    at("AT+CHLD=?\r");
    assert(strstr(text, "ERROR"));
    at("AT+CMER=3,0,0,1\r");
    assert(strstr(text, "OK") && state.slc_reported);
    at("AT+CLIP=1\rAT+CLCC\r");
    assert(!strcmp(text, "\r\nOK\r\n\r\nOK\r\n"));

    /* Incoming call, answered then released by the hands-free unit. */
    peer(0x0b, UIH | PF, 60, NULL, 0);
    forget();
    call_tick(1000);
    call_start();
    assert(!strcmp(text, "\r\n+CIEV: 3,1\r\n\r\nRING\r\n\r\n+CLIP: \"0639980000\",129\r\n"));
    forget();
    call_tick(3999);
    assert(!sent_count);
    call_tick(4000);
    assert(strstr(text, "RING") && !strstr(text, "CIEV"));
    at("AT+CLCC\r");
    assert(strstr(text, "+CLCC: 1,1,4,0,0,"));
    at("ATA\r");
    assert(strstr(text, "OK\r\n\r\n+CIEV: 2,1\r\n\r\n+CIEV: 3,0"));
    assert(events == 1 && event[0] == 4 && event[11] == 0); /* SCO connection request */
    at("AT+CIND?\r");
    assert(strstr(text, "+CIND: 1,1,0,"));
    at("AT+CHUP\r");
    assert(strstr(text, "OK\r\n\r\n+CIEV: 2,0") && call.stage == CALL_IDLE);
    assert(events == 2 && event[0] == 3 && event[2]); /* pending request abandoned */
    at("ATA\r");
    assert(strstr(text, "ERROR"));

    /* Answered on the phone, ended by the phone. */
    call_start();
    forget();
    call_answer();
    assert(strstr(text, "+CIEV: 2,1") && call.stage == CALL_ACTIVE);
    forget();
    call_end();
    assert(strstr(text, "+CIEV: 2,0") && call.stage == CALL_IDLE);
    call_start();

    char longline[101];
    memset(longline, 'A', 100);
    longline[100] = 0;
    at(longline);
    at(longline);
    at("\r");
    assert(strstr(text, "ERROR"));

    peer(0x0b, DISC | PF, -1, NULL, 0);
    assert(sent_count == 1 && sent[0][1] == (UA | PF) && !state.open && !state.slc);
    peer(0x03, DISC | PF, -1, NULL, 0);
    assert(!state.mux);

    /* The ringing call died with its channel. A new request waits for the next connection. */
    assert(call.stage == CALL_IDLE);
    call_start();
    hfp_start(1);
    hfp_receive(sabm0, sizeof(sabm0));
    assert(call.stage == CALL_PENDING);
    state.open = state.slc_reported = indications = true;
    forget();
    call_tick(9000);
    assert(call.stage == CALL_INCOMING && strstr(text, "RING"));
    call_reset();
    assert(call.stage == CALL_IDLE);
    puts("HFP self-test passed");
    return 0;
}
#endif
