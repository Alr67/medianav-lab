/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>

#include "stream.h"

static const char rmc[] = "$GPRMC,120002.00,A,4851.5040,N,00217.6700,E,0.0,0.0,010126,,,S";
static const char gga[] = "$GPGGA,120002.00,4851.5040,N,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,";
static GpsStream stream;
static LabPosition fix;

static int feed(const char *text)
{
    int updates = 0;
    while (*text)
        updates += gps_byte(&stream, *text++, &fix);
    return updates;
}

static int line(const char *body)
{
    char ending[6];
    snprintf(ending, sizeof ending, "*%02X\r\n", minmea_checksum(body));
    assert(!feed(body));
    return feed(ending);
}

int main(void)
{
    assert(!feed("noise\r\n$GPRMC,1200"));
    assert(!line(rmc));
    assert(line(gga) == 1);
    assert(fix.latitude == 488584 && fix.longitude == 22945);
    assert(fix.utc == 43202 && fix.satellites == 8 && fix.altitude == 35);
    assert(!line(gga)); /* RMC cannot be reused. */
    assert(!feed(rmc) && !feed("\r\n") && !line(gga));
    assert(!feed(rmc) && !feed("*00\r\n") && !line(gga));
    assert(!line(rmc) && !feed(gga) && !feed("*AB\r\n"));
    assert(!line("$GPRMC,120002.00,V,4851.5040,N,00217.6700,E,0.0,0.0,010126,,,S") && !line(gga));
    assert(!line(rmc) && !line("$GPGGA,120003.00,4851.5040,N,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line(rmc) && !line("$GPGGA,120002.00,4851.5041,N,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line(rmc) && !line("$GPGGA,120002.00,4851.5040,N,00217.6700,E,0,00,0.9,35.0,M,47.0,M,,"));
    assert(!line(rmc) && !line("$GPGGA,120002.00,4851.5040,N,00217.6700,E,8,08,0.9,0.0000000000,M,47.0,M,,"));
    assert(!line("$GPRMC,120002.00,A,4860.0000,N,00217.6700,E,0.0,0.0,010126,,,S"));
    assert(!line("$GPGGA,120002.00,4860.0000,N,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line("$GPRMC,120002.00,A,4851.5040,,00217.6700,E,0.0,0.0,010126,,,S"));
    assert(!line("$GPGGA,120002.00,4851.5040,,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line("$GPRMC,120002.00,A,4851.5040,N,00217.6700,,0.0,0.0,010126,,,S"));
    assert(!line("$GPGGA,120002.00,4851.5040,N,00217.6700,,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line("$GPRMC,120002.00,A,4851.5040,E,00217.6700,E,0.0,0.0,010126,,,S") && !line(gga));
    assert(!line(rmc) && !line("$GPGGA,120002.00,4851.5040,N,00217.6700,N,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line(rmc) && !line("$GPGGA,120002.00,4851.5040,NS,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,"));
    assert(!line(rmc) && !feed("$GPGGA,\x01") && !line(gga));
    assert(!line(rmc) && !feed("$"));
    for (int i = 0; i < 500; ++i)
        assert(!gps_byte(&stream, 'a', &fix));
    assert(!line(gga));
    assert(fix.utc == 43202 && fix.latitude == 488584 && fix.longitude == 22945);
    assert(!line("$GPRMC,000001.00,A,0030.0000,S,00130.0000,W,0.0,0.0,010126,,,S"));
    assert(line("$GPGGA,000001.00,0030.0000,S,00130.0000,W,8,09,0.9,-1.0,M,47.0,M,,") == 1);
    assert(fix.utc == 1 && fix.latitude == -5000 && fix.longitude == -15000);
    assert(fix.satellites == 9 && fix.altitude == -1);
    puts("PASS: paired GPS sentences, checksums, bounds, rejection and resynchronization");
}
