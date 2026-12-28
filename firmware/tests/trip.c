/* SPDX-License-Identifier: MIT */
/* Little-endian host only. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "vehicle.h"

static unsigned char map[MICOM_SIZE];

static void u32(unsigned offset, unsigned value) { memcpy(map + offset, &value, 4); }
static void f64(unsigned offset, double value) { memcpy(map + offset, &value, 8); }

static void sample(void)
{
    memset(map, 0, sizeof map);
    u32(0xb20, 3661), u32(0xb24, 1);
    f64(0xb30, 63 * 0.1), f64(0xb38, 12345 * 0.1), f64(0xb40, 77.7), f64(0xb48, 48.2);
    u32(0xb50, 80), u32(0xb54, 70), u32(0xb58, 100), u32(0xb5c, 83);
    f64(0xb60, 3.4);
}

static int all_missing(const Trip *t)
{
    const Trip none = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    return !memcmp(t, &none, sizeof none);
}

static Trip read_as(int available)
{
    Vehicle v;
    assert(vehicle_read(&v, map, sizeof map) == MICOM_OK);
    assert(all_missing(&v.trip) == !available);
    return v.trip;
}

int main(void)
{
    Trip t;
    Vehicle v;
    sample();
    assert(vehicle_read(&v, map, sizeof map - 1) == MICOM_UNAVAILABLE && all_missing(&v.trip));
    assert(vehicle_read(&v, map, sizeof map + 1) == MICOM_UNAVAILABLE && all_missing(&v.trip));
    assert(vehicle_outside(0x1a201) == TEMP_UNKNOWN && vehicle_outside(0x1a202) == TEMP_UNKNOWN);
    assert(vehicle_outside((unsigned)-5 << 8 | 1) == -5);
    assert(vehicle_outside(215 << 8 | 1) == TEMP_UNKNOWN && vehicle_outside(215 << 8 | 2) == 215);

    t = read_as(1);
    assert(t.distance_unit == 0 && t.consumption_unit == 0);
    assert(t.distance_tenths == 12345 && t.total_tenths == 777);
    assert(t.consumption_tenths == 63 && t.speed_tenths == 482);
    assert(t.duration_s == 90061 && t.free_distance_tenths == 34);
    assert(t.score_acceleration == 80 && t.score_gear == 70);
    assert(t.score_anticipation == 100 && t.score_overall == 83);

    memset(map, 0, sizeof map); /* Never written. */
    t = read_as(0);
    assert(all_missing(&t));

    sample(); /* Trip reset. */
    f64(0xb30, 102.2), f64(0xb38, 0), f64(0xb40, 0), f64(0xb48, 409.4), f64(0xb60, 0);
    u32(0xb20, 0), u32(0xb24, 0);
    u32(0xb50, 100), u32(0xb54, 100), u32(0xb58, 100), u32(0xb5c, 101);
    t = read_as(0);
    assert(all_missing(&t));

    sample(); /* Unavailable and lost-frame averages with a live distance. */
    f64(0xb30, 102.3), f64(0xb48, 409.5);
    t = read_as(1);
    assert(t.consumption_tenths == -1 && t.speed_tenths == -1 && t.distance_tenths == 12345);
    f64(0xb30, 102.1), f64(0xb48, 409.3);
    t = read_as(1);
    assert(t.consumption_tenths == 1021 && t.speed_tenths == 4093);

    /* Lost trip frame: nothing from it survives, the rest does. */
    for (int bad = 0; bad < 2; bad++) {
        sample();
        u32(bad ? 0xb28 : 0xb2c, bad ? 7 : 3);
        t = read_as(1);
        assert(t.distance_unit == -1 && t.consumption_unit == -1 && t.distance_tenths == -1);
        assert(t.total_tenths == -1 && t.consumption_tenths == -1 && t.speed_tenths == -1);
        assert(t.free_distance_tenths == -1 && t.duration_s == 90061 && t.score_overall == 83);
    }

    const double bad[] = {NAN, -NAN, INFINITY, -INFINITY, -1.0, -0.0, 0.04, 1e300, 4e-320, 65536.0};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        sample();
        f64(0xb30, bad[i]), f64(0xb40, bad[i]), f64(0xb48, bad[i]), f64(0xb60, bad[i]);
        t = read_as(1);
        assert(t.consumption_tenths == -1 && t.total_tenths == -1);
        assert(t.speed_tenths == -1 && t.free_distance_tenths == -1);
        f64(0xb38, bad[i]);
        t = read_as(1);
        assert(t.distance_tenths == -1 && t.distance_unit == -1);
    }

    sample(); /* Rounding and range edges. */
    f64(0xb38, 13107.1), f64(0xb40, 3276.7), f64(0xb60, 0.05);
    t = read_as(1);
    assert(t.distance_tenths == 131071 && t.total_tenths == 32767 && t.free_distance_tenths == 1);
    f64(0xb38, 13107.2);
    assert(read_as(1).distance_tenths == -1);
    sample();
    f64(0xb40, 3277);
    assert(read_as(1).total_tenths == -1);
    u32(0xb28, 4); /* Electric units count whole kWh. */
    assert(read_as(1).total_tenths == 32770);
    sample();
    f64(0xb60, 1234.6); /* More than the trip distance. */
    assert(read_as(1).free_distance_tenths == -1);

    sample();
    u32(0xb20, 86400);
    assert(read_as(1).duration_s == -1);
    sample();
    u32(0xb24, 0xffffffff);
    assert(read_as(1).duration_s == -1);
    for (unsigned offset = 0xb50; offset <= 0xb5c; offset += 4) {
        sample();
        u32(offset, 101);
        t = read_as(1);
        assert(t.score_acceleration == -1 && t.score_gear == -1);
        assert(t.score_anticipation == -1 && t.score_overall == -1);
    }

    assert(vehicle_read(&v, NULL, sizeof map) == MICOM_UNAVAILABLE && v.flags < 0);
    assert(all_missing(&v.trip) && v.front < 0 && v.rear < 0 && v.tilt[0] == TILT_UNKNOWN);
    sample();
    map[0xb00] = MICOM_LIGHTS | MICOM_IGNITION;
    f64(0xb10, 52.3);
    u32(0xb68, 61);
    map[0xb6c] = 2;
    map[0xb70] = 30;
    map[0xb71] = 90;
    map[0xb73] = 1;
    assert(vehicle_read(&v, map, sizeof map) == MICOM_OK && v.flags == 6);
    assert(v.speed_tenths == 523 && v.trip.speed_tenths == 482);
    assert(v.tilt[0] == -30 && v.tilt[1] == 30 && v.front == 0 && v.rear == 1);
    assert(v.start_minutes == 61 && v.start_program == 2);
    f64(0xb10, 0);
    u32(0xb68, 2047);
    map[0xb70] = 127;
    map[0xb71] = 29;
    map[0xb72] = 255;
    assert(vehicle_read(&v, map, sizeof map) == MICOM_OK && v.speed_tenths < 0);
    assert(v.tilt[0] == TILT_UNKNOWN && v.tilt[1] == TILT_UNKNOWN && v.front < 0);
    assert(v.start_minutes < 0 && v.start_program < 0);
    puts("vehicle and trip: ok");
    return 0;
}
