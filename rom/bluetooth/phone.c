/* SPDX-License-Identifier: MIT */
/* One synthetic classic phone on a disposable controller. No radio or persistent keys. */
#include "phone.h"
#include "hf.h"
#include "media.h"
#include "sco.h"
#include <stdio.h>
#include <string.h>

#define ADDRESS 2, 0x53, 0, 0x5e, 0, 0
#define FEATURES 0xff, 0x38, 1, 0x70, 0, 0, 1, 0
#define EVENT(...)                                                                                           \
    do {                                                                                                     \
        const uint8_t e[] = {__VA_ARGS__};                                                                   \
        controller_send(5, e, sizeof e);                                                                     \
    } while (0)

static const uint8_t address[] = {ADDRESS};
static enum { IDLE, PAGING, CONNECTED, PIN, BONDED } link_state;
enum { SDP = 0x40, RFCOMM, MEDIA, STREAM, AVCTP };
/* Blue keeps RFCOMM open while probing for other services over SDP. */
static struct channel {
    uint16_t guest;
    uint8_t request;
    bool configured, confirmed;
} channels[AVCTP - SDP + 1];
static uint8_t next_id;
static bool returning, out_of_range;
/* Blue may open L2CAP before the controller completes authentication. */
static uint8_t deferred[64];
static size_t deferred_size;
static const uint8_t token[16] = "offline BT test";
static unsigned le(const uint8_t *p) { return p[0] | p[1] << 8; }

static void clear_link(void)
{
    link_state = IDLE;
    memset(channels, 0, sizeof channels);
    next_id = 0;
    deferred_size = 0;
    media_reset();
    call_reset();
}

void phone_reset(void)
{
    clear_link();
    returning = out_of_range = false;
}

void phone_control(uint8_t command)
{
    if (command == 'R')
        out_of_range = false;
    if (link_state != BONDED)
        return;
    if (command == 'C' && channels[RFCOMM - SDP].confirmed)
        call_start();
    if (command == 'D' || command == 'L') {
        out_of_range = command == 'L';
        EVENT(5, 4, 0, 1, 0, 8);
        clear_link();
        returning = true;
        fprintf(stderr, "CTLAB link lost\n");
    }
}

void phone_tick(unsigned ms)
{
    call_tick(ms);
    if (link_state == BONDED && channels[RFCOMM - SDP].confirmed)
        media_tick(ms);
}

void phone_scan(unsigned mode)
{
    fprintf(stderr, "CTLAB scan=%u\n", mode);
    if (mode == 3 && link_state == IDLE && !returning) {
        link_state = PAGING;
        EVENT(4, 10, ADDRESS, 0x0c, 0x02, 0x20, 1);
    }
}

