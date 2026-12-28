/* SPDX-License-Identifier: MIT
 * One synthetic SCO link (handle 2) beside the ACL link (handle 1). No radio, no codec, no recording.
 */
#include "sco.h"
#include "phone.h"

#include <stdio.h>
#include <string.h>

enum {
    ACL_HANDLE = 1,
    SCO_HANDLE = 2,
    PACKET = 48, /* HCI SCO payload: 3 ms of 16-bit mono */
    SECOND = 8000,
};
/* Same address as the phone in phone.c. */
#define ADDRESS 2, 0x53, 0, 0x5e, 0, 0

#define EVENT(...)                                                                                           \
    do {                                                                                                     \
        const uint8_t e[] = {__VA_ARGS__};                                                                   \
        controller_send(5, e, sizeof e);                                                                     \
    } while (0)

static struct {
    enum { OFF, REQUESTED, ON } link;
    unsigned to_phone, nonzero, peak, from_phone, hci_in, hci_out;
    unsigned tone;
    unsigned start_ms, sent;
    bool paced;
} sco;

/* 800 Hz square wave at 8 kHz. */
static void tone(uint8_t *p)
{
    unsigned sample = sco.tone++ / 5 % 2 ? 0xf000 : 0x1000;

    p[0] = sample;
    p[1] = sample >> 8;
}

void sco_reset(void)
{
    memset(&sco, 0, sizeof sco);
}

static void metrics(const char *by)
{
    fprintf(stderr,
            "CTLAB sco_closed by=%s pcm_to_phone=%u pcm_nonzero=%u pcm_peak=%u pcm_from_phone=%u "
            "hci_in=%u hci_out=%u\n",
            by, sco.to_phone, sco.nonzero, sco.peak, sco.from_phone, sco.hci_in, sco.hci_out);
}

/* link_type 0 is SCO. synchronous selects the event matching the command the host used. */
static void complete(uint8_t status, bool synchronous)
{
    if (synchronous) {
        /* Interval 6 slots, no retransmission window or lengths for SCO, CVSD air mode. */
        EVENT(0x2c, 17, status, SCO_HANDLE, 0, ADDRESS, 0, 6, 0, 0, 0, 0, 0, 2);
    } else {
        EVENT(3, 11, status, SCO_HANDLE, 0, ADDRESS, 0, 0);
    }
}

void sco_open(void)
{
    if (sco.link != OFF) {
        return;
    }
    sco_reset();
    sco.link = REQUESTED;
    fprintf(stderr, "CTLAB sco_request\n");
    EVENT(4, 10, ADDRESS, 0x0c, 0x02, 0x20, 0);
}

void sco_close(void)
{
    if (sco.link == ON) {
        EVENT(5, 4, 0, SCO_HANDLE, 0, 0x13);
        metrics("phone");
    } else if (sco.link == REQUESTED) {
        complete(0x10, false); /* accept timeout */
    }
    sco.link = OFF;
}

bool sco_command(const uint8_t *p, size_t n)
{
    static const uint8_t address[] = {ADDRESS};

    if (!p || n < 5 || n != 3u + p[2]) {
        return false;
    }
    unsigned opcode = p[0] | p[1] << 8, handle = p[3] | p[4] << 8;
    bool peer = n >= 9 && !memcmp(p + 3, address, sizeof address);
    bool accept = sco.link == REQUESTED && peer &&
                  ((opcode == 0x0409 && n == 10) || (opcode == 0x0429 && n == 24));
    bool reject = sco.link == REQUESTED && peer && (opcode == 0x040a || opcode == 0x042a) && n == 10;
    bool setup = sco.link != ON && handle == ACL_HANDLE &&
                 ((opcode == 0x0407 && n == 7) || (opcode == 0x0428 && n == 20));
    bool drop = sco.link == ON && handle == SCO_HANDLE && opcode == 0x0406 && n == 6;

    if (!accept && !reject && !setup && !drop) {
        return false;
    }
    EVENT(0x0f, 4, 0, 1, p[0], p[1]);
    if (accept || setup) {
        if (sco.link == OFF) {
            sco_reset();
        }
        sco.link = ON;
        complete(0, opcode == 0x0429 || opcode == 0x0428);
        fprintf(stderr, "CTLAB sco_connected opcode=%04x\n", opcode);
    } else if (reject) {
        sco.link = OFF;
        complete(p[9], opcode == 0x042a);
        fprintf(stderr, "CTLAB sco_rejected reason=%u\n", p[9]);
    } else {
        sco.link = OFF;
        EVENT(5, 4, 0, SCO_HANDLE, 0, 0x16);
        metrics("guest");
    }
    return true;
}

void sco_receive(const uint8_t *p, size_t n)
{
    if (sco.link != ON || !p || n < 3 || ((p[0] | p[1] << 8) & 0xfff) != SCO_HANDLE || p[2] != n - 3) {
        return;
    }
    if (!sco.hci_in++) {
        fprintf(stderr, "CTLAB sco_hci_audio length=%u\n", p[2]);
    }
}

