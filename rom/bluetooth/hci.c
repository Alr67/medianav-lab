/* SPDX-License-Identifier: MIT
 * Offline simulated classic Bluetooth HCI controller. No radio, no links, no pairing.
 * Commands that need a peer or a later event are rejected as unknown.
 */
#include "hci.h"

#include <stdbool.h>
#include <string.h>

enum {
    STATUS_OK = 0x00,
    STATUS_UNKNOWN_COMMAND = 0x01,
    STATUS_INVALID_PARAMETERS = 0x12,
};

/* Supported Commands bit number: octet * 8 + bit. */
#define BIT(octet, bit) ((octet) * 8 + (bit))

/* Stored settings. The read command returns what the write command stored. */
static const struct setting {
    uint16_t read, write;
    uint8_t read_bit, write_bit, size;
    uint8_t initial[4];
} settings[] = {
    { 0x080e, 0x080f, BIT(5, 3), BIT(5, 4), 2, { 0 } },                /* default link policy */
    { 0x0c09, 0x0c0a, BIT(6, 2), BIT(6, 3), 1, { 0 } },                /* PIN type */
    { 0x0c15, 0x0c16, BIT(7, 2), BIT(7, 3), 2, { 0x40, 0x1f } },       /* accept timeout */
    { 0x0c17, 0x0c18, BIT(7, 4), BIT(7, 5), 2, { 0x00, 0x20 } },       /* page timeout */
    { 0x0c19, 0x0c1a, BIT(7, 6), BIT(7, 7), 1, { 0 } },                /* scan enable */
    { 0x0c1b, 0x0c1c, BIT(8, 0), BIT(8, 1), 4, { 0x00, 0x08, 0x12 } }, /* page scan activity */
    { 0x0c1d, 0x0c1e, BIT(8, 2), BIT(8, 3), 4, { 0x00, 0x10, 0x12 } }, /* inquiry scan activity */
    { 0x0c1f, 0x0c20, BIT(8, 4), BIT(8, 5), 1, { 0 } },                /* authentication enable */
    { 0x0c21, 0x0c22, BIT(8, 6), BIT(8, 7), 1, { 0 } },                /* encryption mode */
    { 0x0c23, 0x0c24, BIT(9, 0), BIT(9, 1), 3, { 0 } },                /* class of device */
    { 0x0c25, 0x0c26, BIT(9, 2), BIT(9, 3), 2, { 0x60, 0x00 } },       /* voice setting */
    { 0x0c29, 0x0c2a, BIT(9, 6), BIT(9, 7), 1, { 1 } },                /* broadcast retransmissions */
    { 0x0c2b, 0x0c2c, BIT(10, 0), BIT(10, 1), 1, { 0 } },              /* hold mode activity */
    { 0x0c2e, 0x0c2f, BIT(10, 3), BIT(10, 4), 1, { 0 } },              /* SCO flow control */
    { 0x0c39, 0x0c3a, BIT(11, 3), BIT(11, 4), 4, { 1, 0x33, 0x8b, 0x9e } }, /* one IAC: GIAC */
    { 0x0c3b, 0x0c3c, BIT(11, 5), BIT(11, 6), 1, { 0 } },              /* page scan period */
    { 0x0c42, 0x0c43, BIT(12, 4), BIT(12, 5), 1, { 0 } },              /* inquiry scan type */
    { 0x0c44, 0x0c45, BIT(12, 6), BIT(12, 7), 1, { 0 } },              /* inquiry mode */
    { 0x0c46, 0x0c47, BIT(13, 0), BIT(13, 1), 1, { 0 } },              /* page scan type */
};
#define SETTINGS (sizeof(settings) / sizeof(settings[0]))

/* Supported commands without a stored read/write pair. */
static const uint8_t other_bits[] = {
    BIT(5, 6),  BIT(5, 7),  BIT(6, 0),  BIT(6, 5),  BIT(6, 7),  BIT(7, 0),  BIT(7, 1),
    BIT(10, 5), BIT(10, 6), BIT(11, 2), BIT(14, 3), BIT(14, 5), BIT(14, 7), BIT(15, 1),
    BIT(17, 0), BIT(17, 1),
};

static struct {
    bool ready;
    uint8_t value[SETTINGS][4];
    uint8_t name[248];
    uint8_t inquiry_response[241]; /* FEC flag and data */
} state;