bool phone_command(const uint8_t *p, size_t n)
{
    if (n < 3 || n != 3u + p[2])
        return false;
    if (link_state == BONDED && sco_command(p, n))
        return true;
    bool peer = n >= 9 && !memcmp(address, p + 3, 6);
    if (returning && peer && le(p) == 0x0405 && n == 16 && link_state == IDLE) {
        EVENT(15, 4, 0, 1, 5, 4);
        if (out_of_range) {
            EVENT(3, 11, 4, 0, 0, ADDRESS, 1, 0);
            fprintf(stderr, "CTLAB page timeout\n");
            return true;
        }
        link_state = CONNECTED;
        EVENT(3, 11, 0, 1, 0, ADDRESS, 1, 0);
        fprintf(stderr, "CTLAB guest reconnected\n");
        return true;
    }
    if (link_state == PAGING && le(p) == 0x0409 && peer && n == 10 && p[9] <= 1) {
        link_state = CONNECTED;
        EVENT(15, 4, 0, 1, 9, 4);
        EVENT(3, 11, 0, 1, 0, ADDRESS, 1, 0);
        fprintf(stderr, "CTLAB acl accepted\n");
        return true;
    }
    if (link_state < CONNECTED)
        return false;
    if (le(p) == 0x0419 && n == 13 && peer) {
        uint8_t name[257] = {7, 255, 0, ADDRESS};
        memcpy(name + 9, "Lab Phone", 9);
        EVENT(15, 4, 0, 1, 0x19, 4);
        controller_send(5, name, sizeof name);
        return true;
    }
    if (returning && link_state == PIN && peer && le(p) == 0x040b && n == 25) {
        EVENT(14, 10, 1, 11, 4, 0, ADDRESS);
        if (!memcmp(p + 9, token, sizeof token)) {
            link_state = BONDED;
            returning = false;
            EVENT(6, 3, 0, 1, 0);
            fprintf(stderr, "CTLAB bond restored\n");
            if (deferred_size) {
                phone_acl(deferred, deferred_size);
                deferred_size = 0;
            }
        } else {
            EVENT(6, 3, 5, 1, 0);
            EVENT(5, 4, 0, 1, 0, 5);
            phone_reset();
        }
        return true;
    }
    if (!returning && link_state == PIN && le(p) == 0x040d && n == 26 && peer) {
        EVENT(14, 10, 1, 13, 4, 0, ADDRESS);
        if (p[9] != 4 || memcmp(p + 10, "1234", 4)) {
            EVENT(6, 3, 5, 1, 0);
            EVENT(5, 4, 0, 1, 0, 5);
            phone_reset();
            return true;
        }
        /* The synthetic phone entered the same test PIN. The token exists only in this guest. */
        uint8_t key[25] = {0x18, 23, ADDRESS};
        memcpy(key + 8, token, sizeof token);
        controller_send(5, key, sizeof key);
        EVENT(6, 3, 0, 1, 0);
        link_state = BONDED;
        fprintf(stderr, "CTLAB phone matched\n");
        return true;
    }
    if (le(p) == 0x080b && peer && n == 10 && p[9] <= 1) {
        EVENT(15, 4, 0, 1, 11, 8);
        EVENT(0x12, 8, 0, ADDRESS, p[9]);
        return true;
    }
    if (n < 5 || le(p + 3) != 1)
        return false;
    switch (le(p)) {
    case 0x0411: /* Authenticate the existing connection with its matched PIN. */
        if (n != 5 || link_state != BONDED)
            return false;
        EVENT(15, 4, 0, 1, 0x11, 4);
        EVENT(6, 3, 0, 1, 0);
        break;
    case 0x0413: /* Controller status only. The offline ACL transport is in memory. */
        if (n != 6 || link_state != BONDED || p[5] > 1)
            return false;
        EVENT(15, 4, 0, 1, 0x13, 4);
        EVENT(8, 4, 0, 1, 0, p[5]);
        break;
    case 0x0406:
        if (n != 6)
            return false;
        EVENT(15, 4, 0, 1, 6, 4);
        EVENT(5, 4, 0, 1, 0, 0x16);
        phone_reset();
        break;
    case 0x041b:
        if (n != 5)
            return false;
        EVENT(15, 4, 0, 1, 0x1b, 4);
        EVENT(11, 11, 0, 1, 0, FEATURES);
        break;
    case 0x041c:
        if (n != 6)
            return false;
        EVENT(15, 4, 0, 1, 0x1c, 4);
        EVENT(0x23, 13, 0, 1, 0, p[5], 0, FEATURES);
        break;
    case 0x041d:
        if (n != 5)
            return false;
        EVENT(15, 4, 0, 1, 0x1d, 4);
        EVENT(0x0c, 8, 0, 1, 0, 4, 10, 0, 1, 0);
        break;
    case 0x041f: /* Clock offset */
        if (n != 5)
            return false;
        EVENT(15, 4, 0, 1, 0x1f, 4);
        EVENT(0x1c, 5, 0, 1, 0, 0, 0);
        break;
    case 0x0807: /* QoS Setup */
        if (n != 23)
            return false;
        EVENT(15, 4, 0, 1, 7, 8);
        uint8_t qos[23] = {13, 21, 0};
        memcpy(qos + 3, p + 3, 20);
        controller_send(5, qos, sizeof qos);
        break;
    case 0x0803: /* Sniff mode */
        if (n != 13)
            return false;
        EVENT(15, 4, 0, 1, 3, 8);
        EVENT(0x14, 6, 0, 1, 0, 2, p[5], p[6]);
        break;
    case 0x0804: /* Exit sniff mode */
        if (n != 5)
            return false;
        EVENT(15, 4, 0, 1, 4, 8);
        EVENT(0x14, 6, 0, 1, 0, 0, 0, 0);
        break;
    case 0x080d:
    case 0x0c37:
        if (n != 7)
            return false;
        EVENT(14, 6, 1, p[0], p[1], 0, 1, 0);
        break;
    case 0x0809:
        if (n != 5)
            return false;
        EVENT(14, 7, 1, 9, 8, 0, 1, 0, 1);
        if (link_state == CONNECTED) {
            link_state = PIN;
            EVENT(returning ? 0x17 : 0x16, 6, ADDRESS);
        }
        break;
    default:
        return false;
    }
    return true;
}