void sco_tick(unsigned ms)
{
    /* shortcut: HCI audio starts once the host sends some, since the stock guest uses PCM. */
    if (sco.link != ON || !sco.hci_in) {
        return;
    }
    if (!sco.paced) {
        sco.paced = true;
        sco.start_ms = ms;
    }
    unsigned due = (ms - sco.start_ms) * 16; /* bytes */

    if (due - sco.sent > 4 * PACKET) {
        sco.sent = due - 4 * PACKET; /* drop audio instead of bursting after a stall */
    }
    while (due - sco.sent >= PACKET) {
        uint8_t packet[3 + PACKET] = {SCO_HANDLE, 0, PACKET};

        for (size_t i = 3; i < sizeof packet; i += 2) {
            tone(packet + i);
        }
        controller_send(7, packet, sizeof packet);
        sco.sent += PACKET;
        sco.hci_out++;
    }
}

bool sco_pcm_read(uint8_t *p, size_t n)
{
    if (sco.link != ON) {
        return false;
    }
    for (size_t i = 0; i + 4 <= n; i += 4) {
        tone(p + i);
        memcpy(p + i + 2, p + i, 2);
        if (++sco.from_phone == SECOND) {
            fprintf(stderr, "CTLAB sco_pcm_from_phone frames=%u\n", SECOND);
        }
    }
    return true;
}

void sco_pcm_write(const uint8_t *p, size_t n)
{
    if (sco.link != ON) {
        return;
    }
    for (size_t i = 0; i + 4 <= n; i += 4) {
        unsigned loudest = 0;

        for (size_t slot = 0; slot < 4; slot += 2) {
            int sample = (int16_t)(p[i + slot] | p[i + slot + 1] << 8);
            unsigned level = sample < 0 ? -sample : sample;

            loudest = level > loudest ? level : loudest;
        }
        sco.nonzero += !!loudest;
        sco.peak = loudest > sco.peak ? loudest : sco.peak;
        if (++sco.to_phone == SECOND) {
            fprintf(stderr, "CTLAB sco_pcm_to_phone frames=%u nonzero=%u peak=%u\n", SECOND,
                    sco.nonzero, sco.peak);
        }
    }
}

#ifdef SCO_SELFTEST
#include <assert.h>

static uint8_t sent[64];
static size_t events, audio;

void controller_send(unsigned channel, const uint8_t *p, size_t n)
{
    assert(n <= sizeof sent);
    if (channel == 7) {
        assert(n == 3 + PACKET && p[0] == SCO_HANDLE && p[2] == PACKET);
        audio++;
        return;
    }
    assert(channel == 5 && n == 2u + p[1]);
    memcpy(sent, p, n);
    events++;
}

int main(void)
{
    const uint8_t accept_acl[] = {0x09, 0x04, 7, ADDRESS, 1};
    uint8_t accept_sync[24] = {0x29, 0x04, 21, ADDRESS};
    const uint8_t setup[20] = {0x28, 0x04, 17, ACL_HANDLE, 0};
    const uint8_t drop[] = {0x06, 0x04, 3, SCO_HANDLE, 0, 0x13};
    const uint8_t drop_acl[] = {0x06, 0x04, 3, ACL_HANDLE, 0, 0x13};
    const uint8_t data[] = {SCO_HANDLE, 0, 2, 0, 0};
    uint8_t pcm[64] = {0};

    assert(!sco_command(accept_acl, sizeof accept_acl) && !events); /* ACL accept stays with the phone */
    sco_open();
    assert(events == 1 && sent[0] == 4 && sent[11] == 0);
    assert(!sco_pcm_read(pcm, sizeof pcm) && !pcm[1]);
    assert(!sco_command(accept_sync, sizeof accept_sync - 1));
    assert(sco_command(accept_sync, sizeof accept_sync));
    assert(events == 3 && sent[0] == 0x2c && !sent[2] && sent[3] == SCO_HANDLE && sent[18] == 2);
    assert(!sco_command(drop_acl, sizeof drop_acl));
    assert(sco_pcm_read(pcm, sizeof pcm) && pcm[1] == 0x10 && pcm[3] == 0x10 && pcm[21] == 0xf0);
    sco_pcm_write(pcm, sizeof pcm);
    assert(sco.to_phone == 16 && sco.nonzero == 16 && sco.peak == 4096 && sco.from_phone == 16);

    sco_tick(100);
    assert(!audio); /* PCM route until the host sends HCI audio */
    sco_receive(data, sizeof data - 1);
    sco_receive(data, sizeof data);
    sco_tick(1000);
    sco_tick(1005);
    assert(audio == 1 && sco.hci_in == 1);
    sco_tick(9000);
    assert(audio == 5); /* bounded catch-up */

    assert(sco_command(drop, sizeof drop) && sent[0] == 5 && sent[5] == 0x16 && sco.link == OFF);
    assert(sco_command(setup, sizeof setup) && sent[0] == 0x2c && sco.link == ON && !sco.to_phone);
    sco_close();
    assert(sent[0] == 5 && sent[5] == 0x13 && sco.link == OFF);
    sco_open();
    assert(sco_command(accept_acl, sizeof accept_acl) && sent[0] == 3 && sent[11] == 0);
    sco_close();
    sco_open();
    sco_close();
    assert(sent[0] == 3 && sent[2] == 0x10);
    puts("SCO self-test passed");
    return 0;
}
#endif