void hci_reset(void)
{
    static const char name[] = "MediaNav simulated BT";

    memset(&state, 0, sizeof(state));
    for (size_t i = 0; i < SETTINGS; i++) {
        memcpy(state.value[i], settings[i].initial, sizeof(state.value[i]));
    }
    memcpy(state.name, name, sizeof(name));
    state.ready = true;
}

static unsigned le16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static bool scan_activity(const uint8_t *p)
{
    unsigned interval = le16(p), window = le16(p + 2);

    return interval >= 0x12 && interval <= 0x1000 && !(interval & 1) &&
           window >= 0x11 && window <= interval;
}

static bool valid_setting(uint16_t opcode, const uint8_t *p)
{
    switch (opcode) {
    case 0x080f: return le16(p) <= 0x000f;
    case 0x0c16: return le16(p) >= 1 && le16(p) <= 0xb540;
    case 0x0c18: return le16(p) >= 1;
    case 0x0c1a: return p[0] <= 3;
    case 0x0c1c:
    case 0x0c1e: return scan_activity(p);
    case 0x0c22: return p[0] <= 2;
    case 0x0c24:
    case 0x0c2a: return true;
    case 0x0c26: return le16(p) <= 0x03ff;
    case 0x0c2c: return p[0] <= 7;
    case 0x0c3a: return p[0] == 1 && p[1] <= 0x3f && p[2] == 0x8b && p[3] == 0x9e;
    case 0x0c3c:
    case 0x0c45: return p[0] <= 2;
    default: return p[0] <= 1; /* 0c0a 0c20 0c2f 0c43 0c47 */
    }
}

static bool valid_event_filter(const uint8_t *p, size_t n)
{
    if (n == 1) {
        return p[0] == 0;
    }
    if (n < 2 || n > 255) {
        return false;
    }
    if (p[0] == 1) { /* inquiry result: all, class of device, address */
        return p[1] <= 2 && n == (p[1] ? 8 : 2);
    }
    if (p[0] == 2) { /* connection setup: same conditions plus auto accept flag */
        return p[1] <= 2 && n == (p[1] ? 9 : 3) && p[n - 1] >= 1 && p[n - 1] <= 3;
    }
    return false;
}

/*
 * Fills ret (status first) and returns its size, or 0 for an unsupported opcode.
 * n is out of range for every command when the packet length is inconsistent.
 */
