/* SPDX-License-Identifier: MIT
 * Optional fixed-position GPS source. No host location or clock input.
 */
#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "uart.h"

#define BAUD 9600

struct MediaNavGps {
    MediaNavUart *uart;
    QEMUTimer *timer;
    char *sentences;
    unsigned index;
};

static int64_t next_second(int64_t now)
{
    return (now / NANOSECONDS_PER_SECOND + 1) * NANOSECONDS_PER_SECOND;
}

static char *fix(int64_t second)
{
    /* 2026-01-01 12:00 UTC plus virtual time. Both sentences flag simulation. */
    g_autoptr(GDateTime) time = g_date_time_new_from_unix_utc(1767268800 + second);
    char *lines = g_date_time_format(time,
        "$GPRMC,%H%M%S.00,A,4851.5040,N,00217.6700,E,0.0,0.0,%d%m%y,,,S*00\r\n"
        "$GPGGA,%H%M%S.00,4851.5040,N,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,*00\r\n");
    static const char hex[] = "0123456789ABCDEF";
    uint8_t sum = 0;
    for (char *p = lines; *p; ++p) {
        if (*p == '$') {
            sum = 0;
        } else if (*p == '*') {
            p[1] = hex[sum >> 4];
            p[2] = hex[sum & 15];
        } else {
            sum ^= *p;
        }
    }
    return lines;
}

static void transmit(void *opaque)
{
    MediaNavGps *g = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t next = now + DIV_ROUND_UP(10LL * NANOSECONDS_PER_SECOND, BAUD);

    if (!g->sentences) {
        g->sentences = fix(now / NANOSECONDS_PER_SECOND);
        g->index = 0;
    }
    medianav_uart_receive(g->uart, BAUD, g->sentences[g->index++]);
    if (!g->sentences[g->index]) {
        g_clear_pointer(&g->sentences, g_free);
        next = next_second(next);
    }
    timer_mod_ns(g->timer, next);
}

MediaNavGps *medianav_gps_init(MediaNavUart *uart)
{
    MediaNavGps *g = g_new0(MediaNavGps, 1);
    g->uart = uart;
    g->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, transmit, g);
    return g;
}

void medianav_gps_enable(MediaNavGps *g, bool enabled)
{
    if (enabled) {
        timer_mod_ns(g->timer, next_second(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)));
    } else {
        timer_del(g->timer);
        g_clear_pointer(&g->sentences, g_free);
    }
}
