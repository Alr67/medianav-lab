/* SPDX-License-Identifier: MIT */
#include "trace.h"
#include "hci.h"
#include "phone.h"
#include "sco.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum Framing { START, H4, SLIP, STOP };
static struct {
    enum Framing mode;
    unsigned header[4], used, left, packets, slip_used;
    uint8_t command[4095];
    unsigned crc, received_crc;
    bool started, escaped, h4_payload, bcsp;
} trace;

static const uint8_t sync_req[] = {0xda, 0xdc, 0xed, 0xed};
static const uint8_t sync_resp[] = {0xac, 0xaf, 0xef, 0xee};
static const uint8_t conf_req[] = {0xad, 0xef, 0xac, 0xed};
static const uint8_t conf_resp[] = {0xde, 0xad, 0xd0, 0xd0};
static uint8_t response[4096];
static bool sync_sent, conf_sent, online;
static unsigned tx, rx;
static size_t response_length;

static unsigned crc_update(unsigned crc, uint8_t byte)
{
    crc ^= byte;
    for (unsigned i = 0; i < 8; ++i)
        crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    return crc;
}

static unsigned reverse_bits(unsigned word)
{
    unsigned result = 0;
    for (unsigned i = 0; i < 16; ++i) {
        result = (result << 1) | (word & 1);
        word >>= 1;
    }
    return result;
}

static void append_byte(uint8_t byte)
{
    if (byte == 0xc0 || byte == 0xdb) {
        response[response_length++] = 0xdb;
        response[response_length++] = byte == 0xc0 ? 0xdc : 0xdd;
    } else {
        response[response_length++] = byte;
    }
}

static void frame(unsigned channel, const uint8_t *payload, size_t length, bool integrity)
{
    if (length > 4095 || sizeof(response) - response_length < 14 + 2 * length)
        return;
    uint8_t header[4] = {integrity ? 0x40 : 0, (length << 4) | channel, length >> 4};
    if (channel != 1) {
        header[0] |= rx << 3;
        if (channel && channel != 7) {
            header[0] |= 0x80 | tx;
            tx = (tx + 1) & 7;
        }
    }
    header[3] = ~(header[0] + header[1] + header[2]);
    unsigned crc = 0xffff;
    response[response_length++] = 0xc0;
    for (unsigned i = 0; i < sizeof(header); ++i) {
        append_byte(header[i]);
        crc = crc_update(crc, header[i]);
    }
    for (unsigned i = 0; i < length; ++i) {
        append_byte(payload[i]);
        crc = crc_update(crc, payload[i]);
    }
    if (integrity) {
        crc = reverse_bits(crc);
        append_byte(crc >> 8);
        append_byte(crc);
    }
    response[response_length++] = 0xc0;
}

void controller_send(unsigned channel, const uint8_t *p, size_t n)
{
    frame(channel, p, n, true);
}

size_t controller_reply(uint8_t *bytes, size_t count)
{
    size_t written = count < response_length ? count : response_length;
    memcpy(bytes, response, written);
    return written;
}

void controller_reply_delivered(size_t count)
{
    response_length -= count;
    memmove(response, response + count, response_length);
}

static const char *standard_query(unsigned opcode, unsigned length)
{
    switch (opcode) {
    case 0x0c01: return length == 8 ? "set_event_mask" : NULL;
    case 0x0c03: return length == 0 ? "reset" : NULL;
    case 0x1001: return length == 0 ? "read_local_version" : NULL;
    case 0x1002: return length == 0 ? "read_local_commands" : NULL;
    case 0x1003: return length == 0 ? "read_local_features" : NULL;
    case 0x1005: return length == 0 ? "read_buffer_size" : NULL;
    }
    return NULL;
}

static void command_packet(const char *transport, unsigned opcode, unsigned length)
{
    unsigned group = opcode >> 10;
    const char *name = standard_query(opcode, length);
    if (group == 0x3f) {
        fprintf(stderr, "CTLAB %s_vendor_command packets=%u\n", transport, trace.packets);
        trace.mode = STOP;
    } else if (name) {
        fprintf(stderr, "CTLAB %s_standard command=%s packets=%u\n", transport, name, trace.packets);
    } else {
        fprintf(stderr, "CTLAB %s_other_command packets=%u\n", transport, trace.packets);
        trace.mode = STOP;
    }
}

static void h4_packet(void)
{
    trace.packets++;
    command_packet("h4", trace.header[1] | trace.header[2] << 8, trace.header[3]);
    if (trace.packets == 16) trace.mode = STOP;
    trace.used = 0;
    trace.h4_payload = false;
}