static void send_data(unsigned cid, const uint8_t *p, size_t n)
{
    uint8_t packet[310] = {1, 0x20, n + 4, (n + 4) >> 8, n, n >> 8, cid, cid >> 8};
    if (n > sizeof packet - 8)
        return;
    memcpy(packet + 8, p, n);
    controller_send(6, packet, n + 8);
}

#define SIGNAL(...)                                                                                          \
    do {                                                                                                     \
        const uint8_t s[] = {__VA_ARGS__};                                                                   \
        send_data(1, s, sizeof s);                                                                           \
    } while (0)

static uint8_t identifier(void)
{
    if (!++next_id)
        ++next_id;
    return next_id;
}

void media_connect(unsigned index)
{
    if (link_state != BONDED || index > MEDIA_CONTROL)
        return;
    struct channel *ch = &channels[MEDIA + index - SDP];
    if (ch->guest || ch->request)
        return;
    ch->request = identifier();
    SIGNAL(2, ch->request, 4, 0, index == MEDIA_CONTROL ? 0x17 : 0x19, 0, MEDIA + index, 0);
}

void media_send(unsigned index, const uint8_t *p, size_t n)
{
    if (index > MEDIA_CONTROL)
        return;
    struct channel *ch = &channels[MEDIA + index - SDP];
    if (ch->configured && ch->confirmed)
        send_data(ch->guest, p, n);
}

static void configure(struct channel *ch, unsigned guest)
{
    ch->guest = guest;
    ch->request = identifier();
    SIGNAL(4, ch->request, 4, 0, guest, guest >> 8, 0, 0);
}

static void signal_packet(const uint8_t *p, size_t n)
{
    if (n < 6 || le(p + 2) != n - 4 || !p[1])
        return;
    unsigned id = p[1], param = le(p + 4);
    if (p[0] == 2 && n == 8) { /* Connection Request */
        unsigned cid;
        switch (param) {
        case 1: cid = SDP; break;
        case 3: cid = RFCOMM; break;
        case 0x19: cid = channels[MEDIA - SDP].guest ? STREAM : MEDIA; break;
        case 0x17: cid = AVCTP; break;
        default: cid = 0; break;
        }
        if (!cid || channels[cid - SDP].guest || le(p + 6) < 64) {
            SIGNAL(3, id, 8, 0, 0, 0, p[6], p[7], 2, 0, 0, 0);
            return;
        }
        if (cid == RFCOMM)
            hfp_start(1);
        SIGNAL(3, id, 8, 0, cid, 0, p[6], p[7], 0, 0, 0, 0);
        configure(&channels[cid - SDP], le(p + 6));
        return;
    }
    if (p[0] == 3 && n == 12) {
        unsigned cid = le(p + 6);
        if (cid < MEDIA || cid > AVCTP)
            return;
        struct channel *ch = &channels[cid - SDP];
        if (!ch->guest && ch->request == id) {
            if (!le(p + 8) && param >= 64)
                configure(ch, param);
            else if (le(p + 8) != 1)
                ch->request = 0;
        }
        return;
    }
    if (p[0] == 10 && n == 6) { /* Information type not supported */
        SIGNAL(11, id, 4, 0, p[4], p[5], 1, 0);
        return;
    }
    if (param < SDP || param > AVCTP)
        return;
    struct channel *ch = &channels[param - SDP];
    if (!ch->guest)
        return;
    bool open = ch->configured && ch->confirmed;
    if (p[0] == 4 && n >= 8 && le(p + 6) == 0) {
        SIGNAL(5, id, 6, 0, ch->guest, ch->guest >> 8, 0, 0, 0, 0);
        ch->configured = true;
    } else if (p[0] == 5 && n >= 10 && id == ch->request && !le(p + 6) && !le(p + 8)) {
        ch->confirmed = true;
    } else if (p[0] == 6 && n == 8 && le(p + 6) == ch->guest) {
        SIGNAL(7, id, 4, 0, p[4], p[5], p[6], p[7]);
        *ch = (struct channel){0};
        if (param == MEDIA)
            media_reset();
    }
    if (param >= MEDIA && !open && ch->configured && ch->confirmed)
        media_open(param - MEDIA);
}

