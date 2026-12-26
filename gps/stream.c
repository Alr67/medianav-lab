/* SPDX-License-Identifier: MIT */
#include "stream.h"

/* The lab source uses four decimal places in the minutes field. */
static bool coordinate(struct minmea_float a, struct minmea_float b, int limit, int *out)
{
    if (a.scale != 10000 || b.scale != a.scale || a.value != b.value)
        return false;
    int degrees = a.value / 1000000, minutes = a.value % 1000000;
    if (minutes <= -600000 || minutes >= 600000 || degrees < -limit || degrees > limit ||
        ((degrees == limit || degrees == -limit) && minutes))
        return false;
    *out = degrees * 10000 + (minutes + (minutes < 0 ? -30 : 30)) / 60;
    return true;
}

/* minmea multiplies by zero for an empty direction and accepts either axis. */
static bool hemispheres(const char *line, unsigned latitude)
{
    unsigned field = 0;
    for (const char *p = line; *p; ++p) {
        if (*p != ',')
            continue;
        if (++field == latitude && ((p[1] != 'N' && p[1] != 'S') || p[2] != ','))
            return false;
        if (field == latitude + 2)
            return (p[1] == 'E' || p[1] == 'W') && p[2] == ',';
    }
    return false;
}

static bool sentence(GpsStream *s, LabPosition *out)
{
    struct minmea_sentence_rmc *r = &s->rmc;
    struct minmea_sentence_gga g;
    bool paired = s->pending;
    s->pending = false;
    /* minmea uses a signed 32-bit decimal scale. Bound it before parsing. */
    unsigned digits = 0;
    for (const char *p = s->line; *p; ++p) {
        digits = *p >= '0' && *p <= '9' ? digits + 1 : 0;
        if (digits > 9)
            return false;
    }
    enum minmea_sentence_id id = minmea_sentence_id(s->line, true);
    if (id == MINMEA_SENTENCE_RMC) {
        s->pending = hemispheres(s->line, 4) && minmea_parse_rmc(r, s->line) && r->valid;
        return false;
    }
    if (!paired || id != MINMEA_SENTENCE_GGA || !hemispheres(s->line, 3) ||
        !minmea_parse_gga(&g, s->line))
        return false;

    LabPosition fix;
    if (g.fix_quality != 8 || g.satellites_tracked < 0 || g.satellites_tracked > 99 ||
        g.altitude.scale <= 0 || g.altitude_units != 'M' ||
        (unsigned)g.time.hours >= 24 || (unsigned)g.time.minutes >= 60 ||
        (unsigned)g.time.seconds >= 60 || g.time.hours != r->time.hours ||
        g.time.minutes != r->time.minutes || g.time.seconds != r->time.seconds ||
        g.time.microseconds != r->time.microseconds ||
        !coordinate(g.latitude, r->latitude, 90, &fix.latitude) ||
        !coordinate(g.longitude, r->longitude, 180, &fix.longitude))
        return false;
    fix.utc = g.time.hours * 3600 + g.time.minutes * 60 + g.time.seconds;
    fix.satellites = g.satellites_tracked;
    fix.altitude = g.altitude.value / g.altitude.scale;
    *out = fix;
    return true;
}

bool gps_byte(GpsStream *s, char byte, LabPosition *out)
{
    if (byte == '$') {
        if (s->length)
            s->pending = false;
        s->length = 0;
    } else if (!s->length) {
        return false;
    }
    if (s->length == sizeof s->line - 1 || (byte != '\r' && byte != '\n' &&
                                           (byte < ' ' || byte > '~'))) {
        s->length = 0;
        s->pending = false;
        return false;
    }
    s->line[s->length++] = byte;
    if (byte != '\n')
        return false;
    s->line[s->length] = 0;
    s->length = 0;
    return sentence(s, out);
}