static void make_reply(const uint8_t payload[4], bool integrity)
{
    frame(1, payload, 4, integrity);
}

static unsigned word(const uint8_t *data)
{
    return data[0] | data[1] << 8;
}

static void data_frame(unsigned type, const uint8_t *p, size_t n)
{
    uint8_t reply[512] = {0};
    if (type == 5 && n >= 3) {
        if (phone_command(p, n)) return;
        size_t size = hci_command(p, n, reply);
        if (size) {
            fprintf(stderr, "CTLAB hci opcode=%04x event=%02x status=%u\n",
                    word(p), reply[0], reply[0] == 14 ? reply[5] : reply[2]);
            frame(type, reply, size, true);
            if (word(p) == 0x0c03 && n == 3 && !reply[5])
                phone_reset();
            if (word(p) == 0x0c1a && n == 4 && !reply[5])
                phone_scan(p[3]);
            return;
        }
    }
    if (type == 6) {
        phone_acl(p, n);
        return;
    }
    if (type != 2 || n < 10 || n > sizeof(reply) || n != 2 * word(p + 2)) {
        fprintf(stderr, "CTLAB unsupported channel=%u length=%zu\n", type, n);
        frame(0, NULL, 0, true);
        return;
    }

    unsigned op = word(p), id = word(p + 6);
    fprintf(stderr, "CTLAB csr op=%u id=%04x\n", op, id);
    if (op == 2 && id == 0x4002) {
        /* Warm reset restarts BCSP and both sequence spaces. */
        frame(0, NULL, 0, true);
        hci_reset();
        phone_reset();
        tx = rx = 0;
        online = conf_sent = false;
        make_reply(sync_req, true);
        return;
    }
    memcpy(reply, p, n);
    reply[0] = 1; /* BCCMD GETRESP for both reads and writes. */
    reply[1] = reply[8] = reply[9] = 0;
    if (op == 0 && n >= 12 && (id == 0x2819 || id == 0x281a)) {
        reply[10] = HCI_CSR_BUILD & 255;
        reply[11] = HCI_CSR_BUILD >> 8;
    } else if (id == 0x304d && !op) {
        memset(reply + 10, 0, n - 10);
    } else if (id == 0x481c && op == 2) {
        /* Acknowledge the volatile voice configuration. */
    } else if (id == 0x7003 && n >= 16 && word(p + 12) <= (n - 16) / 2 &&
               (op == 2 || (op == 0 && word(p + 10) == 0x03cc))) {
        /* shortcut: boot settings are volatile, add storage if a written key is read back. */
        if (!op)
            memset(reply + 16, 0, n - 16);
    } else {
        reply[8] = 5;
        fprintf(stderr, "CTLAB unsupported csr\n");
    }
    frame(type, reply, n, true);
}