static size_t execute(uint16_t opcode, const uint8_t *p, size_t n, uint8_t *ret)
{
    static const uint8_t address[] = HCI_BD_ADDR;
    static const uint8_t version[] = {
        4,                                         /* HCI 2.1 */
        HCI_CSR_BUILD & 0xff, HCI_CSR_BUILD >> 8,
        4,                                         /* LMP 2.1 */
        10, 0,                                     /* Cambridge Silicon Radio */
        HCI_CSR_BUILD & 0xff, HCI_CSR_BUILD >> 8,
    };
    /*
     * Multi-slot, encryption and low-power bits, SCO with HV2/HV3 and CVSD,
     * interlaced scans, RSSI and extended inquiry results. No Secure Simple Pairing.
     */
    static const uint8_t features[] = { 0xff, 0x38, 0x01, 0x70, 0, 0, 0x01, 0 };
    /* ACL 310 bytes x 10, SCO 64 bytes x 8, as CSR BlueCore parts report. */
    static const uint8_t buffers[] = { 0x36, 0x01, 64, 10, 0, 8, 0 };
    const uint8_t *data = NULL;
    size_t size = 0, expected = 0;
    bool valid = true;

    ret[0] = STATUS_OK;
    for (size_t i = 0; i < SETTINGS; i++) {
        const struct setting *s = &settings[i];

        if (opcode == s->read) {
            data = state.value[i];
            size = s->size;
            goto done;
        }
        if (opcode == s->write) {
            if (n != s->size || !valid_setting(opcode, p)) {
                ret[0] = STATUS_INVALID_PARAMETERS;
            } else {
                memcpy(state.value[i], p, n);
            }
            return 1;
        }
    }

    switch (opcode) {
    case 0x0c01: /* Set Event Mask */
        expected = 8;
        break;
    case 0x0c03: /* Reset */
        if (n == 0) {
            hci_reset();
        }
        break;
    case 0x0c05: /* Set Event Filter; nothing to filter without a radio */
        expected = n;
        valid = valid_event_filter(p, n);
        break;
    case 0x0c0d:   /* Read Stored Link Key: none are ever stored */
    case 0x0c12: { /* Delete Stored Link Key */
        expected = 7;
        valid = n == 7 && p[6] <= 1;
        /* max keys and keys read, or keys deleted: all zero */
        size = opcode == 0x0c0d ? 4 : 2;
        static const uint8_t none[4];
        data = none;
        break;
    }
    case 0x0c13: /* Write Local Name */
        expected = sizeof(state.name);
        if (n == expected) {
            memcpy(state.name, p, n);
        }
        break;
    case 0x0c14: /* Read Local Name */
        data = state.name;
        size = sizeof(state.name);
        break;
    case 0x0c31: /* Set Controller To Host Flow Control; no data is ever sent */
        expected = 1;
        valid = n == 1 && p[0] <= 3;
        break;
    case 0x0c33: /* Host Buffer Size */
        expected = 7;
        break;
    case 0x0c38: { /* Read Number Of Supported IAC */
        static const uint8_t one = 1;
        data = &one;
        size = 1;
        break;
    }
    case 0x0c51: /* Read Extended Inquiry Response */
        data = state.inquiry_response;
        size = sizeof(state.inquiry_response);
        break;
    case 0x0c52: /* Write Extended Inquiry Response; stored, never transmitted */
        expected = sizeof(state.inquiry_response);
        valid = n == expected && p[0] <= 1;
        if (valid) {
            memcpy(state.inquiry_response, p, n);
        }
        break;
    case 0x1001: /* Read Local Version Information */
        data = version;
        size = sizeof(version);
        break;
    case 0x1002: /* Read Local Supported Commands */
        if (n != 0) {
            ret[0] = STATUS_INVALID_PARAMETERS;
            return 1;
        }
        memset(ret + 1, 0, 64);
        for (size_t i = 0; i < SETTINGS; i++) {
            ret[1 + settings[i].read_bit / 8] |= 1 << (settings[i].read_bit % 8);
            ret[1 + settings[i].write_bit / 8] |= 1 << (settings[i].write_bit % 8);
        }
        for (size_t i = 0; i < sizeof(other_bits); i++) {
            ret[1 + other_bits[i] / 8] |= 1 << (other_bits[i] % 8);
        }
        return 65;
    case 0x1003: /* Read Local Supported Features */
        data = features;
        size = sizeof(features);
        break;
    case 0x1005: /* Read Buffer Size */
        data = buffers;
        size = sizeof(buffers);
        break;
    case 0x1009: /* Read BD_ADDR */
        data = address;
        size = sizeof(address);
        break;
    default:
        return 0;
    }

done:
    if (n != expected || !valid) {
        ret[0] = STATUS_INVALID_PARAMETERS;
        return 1;
    }
    if (size) {
        memcpy(ret + 1, data, size);
    }
    return 1 + size;
}

size_t hci_command(const uint8_t *cmd, size_t length, uint8_t event[257])
{
    if (length < 3) {
        return 0;
    }
    if (!state.ready) {
        hci_reset();
    }

    uint16_t opcode = le16(cmd);
    size_t n = length == 3u + cmd[2] ? cmd[2] : 256;
    size_t size = execute(opcode, cmd + 3, n, event + 5);

    if (!size) {
        event[0] = 0x0f; /* Command Status */
        event[1] = 4;
        event[2] = STATUS_UNKNOWN_COMMAND;
        event[3] = 1;    /* command credits */
        event[4] = cmd[0];
        event[5] = cmd[1];
        return 6;
    }
    event[0] = 0x0e; /* Command Complete */
    event[1] = 3 + size;
    event[2] = 1;
    event[3] = cmd[0];
    event[4] = cmd[1];
    return 5 + size;
}

#ifdef HCI_SELFTEST
#include <assert.h>
#include <stdio.h>

static uint8_t event[257];

/* Sends a well-formed command and returns its status. */
static unsigned run(uint16_t opcode, const void *params, size_t n)
{
    uint8_t cmd[258] = { opcode & 0xff, opcode >> 8, n };

    if (n) {
        memcpy(cmd + 3, params, n);
    }
    size_t size = hci_command(cmd, 3 + n, event);
    assert(size >= 6 && size == 2u + event[1]);
    if (event[0] == 0x0f) {
        assert(event[4] == cmd[0] && event[5] == cmd[1]);
        return event[2];
    }
    assert(event[0] == 0x0e && event[3] == cmd[0] && event[4] == cmd[1]);
    return event[5];
}