/* Blue requests one service and one attribute per PDU. */
static void service_discovery(unsigned guest_cid, const uint8_t *p, size_t n)
{
    if (n < 10 || (size_t)(p[3] << 8 | p[4]) != n - 5 || p[n - 1])
        return;
    unsigned uuid = n >= 12 && p[7] == 0x1a ? p[10] << 8 | p[11] : p[8] << 8 | p[9];

    if (p[0] == 2 && ((n == 27 && p[7] == 0x1c) || (n == 15 && p[7] == 0x1a) ||
                      (n == 13 && p[7] == 0x19))) {
        /* Blue also probes a 128-bit service. An empty result lets it finish discovery. */
        unsigned record = n == 27 ? 0 : uuid == 0x111f || uuid == 0x1002 ? 1 :
                          uuid == 0x110a ? 2 : uuid == 0x110c ? 3 : 0;
        unsigned found = record != 0;
        uint8_t resp[] = {3, p[1], p[2], 0, 5 + 4 * found, 0, found, 0, found, 0, 1, 0, record, 0};
        send_data(guest_cid, resp, 10 + 4 * found);
    } else if (p[0] == 4 && n == 17 && p[13] == 9) {
        if (p[5] || p[6] != 1 || p[7] || p[8] < 1 || p[8] > 3)
            return;
        bool audio = p[8] == 2, remote = p[8] == 3;
        unsigned attr = p[14] << 8 | p[15];

        static const uint8_t classes[] = {0x35, 6, 0x19, 0x11, 0x1f, 0x19, 0x12, 3};
        static const uint8_t protocols[] = {0x35, 12, 0x35, 3, 0x19, 1, 0, 0x35, 5, 0x19, 0, 3, 8, 1};
        const uint8_t media_class[] = {0x35, 3, 0x19, 0x11, audio ? 10 : 12};
        const uint8_t transport[] = {0x35, 16, 0x35, 6, 0x19, 1, 0, 9, 0, audio ? 0x19 : 0x17,
                                     0x35, 6, 0x19, 0, audio ? 0x19 : 0x17, 9, 1, audio ? 2 : 0};
        const uint8_t profile[] = {0x35, 8, 0x35, 6, 0x19, 0x11, audio ? 13 : 14, 9, 1, audio ? 2 : 0};
        static const uint8_t profiles[] = {0x35, 8, 0x35, 6, 0x19, 0x11, 0x1e, 9, 1, 5};
        const uint8_t features[] = {9, 0, audio || remote};
        static const uint8_t name[] = {0x25, 3, 'L', 'a', 'b'};
        static const uint8_t network[] = {8, 1};
        uint8_t resp[40] = {5, p[1], p[2], 0, 5, 0, 2, 0x35, 0, 9, p[14], p[15]};
        size_t len = 0;
#define ATTRIBUTE(id, a)                                                                                     \
    case id:                                                                                                 \
        len = sizeof a;                                                                                      \
        memcpy(resp + 12, a, len);                                                                           \
        break
        if (audio || remote) {
            switch (attr) {
                ATTRIBUTE(1, media_class);
                ATTRIBUTE(4, transport);
                ATTRIBUTE(9, profile);
                ATTRIBUTE(0x100, name);
                ATTRIBUTE(0x311, features);
            }
        } else switch (attr) {
            ATTRIBUTE(1, classes);
            ATTRIBUTE(4, protocols);
            ATTRIBUTE(9, profiles);
            ATTRIBUTE(0x100, name);
            ATTRIBUTE(0x301, network);
            ATTRIBUTE(0x311, features);
        }
#undef ATTRIBUTE
        if (len) {
            resp[8] = 3 + len;
            resp[6] = 5 + len;
            resp[4] = 8 + len;
        } else {
            resp[9] = 0; /* Empty sequence, no continuation. */
        }
        send_data(guest_cid, resp, resp[4] + 5);
    }
}