static void slip_byte(unsigned byte)
{
    if (byte == 0xc0) {
        if (trace.slip_used >= 4) {
            unsigned *h = trace.header;
            unsigned sum = (h[0] + h[1] + h[2] + h[3]) & 255;
            unsigned length = (h[1] >> 4) | h[2] << 4;
            unsigned expected = 4 + length + ((h[0] & 0x40) ? 2 : 0);
            unsigned type = h[1] & 15;
            unsigned integrity = !!(h[0] & 0x40);
            unsigned reliable = !!(h[0] & 0x80);
            bool crc_ok = !integrity || trace.received_crc == reverse_bits(trace.crc);
            trace.packets++;
            fprintf(stderr, "CTLAB slip_frame h5_header=%u h5_length=%u type=%u reliable=%u integrity=%u\n",
                    sum == 255, trace.slip_used == expected, type, reliable, integrity);
            if (sum != 255 || trace.slip_used != expected) {
                trace.mode = STOP;
            } else if (type == 1 && !reliable && length == 4) {
                const uint8_t *p = trace.command;
                if (crc_ok && !memcmp(p, sync_req, 4)) {
                    trace.bcsp = true;
                    fprintf(stderr, "CTLAB bcsp_sync integrity=%u\n", integrity);
                    if (online) {
                        phone_reset();
                        hci_reset();
                        tx = rx = 0;
                        online = sync_sent = conf_sent = false;
                        response_length = 0;
                    }
                    if (!sync_sent) {
                        make_reply(sync_req, integrity);
                        sync_sent = true;
                    }
                    make_reply(sync_resp, integrity);
                } else if (crc_ok && !memcmp(p, sync_resp, 4)) {
                    fprintf(stderr, "CTLAB bcsp_sync_resp integrity=%u\n", integrity);
                    if (!conf_sent) {
                        make_reply(conf_req, integrity);
                        conf_sent = true;
                    }
                } else if (crc_ok && !memcmp(p, conf_req, 4)) {
                    fprintf(stderr, "CTLAB bcsp_conf integrity=%u\n", integrity);
                    if (!conf_sent) {
                        make_reply(conf_req, integrity);
                        conf_sent = true;
                    }
                    make_reply(conf_resp, integrity);
                } else if (crc_ok && !memcmp(p, conf_resp, 4)) {
                    fprintf(stderr, "CTLAB bcsp_conf_resp integrity=%u\n", integrity);
                    if (!online) {
                        /* Command Complete for opcode 0 grants the first HCI credit. */
                        static const uint8_t nop[] = {14, 3, 1, 0, 0};
                        frame(5, nop, sizeof(nop), true);
                        online = true;
                    }
                } else {
                    fprintf(stderr, "CTLAB bcsp_link_unhandled crc_ok=%u\n", crc_ok);
                }
            } else if (trace.bcsp && type != 0) {
                if (online && !reliable && type == 7 && crc_ok) {
                    sco_receive(trace.command, length);
                } else if (online && reliable && crc_ok && (h[0] & 7) == rx) {
                    rx = (rx + 1) & 7;
                    data_frame(type, trace.command, length);
                } else {
                    fprintf(stderr, "CTLAB discarded type=%u seq=%u expected=%u\n", type, h[0] & 7, rx);
                    frame(0, NULL, 0, true);
                }
            } else if (type == 1 && reliable && length >= 3 && length == 3u + trace.command[2]) {
                command_packet("h5", trace.command[0] | trace.command[1] << 8, trace.command[2]);
            } else if (type == 0 && !reliable && !length) {
                fprintf(stderr, "CTLAB h5_ack_shape\n");
            } else if (type == 15 && !reliable && length >= 2) {
                fprintf(stderr, "CTLAB h5_link_control_shape\n");
            } else {
                fprintf(stderr, "CTLAB h5_unhandled_shape\n");
                trace.mode = STOP;
            }
            if (!trace.bcsp && trace.packets == 16) trace.mode = STOP;
        } else if (trace.slip_used || trace.escaped) {
            fprintf(stderr, "CTLAB slip_frame incomplete_header\n");
            trace.mode = STOP;
        }
        trace.slip_used = 0;
        trace.received_crc = 0;
        trace.escaped = false;
        return;
    }
    if (trace.escaped) {
        if (byte == 0xdc) byte = 0xc0;
        else if (byte == 0xdd) byte = 0xdb;
        else if (byte == 0xde) byte = 0x11;
        else if (byte == 0xdf) byte = 0x13;
        else {
            fprintf(stderr, "CTLAB slip_frame invalid_escape\n");
            trace.mode = STOP;
            return;
        }
        trace.escaped = false;
    } else if (byte == 0xdb) {
        trace.escaped = true;
        return;
    }
    if (!trace.slip_used) trace.crc = 0xffff;
    unsigned payload_end = 4 + (trace.header[1] >> 4) + (trace.header[2] << 4);
    if (trace.slip_used < 4 || trace.slip_used < payload_end)
        trace.crc = crc_update(trace.crc, byte);
    else if (trace.slip_used < payload_end + 2)
        trace.received_crc = (trace.received_crc << 8) | byte;
    if (trace.slip_used < 4) trace.header[trace.slip_used] = byte;
    else if (trace.slip_used < payload_end)
        trace.command[trace.slip_used - 4] = byte;
    if (++trace.slip_used > 4101) {
        fprintf(stderr, "CTLAB slip_frame oversized\n");
        trace.mode = STOP;
    }
}

void controller_tx(const uint8_t *bytes, size_t count)
{
    for (size_t i = 0; i < count && trace.mode != STOP; i++) {
        unsigned byte = bytes[i];
        if (!trace.started) {
            trace.started = true;
            fprintf(stderr, "CTLAB tx_observed\n");
        }
        if (trace.mode == START) {
            if (byte == 0x01) trace.mode = H4;
            else if (byte == 0xc0) trace.mode = SLIP;
            else {
                fprintf(stderr, "CTLAB framing_unrecognized\n");
                trace.mode = STOP;
            }
        }
        if (trace.mode == SLIP) slip_byte(byte);
        if (trace.mode != H4) continue;
        if (!trace.h4_payload) {
            if (trace.used == 0 && byte != 0x01) {
                fprintf(stderr, "CTLAB h4_boundary_lost\n");
                trace.mode = STOP;
                continue;
            }
            trace.header[trace.used++] = byte;
            if (trace.used != 4) continue;
            trace.left = trace.header[3];
            trace.h4_payload = true;
        } else {
            --trace.left;
        }
        if (!trace.left) h4_packet();
    }
}