int main(void)
{
    static const uint8_t zero[255];
    static const uint8_t address[] = HCI_BD_ADDR;

    /* Stock guest bootstrap, in the observed order. */
    static const struct {
        uint16_t opcode;
        uint8_t n;
        uint8_t p[8];
    } boot[] = {
        { 0x1003, 0, { 0 } }, { 0x0c33, 7, { 0 } }, { 0x1005, 0, { 0 } },
        { 0x1001, 0, { 0 } }, { 0x1003, 0, { 0 } },
        { 0x0c18, 2, { 0x00, 0x20 } }, { 0x0c1c, 4, { 0x00, 0x08, 0x12 } },
        { 0x0c43, 1, { 1 } }, { 0x0c1e, 4, { 0x00, 0x08, 0x12 } },
        { 0x0c26, 2, { 0x60 } }, { 0x0c45, 1, { 2 } }, { 0x0c01, 8, { 0xff } },
        { 0x080f, 2, { 0x0f } }, { 0x0c47, 1, { 1 } }, { 0x0c14, 0, { 0 } },
        { 0x0c24, 3, { 0x08, 0x04, 0x20 } }, { 0x1009, 0, { 0 } },
    };
    for (size_t i = 0; i < sizeof(boot) / sizeof(boot[0]); i++) {
        assert(run(boot[i].opcode, boot[i].p, boot[i].n) == 0);
    }
    assert(!memcmp(event + 6, address, sizeof(address)));
    assert(run(0x0c52, zero, 241) == 0);

    /* Every setting round-trips its own default. */
    for (size_t i = 0; i < SETTINGS; i++) {
        assert(run(settings[i].write, settings[i].initial, settings[i].size) == 0);
        assert(run(settings[i].read, NULL, 0) == 0);
        assert(event[1] == 4 + settings[i].size);
        assert(!memcmp(event + 6, settings[i].initial, settings[i].size));
        assert(run(settings[i].write, zero, settings[i].size + 1) == 0x12);
        assert(run(settings[i].read, zero, 1) == 0x12);
    }

    assert(run(0x1001, NULL, 0) == 0 && event[1] == 12 && event[10] == 10);
    assert(run(0x1002, NULL, 0) == 0 && event[1] == 68);
    assert(run(0x0c14, NULL, 0) == 0 && event[1] == 252 && event[6] == 'M');
    uint8_t name[248] = "test";
    assert(run(0x0c13, name, sizeof(name)) == 0);
    assert(run(0x0c14, NULL, 0) == 0 && !memcmp(event + 6, name, sizeof(name)));
    assert(run(0x0c03, NULL, 0) == 0);
    assert(run(0x0c14, NULL, 0) == 0 && event[6] == 'M');

    assert(run(0x0c0d, zero, 7) == 0 && event[1] == 8);
    assert(run(0x0c12, zero, 7) == 0 && event[1] == 6);
    assert(run(0x0c05, zero, 1) == 0);
    assert(run(0x0c05, (const uint8_t[]){ 2, 0, 1 }, 3) == 0);
    assert(run(0x0c05, (const uint8_t[]){ 2, 0 }, 2) == 0x12);
    assert(run(0x0c1a, (const uint8_t[]){ 4 }, 1) == 0x12);
    assert(run(0x0c1c, zero, 4) == 0x12);

    /* Radio, pairing and unknown commands are refused. */
    static const uint16_t refused[] = { 0x0401, 0x0405, 0x040b, 0x040d, 0x0419, 0x2003, 0xfc00 };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        assert(run(refused[i], zero, 6) == 0x01 && event[0] == 0x0f);
    }

    /* Truncated and oversized packets. */
    assert(hci_command(zero, 0, event) == 0);
    assert(hci_command(zero, 2, event) == 0);
    static const uint8_t truncated[] = { 0x05, 0x0c, 9, 2, 0 };
    assert(hci_command(truncated, sizeof(truncated), event) == 6 && event[5] == 0x12);
    static const uint8_t trailing[] = { 0x03, 0x0c, 0, 0 };
    assert(hci_command(trailing, sizeof(trailing), event) == 6 && event[5] == 0x12);

    puts("HCI self-test passed");
    return 0;
}
#endif