void phone_acl(const uint8_t *p, size_t n)
{
    /* shortcut: only complete L2CAP frames, add reassembly for larger profiles. */
    if (returning && link_state >= CONNECTED && !deferred_size && n >= 8 &&
        n <= sizeof deferred && le(p + 6) == 1) {
        memcpy(deferred, p, n);
        deferred_size = n;
        return;
    }
    if (link_state != BONDED || n < 8 || (le(p) & 0xfff) != 1 || le(p + 2) != n - 4 || le(p + 4) != n - 8)
        return;
    EVENT(0x13, 5, 1, 1, 0, 1, 0);
    unsigned cid = le(p + 6);
    p += 8;
    n -= 8;
    if (cid == 1) {
        signal_packet(p, n);
    } else if (cid >= SDP && cid <= AVCTP) {
        struct channel *ch = &channels[cid - SDP];
        if (!ch->confirmed || !ch->configured)
            return;
        if (cid == SDP)
            service_discovery(ch->guest, p, n);
        else if (cid == RFCOMM)
            hfp_receive(p, n);
        else
            media_receive(cid - MEDIA, p, n);
    }
}

void hfp_send(const uint8_t *p, size_t n) { send_data(channels[RFCOMM - SDP].guest, p, n); }

#ifdef PHONE_SELFTEST
#include <assert.h>

static int bonded, rejected, empty;

void controller_send(unsigned channel, const uint8_t *p, size_t n)
{
    if (channel == 6) {
        assert(n == 18 && p[8] == 5 && p[15] == 0x35 && !p[16] && !p[17]);
        ++empty;
        return;
    }
    assert(channel == 5 && n == 2u + p[1]);
    if (p[0] == 0x18)
        ++bonded;
    if (p[0] == 6 && p[2])
        ++rejected;
}

int main(void)
{
    const uint8_t accept[] = {9, 4, 7, ADDRESS, 1};
    const uint8_t role[] = {9, 8, 2, 1, 0};
    uint8_t pin[26] = {13, 4, 23, ADDRESS, 4, '1', '2', '3', '5'};
    const uint8_t auth[] = {0x11, 4, 2, 1, 0};
    const uint8_t drop[] = {6, 4, 3, 1, 0, 0x13};

    phone_reset();
    phone_scan(2);
    assert(!phone_command(accept, sizeof accept));
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        phone_scan(3);
        assert(phone_command(accept, sizeof accept));
        assert(!phone_command(auth, sizeof auth));
        assert(phone_command(role, sizeof role));
        assert(!phone_command(pin, sizeof pin - 1));
        assert(phone_command(pin, sizeof pin));
        assert(bonded == (int)attempt && rejected == 1);
        assert(phone_command(auth, sizeof auth) == (attempt == 1));
        pin[13] = '4';
    }
    const uint8_t missing[] = {4,0,1,0,12,0,1,0,1,0,64,0x35,3,9,0xff,0xff,0};
    service_discovery(64, missing, sizeof missing);
    assert(empty == 1);
    const uint8_t page[16] = {5, 4, 13, ADDRESS};
    uint8_t reply[25] = {11, 4, 22, ADDRESS};
    memcpy(reply + 9, token, sizeof token);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        phone_control('D');
        assert(!phone_command(auth, sizeof auth));
        assert(phone_command(page, sizeof page));
        assert(phone_command(role, sizeof role));
        assert(!phone_command(pin, sizeof pin));
        assert(phone_command(reply, sizeof reply));
        assert(phone_command(auth, sizeof auth));
    }
    assert(phone_command(drop, sizeof drop));
    assert(!phone_command(auth, sizeof auth));
    puts("Phone self-test passed");
}
#endif