#ifdef CONTROLLER_TRACE_SELFTEST
#include <assert.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "h4")) {
        const uint8_t packet[] = {1, 3, 12, 0, 1, 1, 12, 8, 0, 0, 0, 0, 0, 0, 0, 0};
        controller_tx(packet, 2);
        controller_tx(packet + 2, 6);
        controller_tx(packet + 8, sizeof(packet) - 8);
        assert(trace.packets == 2 && trace.mode == H4 && !trace.h4_payload);
    } else if (!strcmp(argv[1], "vendor")) {
        const uint8_t packet[] = {1, 1, 252, 1, 0, 1, 3, 12, 0};
        controller_tx(packet, sizeof(packet));
        assert(trace.packets == 1 && trace.mode == STOP);
    } else if (!strcmp(argv[1], "slip")) {
        const uint8_t packet[] = {0xc0, 0, 0x2f, 0, 0xd0, 1, 0x7e, 0xc0};
        controller_tx(packet, sizeof(packet));
        assert(trace.packets == 1 && trace.mode == SLIP);
    } else if (!strcmp(argv[1], "h5")) {
        const uint8_t packet[] = {0xc0, 0x80, 0x31, 0, 0x4e, 3, 12, 0, 0xc0};
        controller_tx(packet, sizeof(packet));
        assert(trace.packets == 1 && trace.mode == SLIP);
    } else if (!strcmp(argv[1], "h5vendor")) {
        const uint8_t packet[] = {0xc0, 0x80, 0x31, 0, 0x4e, 1, 252, 0, 0xc0};
        controller_tx(packet, sizeof(packet));
        assert(trace.packets == 1 && trace.mode == STOP);
    } else if (!strcmp(argv[1], "bcsp")) {
        const uint8_t sync[] = {0xc0, 0x40, 0x41, 0, 0x7e, 0xda, 0xdc, 0xed, 0xed, 0xa9, 0x7a, 0xc0};
        const uint8_t sync_answer[] = {0xc0, 0x40, 0x41, 0, 0x7e, 0xac, 0xaf, 0xef, 0xee, 0xbb, 0x84, 0xc0};
        const uint8_t conf[] = {0xc0, 0x40, 0x41, 0, 0x7e, 0xad, 0xef, 0xac, 0xed, 0xa1, 0xa6, 0xc0};
        const uint8_t conf_answer[] = {0xc0, 0x40, 0x41, 0, 0x7e, 0xde, 0xad, 0xd0, 0xd0, 0x83, 0x58, 0xc0};
        uint8_t bytes[24];
        controller_tx(sync, 5);
        assert(controller_reply(bytes, sizeof(bytes)) == 0);
        controller_tx(sync + 5, sizeof(sync) - 5);
        assert(controller_reply(bytes, 12) == sizeof(sync) && !memcmp(bytes, sync, 12));
        controller_reply_delivered(12);
        assert(controller_reply(bytes, 12) == sizeof(sync_answer) && !memcmp(bytes, sync_answer, 12));
        controller_reply_delivered(12);
        controller_tx(sync_answer, sizeof(sync_answer));
        assert(controller_reply(bytes, 12) == sizeof(conf) && !memcmp(bytes, conf, 12));
        controller_reply_delivered(12);
        controller_tx(conf, sizeof(conf));
        assert(controller_reply(bytes, 12) == sizeof(conf_answer) && !memcmp(bytes, conf_answer, 12));
        controller_reply_delivered(12);
        controller_tx(conf_answer, sizeof(conf_answer));
        assert(controller_reply(bytes, sizeof(bytes)) >= 13);
    } else if (!strcmp(argv[1], "bcsp-bad-crc")) {
        const uint8_t packet[] = {0xc0, 0x40, 0x41, 0, 0x7e, 0xda, 0xdc, 0xed, 0xed, 0xa9, 0x7b, 0xc0};
        uint8_t bytes[24];
        controller_tx(packet, sizeof(packet));
        assert(trace.packets == 1 && controller_reply(bytes, sizeof(bytes)) == 0);
    } else if (!strcmp(argv[1], "unknown")) {
        const uint8_t packet[] = {0xff, 1, 3, 12, 0};
        controller_tx(packet, sizeof(packet));
        assert(trace.packets == 0 && trace.mode == STOP);
    } else {
        assert(false);
    }
}
#endif
