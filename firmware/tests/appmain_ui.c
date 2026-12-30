/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <limits.h>
#include <string.h>

#include "view.h"
#include "audio.h"
#include "mix.h"
#include "preferences.h"

static unsigned short pixels[LAB_WIDTH * LAB_HEIGHT], before[LAB_WIDTH * LAB_HEIGHT];

static const char *label(int index)
{
    LabControl control;
    return lab_control(index, &control) ? control.label : "";
}

static void snapshot(void)
{
    lab_draw(before);
}

static int changed(void)
{
    lab_draw(pixels);
    return memcmp(pixels, before, sizeof pixels) != 0;
}

static void event(unsigned code, unsigned value)
{
    snapshot();
    lab_micom_event(code, value);
    assert(changed());
}

static void tap(int x, int y, enum LabAction kind, int value)
{
    lab_press(x, y);
    LabRequest r = lab_release(x, y);
    if (r.kind != kind || r.value != value)
        fprintf(stderr, "Page %d tap at (%d,%d) got %d,%d expected %d,%d\n", ui.page, x, y, r.kind, r.value, kind, value);
    assert(r.kind == kind && r.value == value);
}

static void check_controls(void)
{
    LabControl control, other;
    int count = 0;
    while (lab_control(count, &control)) {
        LabRect a = control.bounds;
        assert(count < 24 && control.label && control.label[0]);
        assert(a.x >= 0 && a.y >= 0 && a.x + a.width <= LAB_WIDTH && a.y + a.height <= LAB_HEIGHT);
        assert(a.width >= 44 && a.height >= 44);
        for (int i = 0; i < count; ++i) {
            assert(lab_control(i, &other));
            LabRect b = other.bounds;
            assert(a.x + a.width <= b.x || b.x + b.width <= a.x ||
                   a.y + a.height <= b.y || b.y + b.height <= a.y);
        }
        ++count;
    }
    assert(!lab_control(INT_MIN, &control) && !lab_control(INT_MAX, &control));
    lab_draw(pixels);
}

static void check_gestures(void)
{
    lab_reset();
    lab_show_radio();
    MicomAudio a = {.source = 0, .volume = 16, .station.khz = 94700, .listed = -1};
    lab_set_audio(&a, 1, 0);
    snapshot();

    /* Hold, leave, re-enter. A new press is required after leaving the target. */
    assert(lab_press(704, 333) && changed());
    assert(lab_move(575, 333) && !changed());
    assert(!lab_move(704, 333) && !lab_release(704, 333).kind);
    assert(lab_press(704, 333) && !lab_release(575, 333).kind);
    assert(lab_press(704, 333) && !lab_move(709, 334));
    lab_set_clock(14, 30);
    assert(lab_release(709, 334).kind == LAB_VOLUME);
    assert(!lab_release(709, 334).kind);

    assert(lab_press(704, 333));
    a.volume = 31;
    lab_set_audio(&a, 1, 0);
    assert(!lab_release(704, 333).kind && !lab_press(704, 333));
    assert(lab_press(575, 333));
    lab_micom_event(0x70, 0);
    lab_micom_event(0x71, 0);
    assert(!lab_release(575, 333).kind);
    assert(lab_press(700, 45));
    lab_set_banner(1);
    lab_set_banner(0);
    assert(!lab_release(700, 45).kind && !lab_standby());

    /* A tuner scan can repopulate the same slot while the finger is down. */
    strcpy(a.name[RADIO_PRESETS], "RIVAGE");
    lab_set_audio(&a, 1, 0);
    tap(704, 114, LAB_NONE, 0);
    assert(ui.page == STATIONS && lab_press(120, 183));
    strcpy(a.name[RADIO_PRESETS], "AURORE");
    lab_set_audio(&a, 1, 0);
    assert(!lab_release(120, 183).kind && ui.page == STATIONS);
    tap(120, 183, LAB_RECALL, RADIO_PRESETS);

    Bluetooth b = {.status = BLUE_READY, .call = BLUE_RINGING};
    lab_set_bluetooth(&b);
    assert(lab_press(216, 300));
    b.call = BLUE_IDLE;
    lab_set_bluetooth(&b);
    b.call = BLUE_RINGING;
    lab_set_bluetooth(&b);
    assert(!lab_release(216, 300).kind);
    tap(216, 300, LAB_BLUE_COMMAND, BLUE_ANSWER);
}

static void check_return_routes(void)
{
    lab_reset();
    for (int settings = 0; settings < 2; ++settings) {
        if (settings) {
            tap(680, 424, LAB_NONE, 0);
            tap(304, 309, LAB_NONE, 0);
        } else
            tap(400, 352, LAB_NONE, 0);
        assert(ui.page == (settings ? TRIP : VEHICLE));
        tap(552, 114, LAB_NONE, 0);
        assert(ui.page == ECO);
        Bluetooth bt = {.status = BLUE_READY, .call = BLUE_RINGING};
        lab_set_bluetooth(&bt);
        assert(ui.page == CALL);
        bt.call = BLUE_IDLE;
        lab_set_bluetooth(&bt);
        assert(ui.page == ECO);
        lab_set_banner(1);
        tap(94, 114, LAB_NONE, 0);
        assert(ui.page == (settings ? SETTINGS : HOME));
        lab_set_banner(0);
    }
    tap(686, 309, LAB_NONE, 0);
    tap(466, 114, LAB_NONE, 0);
    assert(ui.page == BLUETOOTH);
    tap(94, 114, LAB_NONE, 0);
    assert(ui.page == SYSTEM);
    tap(94, 114, LAB_NONE, 0);
    assert(ui.page == SETTINGS);
    tap(495, 309, LAB_NONE, 0);
    assert(ui.page == BLUETOOTH);
    tap(94, 114, LAB_NONE, 0);
    assert(ui.page == SETTINGS);
}

static void check_home(void)
{
    lab_reset();
    for (int status = LAB_NO_PHONE; status <= LAB_PHONE_ERROR; ++status) {
        int live = status == LAB_PHONE_READY || status == LAB_PHONE_RETRY;
        int ended = status == LAB_PHONE_ENDED || status == LAB_PHONE_INTERRUPTED;
        enum LabAction expected = live ? LAB_RESUME_PHONE : ended ? LAB_RELAUNCH_PHONE : LAB_NONE;
        lab_set_phone(status, 15, LAB_PLAYING);
        check_controls();
        assert(!strcmp(label(4), "Veille"));
        assert(!strcmp(label(expected ? 6 : 5), "Radio FM"));
        if (expected)
            assert(!strcmp(label(7), "Android Auto"));
        assert(!strcmp(label(expected ? 8 : 6), "Véhicule"));
        tap(536, 46, expected, 0);
        tap(592, 204, expected, 0);
        tap(702, 199, expected, 0);
        tap(588, 307, expected, 0);
        assert(lab_volume() == 6);
        tap(714, 46, LAB_NONE, 0);
        assert(lab_standby());
        check_controls();
        tap(140, 180, LAB_NONE, 0);
        assert(!lab_standby() && ui.page == HOME);
    }
    tap(140, 180, LAB_NONE, 0);
    assert(ui.page == RADIO);
    lab_micom_event(0x70, 0);
    assert(lab_standby() && !*label(0));
    tap(140, 180, LAB_NONE, 0);
    assert(lab_standby() && lab_key(7, 0).kind == LAB_NONE);
    lab_micom_event(0x71, 0);
    assert(!lab_standby());
}

static void check_radio(void)
{
    lab_reset();
    MicomAudio a = {.source = 0, .volume = 10, .station = {94700, "TEST", "Texte RDS"},
                    .listed = -1, .preset = -1};
    lab_show_radio();
    lab_set_audio(&a, 0, 0);
    tap(294, 117, LAB_NONE, 0);
    tap(92, 337, LAB_NONE, 0);
    tap(704, 337, LAB_NONE, 0);
    assert(lab_set_audio(&a, 1, 0) && !lab_set_audio(&a, 1, 0));
    check_controls();
    snapshot();
    tap(74, 117, LAB_NONE, 0);
    tap(184, 117, LAB_SOURCE, SRC_AM);
    tap(294, 117, LAB_SOURCE, SRC_AUX);
    tap(404, 117, LAB_SOURCE, SRC_USB);
    tap(92, 337, LAB_STEP, -1);
    tap(431, 337, LAB_STEP, 1);
    tap(200, 337, LAB_SEEK, -1);
    tap(320, 337, LAB_SEEK, 1);
    tap(585, 337, LAB_VOLUME, -1);
    tap(704, 337, LAB_VOLUME, 1);
    tap(690, 226, LAB_SILENCE, 10);
    assert(!changed() && lab_volume() == 6);
    assert(lab_set_audio(&a, 1, 1) && changed());
    tap(184, 117, LAB_NONE, 0);
    tap(92, 337, LAB_NONE, 0);
    tap(704, 337, LAB_NONE, 0);
    snapshot();
    assert(lab_set_audio(&a, 1, -1) && changed());
    tap(431, 337, LAB_STEP, 1);
    a.volume = 0;
    lab_set_audio(&a, 1, 0);
    tap(690, 226, LAB_RESTORE, 10);
    tap(585, 337, LAB_NONE, 0);
    a.volume = 31;
    lab_set_audio(&a, 1, 0);
    tap(704, 337, LAB_NONE, 0);
    for (int i = 1; i < 10; ++i) {
        a.source = i;
        lab_set_audio(&a, 1, 0);
        tap(92, 337, LAB_NONE, 0);
        tap(62, 424, LAB_NONE, 0);
        tap(140, 180, LAB_SOURCE, SRC_FM);
        tap(306, 424, LAB_SOURCE, SRC_FM);
    }
    a.source = 0;
    a.band = 1;
    a.station.khz = 900;
    lab_set_audio(&a, 1, 0);
    tap(306, 424, LAB_SOURCE, SRC_FM);
    a.band = 0;
    a.station.khz = 87600;
    strcpy(a.name[2], "RIVAGE");
    strcpy(a.name[47], "AURORE");
    lab_set_audio(&a, 1, 0);
    assert(lab_key(6, 0).kind == LAB_SEEK && lab_key(7, 0).value == -1);
    assert(lab_key(3, 0).kind == LAB_SOURCE && lab_key(3, 0).value == SRC_AM);
    tap(540, 112, LAB_NONE, 0);
    assert(ui.page == PRESETS);
    check_controls();
    tap(80, 175, LAB_NONE, 0);
    tap(650, 114, LAB_NONE, 0);
    assert(ui.saving);
    tap(650, 340, LAB_STORE, 11);
    assert(!ui.saving && lab_key(6, 0).value == 2);
    tap(480, 175, LAB_RECALL, 2);
    assert(ui.page == RADIO);
    assert(lab_key(5, 0).kind == LAB_NONE && ui.page == STATIONS);
    check_controls();
    tap(552, 112, LAB_SCAN, 0);
    a.scanning = 1;
    lab_set_audio(&a, 1, 0);
    tap(552, 112, LAB_STOP_SCAN, 0);
    a.scanning = 0;
    lab_set_audio(&a, 1, 0);
    for (int i = 0; i < 4; ++i)
        tap(752, 110, LAB_NONE, 0);
    assert(ui.scroll == 3);
    tap(620, 340, LAB_RECALL, 47);
    assert(ui.page == RADIO);
}

static void check_media(void)
{
    lab_reset();
    tap(483, 424, LAB_NONE, 0);
    for (unsigned mask = 0; mask < 32; ++mask) {
        lab_set_phone(LAB_PHONE_READY, mask, LAB_PLAYING);
        check_controls();
        tap(92, 313, mask & 1 ? LAB_PREVIOUS : LAB_NONE, 0);
        tap(231, 313, mask & 2 ? LAB_PLAY_PAUSE : LAB_NONE, 0);
        tap(410, 313, mask & 4 ? LAB_NEXT : LAB_NONE, 0);
        tap(400, 114, mask & 8 ? LAB_NAVIGATION : LAB_NONE, 0);
        assert(lab_key(6, 0).kind == (mask & 4 ? LAB_NEXT : LAB_NONE));
        for (int projected = 0; projected <= 1; ++projected) {
            assert(lab_key(10, projected).kind == (mask & 16 ? LAB_VOICE : LAB_NONE));
            assert(lab_key(11, projected).kind == (mask & 16 ? LAB_VOICE : LAB_NONE));
            assert(!lab_key(10, projected).value && lab_key(11, projected).value == !!(mask & 16));
        }
    }
    ui.info.call = 4;
    assert(lab_key(10, 1).kind == LAB_NONE);
    ui.info.call = 0;
    ui.bluetooth.call = BLUE_TALKING;
    assert(lab_key(11, 0).kind == LAB_NONE);
    ui.bluetooth.call = BLUE_IDLE;
    lab_micom_event(0x70, 0);
    assert(lab_key(10, 1).kind == LAB_NONE);
    lab_micom_event(0x71, 0);
    tap(686, 218, LAB_NONE, 0);
    assert(lab_volume() == 0);
    tap(686, 218, LAB_NONE, 0);
    assert(lab_volume() == 6);
    tap(584, 333, LAB_NONE, 0);
    assert(lab_volume() == 5);
    assert(lab_key(7, 1).kind == LAB_PREVIOUS);
    assert(lab_key(3, 1).kind == LAB_NONE);
    MicomAudio radio = {.source = 0};
    lab_set_audio(&radio, 1, 0);
    assert(lab_key(6, 1).kind == LAB_NEXT);
    lab_set_phone(LAB_PHONE_READY, 15, LAB_PAUSED);
    assert(lab_key(6, 1).kind == LAB_SEEK && lab_key(7, 1).value == -1);
    assert(lab_key(7, 0).kind == LAB_PREVIOUS);
    lab_set_phone(LAB_PHONE_READY, 15, LAB_UNREPORTED);
    assert(lab_key(7, 1).kind == LAB_SEEK);
    lab_set_phone(LAB_PHONE_UNPLUGGED, 0, LAB_UNREPORTED);
    lab_set_player(LAB_USB_READY);
    check_controls();
    tap(60, 300, LAB_NONE, 0);
    lab_set_phone(LAB_PHONE_STORAGE, 0, LAB_UNREPORTED);
    tap(706, 114, LAB_NONE, 0);
    assert(ui.page == VIDEO);
    check_controls();
    tap(60, 310, LAB_PLAY_AVI, 0);
    tap(720, 300, LAB_NONE, 0);
    tap(60, 310, LAB_PLAY_MKV, 0);
    lab_set_phone(LAB_PHONE_UNPLUGGED, 0, LAB_UNREPORTED);
    assert(ui.page == MEDIA);
}

static void check_settings(void)
{
    lab_reset();
    Vehicle v = ui.vehicle;
    assert(!lab_set_vehicle(&v) && lab_night());
    v.flags = MICOM_LIGHTS;
    assert(lab_set_vehicle(&v) && !lab_set_vehicle(&v) && lab_night());
    v.flags = 0;
    assert(lab_set_vehicle(&v) && !lab_night());
    MicomAudio a = {.setting = {0, 128, 128, 128, 128, 128, 1, 0, 1}};
    lab_set_audio(&a, 1, 0);
    lab_set_phone(LAB_PHONE_READY, 15, LAB_PLAYING);
    const enum Page targets[] = {SOUND, TONE, OPTIONS, APPEARANCE, CLOCK, TRIP, BLUETOOTH, SYSTEM};
    for (int i = 0; i < 8; ++i) {
        tap(680, 424, LAB_NONE, 0);
        check_controls();
        tap(113 + i % 4 * 191, 159 + i / 4 * 150, LAB_NONE, 0);
        assert(ui.page == targets[i]);
        check_controls();
        if (ui.page == SOUND) {
            tap(712, 178, LAB_MORE, FADER);
            tap(488, 342, LAB_NONE, 0);
        } else if (ui.page == OPTIONS) {
            tap(660, 178, LAB_LESS, RDS);
            tap(660, 260, LAB_MORE, TRAFFIC);
        } else if (ui.page == APPEARANCE) {
            tap(658, 203, LAB_NONE, 0);
            assert(lab_night());
            tap(146, 203, LAB_NONE, 0);
            assert(!lab_night());
        } else if (ui.page == CLOCK) {
            char clock[9];
            lab_set_clock(23, 59);
            tap(700, 342, LAB_NONE, 0);
            clock_label(clock);
            assert(!strcmp(clock, "00:00"));
            tap(700, 178, LAB_NONE, 0);
            clock_label(clock);
            assert(!strcmp(clock, "12:00 AM"));
        } else if (ui.page == SYSTEM)
            tap(676, 112, LAB_QUIT, 0);
    }
}

static void check_bluetooth(void)
{
    Bluetooth bt;
    lab_reset();
    lab_set_phone(LAB_PHONE_STORAGE, 0, LAB_UNREPORTED);
    MicomAudio usb = {.source = 2, .volume = 15};
    lab_set_audio(&usb, 1, 0);
    tap(684, 424, LAB_NONE, 0);
    tap(687, 308, LAB_NONE, 0);
    tap(457, 111, LAB_NONE, 0);
    assert(ui.page == BLUETOOTH);
    check_controls();
    tap(674, 110, LAB_NONE, 0);
    blue_reset(&bt, BLUE_WAITING);
    assert(!blue_event(&bt, 0x03040201, 0));
    assert(!blue_event(&bt, 0x04010d01, 2));
    assert(blue_event(&bt, 0x04010d01, 0) && bt.status == BLUE_OFFLINE);
    blue_reset(&bt, BLUE_TIMEOUT);
    assert(!blue_event(&bt, 0x04010d01, 1));
    assert(lab_set_bluetooth(&bt));
    tap(674, 110, LAB_BLUE_REFRESH, 0);
    snapshot();

    /* Synthetic scalar notifications exercise the parser independently of the UART sink. */
    blue_reset(&bt, BLUE_WAITING);
    assert(blue_event(&bt, 0x04010d01, 1) && bt.status == BLUE_READY);
    assert(bt.paired < 0 && bt.hands_free < 0 && bt.remote < 0);
    assert(!blue_event(&bt, 0x04010702, 0xffff));
    assert(blue_event(&bt, 0x04010702, 2) && bt.paired == 2 && bt.hands_free < 0);
    assert(blue_event(&bt, 0x03040101, 0) && bt.hands_free == 1);
    assert(blue_event(&bt, 0x03070101, 0) && bt.remote == 1);
    assert(lab_set_bluetooth(&bt) && changed() && lab_usb_route() == USB_ROUTED);
    assert(blue_event(&bt, 0x03040201, 0) && bt.call == BLUE_RINGING);
    assert(lab_set_bluetooth(&bt) && lab_usb_route() == USB_UNAVAILABLE);
    assert(lab_key(6, 1).kind == LAB_NONE);
    bt.status = BLUE_RECHECK;
    assert(blue_event(&bt, 0x03041301, 0) && bt.call == BLUE_TALKING);
    assert(blue_event(&bt, 0x04010d01, 1) && bt.call == BLUE_TALKING);
    assert(blue_event(&bt, 0x03070201, 0) && !bt.remote && bt.call == BLUE_TALKING);
    assert(!blue_event(&bt, 0x03040c02, 0) && bt.call == BLUE_TALKING);
    assert(blue_event(&bt, 0x03040c01, 0) && !bt.call);
    assert(lab_set_bluetooth(&bt) && lab_usb_route() == USB_ROUTED);
    assert(blue_event(&bt, 0x03041201, 0) && bt.call == BLUE_DIALING);
    assert(blue_event(&bt, 0x03040701, 0) && !bt.call && !bt.hands_free);
    assert(blue_event(&bt, 0x03010806, 0) && !bt.remote);
    assert(blue_event(&bt, 0x03040201, 0));
    bt.status = BLUE_RECHECK;
    assert(blue_event(&bt, 0x04010d01, 0) && bt.status == BLUE_OFFLINE);
    assert(!bt.call && bt.paired < 0 && bt.hands_free < 0 && bt.remote < 0);

    /* A failed connect changes nothing; normal (0) and abnormal (1) disconnects both clear. */
    blue_reset(&bt, BLUE_READY);
    assert(!blue_event(&bt, 0x03040101, 1) && bt.hands_free < 0);
    assert(!blue_event(&bt, 0x03070101, 1) && bt.remote < 0);
    for (unsigned reason = 0; reason < 2; ++reason) {
        assert(blue_event(&bt, 0x03040101, 0) && bt.hands_free == 1);
        assert(blue_event(&bt, 0x03070101, 0) && bt.remote == 1);
        assert(blue_event(&bt, 0x03040201, 0));
        assert(blue_event(&bt, 0x03040701, reason) && !bt.hands_free && !bt.call);
        assert(blue_event(&bt, 0x03070201, reason) && !bt.remote);
    }

    /* Associer needs a ready module and a known count; replies must match the request. */
    assert(lab_set_bluetooth(&bt));
    tap(272, 112, LAB_NONE, 0);
    blue_reset(&bt, BLUE_READY);
    assert(lab_set_bluetooth(&bt));
    tap(272, 112, LAB_NONE, 0);
    bt.paired = 0;
    assert(lab_set_bluetooth(&bt));
    tap(272, 112, LAB_BLUE_PAIR, 1);
    assert(!blue_event(&bt, 0x04010901, 1));
    bt.visibility = BLUE_OPENING;
    bt.pin = 1234;
    assert(blue_event(&bt, 0x04010901, 0) && bt.visibility == BLUE_ABORTING);
    assert(lab_set_bluetooth(&bt));
    tap(272, 112, LAB_NONE, 0);
    assert(blue_event(&bt, 0x04010901, 1) && bt.visibility == BLUE_PAIR_FAILED);
    assert(lab_set_bluetooth(&bt));
    tap(272, 112, LAB_BLUE_PAIR, 1);
    bt.visibility = BLUE_OPENING;
    assert(blue_event(&bt, 0x04010901, 1) && bt.visibility == BLUE_VISIBLE);
    snapshot();
    assert(lab_set_bluetooth(&bt) && changed());
    check_controls();
    tap(272, 112, LAB_BLUE_PAIR, 0);
    bt.visibility = BLUE_CLOSING;
    assert(lab_set_bluetooth(&bt));
    tap(272, 112, LAB_NONE, 0);
    bt.status = BLUE_OFFLINE;
    assert(!blue_event(&bt, 0x04010901, 0));
    assert(blue_event(&bt, 0x04010901, 1) && bt.visibility == BLUE_HIDDEN);
    bt.visibility = BLUE_VISIBLE;
    blue_reset(&bt, BLUE_OFFLINE);
    assert(bt.visibility == BLUE_HIDDEN && !bt.pin);
    blue_reset(&bt, BLUE_ABSENT);
    assert(bt.paired == -1 && !bt.call && !blue_event(&bt, 0x03040101, 0));
    tap(94, 114, LAB_NONE, 0);
    assert(ui.page == SYSTEM);
}

static void check_calls_and_music(void)
{
    Bluetooth bt;
    unsigned value;
    lab_reset();
    MicomAudio a = {.source = 2, .volume = 10};
    lab_set_audio(&a, 1, 0);
    blue_reset(&bt, BLUE_READY);
    assert(!blue_command(&bt, BLUE_ANSWER, &value) && !blue_command(&bt, BLUE_NEXT, &value));
    assert(lab_key(3, 0).value == SRC_FM && ui.page == RADIO); /* No Bluetooth player yet. */

    /* An incoming call wakes a darkened screen and takes it over. */
    tap(714, 46, LAB_NONE, 0);
    assert(lab_standby());
    assert(blue_event(&bt, 0x03040201, 0) && lab_set_bluetooth(&bt));
    assert(!lab_standby() && ui.page == CALL);
    check_controls();
    tap(217, 292, LAB_BLUE_COMMAND, BLUE_ANSWER);
    tap(583, 292, LAB_BLUE_COMMAND, BLUE_REJECT);
    assert(blue_command(&bt, BLUE_ANSWER, &value) == 0x01040301 && !value);
    assert(blue_command(&bt, BLUE_REJECT, &value) == 0x01040401);
    assert(!blue_command(&bt, BLUE_HANGUP, &value));
    tap(62, 424, LAB_NONE, 0);
    assert(ui.page == HOME);
    tap(534, 46, LAB_NONE, 0);
    assert(ui.page == CALL);

    assert(blue_event(&bt, 0x03041201, 0) && lab_set_bluetooth(&bt));
    check_controls();
    tap(400, 292, LAB_BLUE_COMMAND, BLUE_HANGUP);
    assert(blue_event(&bt, 0x03041301, 0) && lab_set_bluetooth(&bt));
    check_controls();
    tap(583, 292, LAB_BLUE_COMMAND, BLUE_HANGUP);
    assert(blue_command(&bt, BLUE_HANGUP, &value) == 0x01040c01);
    assert(!blue_event(&bt, 0x03041401, 2));
    assert(blue_event(&bt, 0x03041401, 0) && lab_set_bluetooth(&bt));
    assert(blue_event(&bt, 0x03040c01, 0) && bt.car_audio == -1 && lab_set_bluetooth(&bt));
    assert(ui.page == RADIO);
    assert(blue_event(&bt, 0x03040201, 0) && lab_set_bluetooth(&bt));
    assert(blue_event(&bt, 0x03040401, 0) && !bt.call && lab_set_bluetooth(&bt));
    assert(ui.page == RADIO);

    /* The Bluetooth source appears with a connected player. */
    assert(blue_event(&bt, 0x03070101, 0) && lab_set_bluetooth(&bt));
    LabRequest key = lab_key(3, 0);
    assert(key.kind == LAB_SOURCE && key.value == SRC_BLUETOOTH && ui.page == MEDIA);
    lab_show_radio();
    check_controls();
    tap(416, 117, LAB_SOURCE, SRC_BLUETOOTH);
    assert(ui.page == MEDIA);
    AudioCommand command = {0};
    assert(audio_request(&command, (LabRequest){LAB_SOURCE, SRC_BLUETOOTH}, &a, 0));
    assert(command.code == 0x64 && command.value == 5);
    a.source = 5;
    lab_set_audio(&a, 1, 0);
    check_controls();
    tap(108, 333, LAB_BLUE_COMMAND, BLUE_PREVIOUS);
    tap(262, 333, LAB_BLUE_COMMAND, BLUE_TOGGLE);
    tap(416, 333, LAB_BLUE_COMMAND, BLUE_NEXT);
    assert(blue_command(&bt, BLUE_NEXT, &value) == 0x01070301);
    assert(blue_command(&bt, BLUE_PREVIOUS, &value) == 0x01070401);
    assert(blue_command(&bt, BLUE_TOGGLE, &value) == 0x01070201 && value == 0);
    key = lab_key(6, 1);
    assert(key.kind == LAB_BLUE_COMMAND && key.value == BLUE_NEXT);
    assert(lab_key(7, 0).value == BLUE_PREVIOUS);
    assert(lab_key(3, 0).value == SRC_FM);
    tap(483, 424, LAB_NONE, 0);
    assert(blue_event(&bt, 0x03070201, 0) && lab_set_bluetooth(&bt));
    tap(262, 333, LAB_NONE, 0);
}

static const char *title(int index)
{
    (void)index;
    return "Départ";
}

static void check_media_shortcuts(void)
{
    lab_reset();
    MicomAudio a = {.source = 0, .station.khz = 94700, .volume = 12};
    lab_set_audio(&a, 1, 0);
    Bluetooth bt = {.status = BLUE_READY, .paired = 0};
    lab_set_bluetooth(&bt);
    tap(490, 424, LAB_NONE, 0);
    tap(642, 114, LAB_NONE, 0);
    assert(ui.page == BLUETOOTH);
    tap(92, 112, LAB_NONE, 0);
    assert(ui.page == MEDIA);
    bt.remote = 1;
    lab_set_bluetooth(&bt);
    tap(642, 114, LAB_SOURCE, SRC_BLUETOOTH);
    a.source = 5;
    lab_set_audio(&a, 1, 0);
    tap(586, 334, LAB_VOLUME, -1);
    lab_set_phone(LAB_PHONE_STORAGE, 0, LAB_UNREPORTED);
    tap(642, 114, LAB_SOURCE, SRC_USB);
    a.source = 2;
    lab_set_audio(&a, 1, 0);
    lab_set_usb(&(LocalAudioStatus){.count = 9, .track = -1}, title);
    tap(365, 112, LAB_NONE, 0);
    tap(737, 112, LAB_NONE, 0);
    assert(ui.page == TRACKS && ui.scroll == 1);
    assert(lab_press(130, 176));
    bt.call = BLUE_RINGING;
    lab_set_bluetooth(&bt);
    assert(!lab_release(130, 176).kind);
    lab_set_phone(LAB_PHONE_UNPLUGGED, 0, LAB_UNREPORTED);
    lab_set_usb(&(LocalAudioStatus){.track = -1}, NULL);
    assert(ui.page == CALL);
    bt.call = BLUE_IDLE;
    lab_set_bluetooth(&bt);
    assert(ui.page == MEDIA);
    check_controls();
}

static void check_mix(void)
{
    AudioMix m = {.volume = 6};
    unsigned full = mix_gain(&m, 1);
    assert(full && mix_gain(&m, 0) == full);
    m.speech = 1;
    assert(mix_gain(&m, 1) && mix_gain(&m, 1) < full && mix_gain(&m, 0) == full);
    m.call = m.voice = m.bluetooth_call = 1;
    m.speech = 0;
    assert(!mix_gain(&m, 1) && mix_gain(&m, 0) == full);
    m.voice = m.call = 0;
    m.volume = 4;
    assert(!mix_gain(&m, 1) && mix_gain(&m, 0) < full);
    m.bluetooth_call = 0;
    assert(mix_gain(&m, 1) == mix_gain(&m, 0) && mix_gain(&m, 1));
    m.silent = 1;
    assert(!mix_gain(&m, 1) && !mix_gain(&m, 0));
    m.silent = 0;
    m.volume = 0;
    assert(!mix_gain(&m, 1) && !mix_gain(&m, 0));
    lab_reset();
    lab_micom_event(0x74, 1);
    assert(lab_silent());
    lab_micom_event(0x70, 0);
    lab_micom_event(0x74, 0);
    assert(lab_silent());
    lab_micom_event(0x71, 0);
    assert(!lab_silent());
    tap(680, 42, LAB_NONE, 0);
    assert(lab_standby() && !lab_silent());
}

static void check_languages(void)
{
    static const char *const names[] = {"Français", "English", "Español", "Italiano", "Deutsch"};
    static const char *const settings[] = {"Réglages", "Settings", "Ajustes", "Impostazioni", "Einstellungen"};
    lab_reset();
    assert(ui.language == LANG_FR);
    tap(680, 424, LAB_NONE, 0);
    assert(lab_press(347, 114) && lab_move(471, 114));
    lab_release(347, 114);
    assert(ui.language == LANG_FR);
    for (int i = 1; i <= LANG_COUNT; ++i) {
        enum Language lang = i % LANG_COUNT;
        snapshot();
        tap(223 + lang * 124, 114, LAB_NONE, 0);
        assert(ui.language == lang && ui.page == SETTINGS && changed());
        assert(!strcmp(label(SETTINGS), settings[lang]));
        assert(decimal_separator() == (lang == LANG_EN ? '.' : ','));
        for (int id = T_NONE + 1; id < T_COUNT; ++id)
            assert(tr(id) && *tr(id));
        LabControl c;
        int choices = 0;
        for (int j = 0; lab_control(j, &c); ++j) {
            if (c.bounds.y == 88) {
                assert(choices < LANG_COUNT && !strcmp(c.label, names[choices]));
                assert(c.selected == (choices == (int)lang));
                ++choices;
            }
        }
        assert(choices == LANG_COUNT);
    }

    /* Exercise every clock/language byte with a matching CRC, including reserved bits. */
    for (int flags = 0; flags < 256; ++flags) {
        ui.language = flags >> 4;
        ui.twelve = flags & 15;
        Preferences saved = preferences_capture(5);
        assert(saved.bytes[7] == flags);
        lab_reset();
        int valid = (flags >> 4) < LANG_COUNT && (flags & 15) <= 1;
        assert(preferences_sequence(&saved) == (valid ? 5 : -1));
        preferences_restore(&saved);
        assert((int)ui.language == (valid ? flags >> 4 : LANG_FR));
        assert(ui.twelve == (valid ? flags & 1 : 0));
    }
}

static void check_preferences(void)
{
    lab_reset();
    ui.theme = 2;
    ui.twelve = 1;
    ui.clock_offset = 1439;
    ui.volume = 0;
    ui.unmuted = 10;
    Preferences saved = preferences_capture(65535);
    assert(preferences_sequence(&saved) == 65535);
    lab_reset();
    for (unsigned bit = 0; bit < 8 * sizeof saved.bytes; ++bit) {
        Preferences bad = saved;
        bad.bytes[bit / 8] ^= 1u << (bit % 8);
        assert(preferences_sequence(&bad) == -1);
        preferences_restore(&bad);
        assert(!ui.theme && !ui.twelve && !ui.clock_offset && ui.volume == 6 && ui.unmuted == 6);
    }
    preferences_restore(&saved);
    assert(ui.theme == 2 && ui.twelve && ui.clock_offset == 1439 && !ui.volume && ui.unmuted == 10);
    lab_set_phone(LAB_PHONE_READY, 0, LAB_STOPPED);
    tap(490, 424, LAB_NONE, 0);
    tap(686, 218, LAB_NONE, 0);
    assert(lab_volume() == 10);
    Preferences next = preferences_capture(65536);
    assert(preferences_sequence(&next) == 0);
    int *fields[] = {&ui.theme, &ui.twelve, &ui.clock_offset, &ui.volume, &ui.unmuted, &ui.volume};
    int invalid[] = {3, 2, 1440, 11, 0, 8};
    for (unsigned i = 0; i < sizeof fields / sizeof *fields; ++i) {
        preferences_restore(&next);
        *fields[i] = invalid[i];
        Preferences bad = preferences_capture(0);
        assert(preferences_sequence(&bad) == -1);
    }
    preferences_restore(&next);
    snapshot();
    assert(preferences_error(1) && changed() && !preferences_error(1));
    assert(preferences_error(0) && !changed());
}

static void check_vehicle(void)
{
    lab_reset();
    snapshot();
    lab_micom_event(0x12, 1);
    assert(!changed()); /* Raw manager messages only belong on the system page. */
    event(0xc9, 21 << 8);
    event(0xc9, 21 << 8 | 2);
    event(0xc9, (unsigned)-5 << 8);
    event(0xc9, 0x1a2 << 8);
    snapshot();
    lab_micom_event(0xc9, 0x80000000u);
    assert(!changed());
    event(0xc9, 21 << 8 | 1);
    Vehicle v = ui.vehicle;
    v.flags = MICOM_IGNITION;
    assert(lab_set_vehicle(&v) && vehicle_outside(ui.temperature) == 21);
    tap(400, 350, LAB_NONE, 0);
    assert(ui.page == VEHICLE);
    check_controls();
    snapshot();
    v.rear = 1;
    assert(lab_set_vehicle(&v) && changed());
    const enum Page pages[] = {TRIP, ECO, SENSORS, VEHICLE};
    for (int i = 0; i < 4; ++i) {
        tap(255 + (i + 1) % 4 * 150, 112, LAB_NONE, 0);
        assert(ui.page == pages[i]);
        check_controls();
    }
    lab_set_phone(LAB_PHONE_READY, 15, LAB_PLAYING);
    snapshot();
    assert(lab_set_banner(1) && changed() && !lab_set_banner(1));
    check_controls();
    tap(710, 45, LAB_NONE, 0);
    tap(490, 45, LAB_NONE, 0);
    assert(!lab_standby() && ui.page == VEHICLE);
    assert(lab_set_banner(0) && !changed());
    tap(490, 45, LAB_RESUME_PHONE, 0);
    vehicle_read(&v, NULL, 0);
    assert(lab_set_vehicle(&v) && vehicle_outside(ui.temperature) == TEMP_UNKNOWN && lab_night());
    tap(95, 424, LAB_NONE, 0);
    assert(ui.page == HOME);
}

int main(void)
{
    check_gestures();
    check_return_routes();
    check_home();
    check_media();
    check_radio();
    check_settings();
    check_bluetooth();
    check_calls_and_music();
    check_media_shortcuts();
    check_mix();
    check_languages();
    check_preferences();
    check_vehicle();
    return 0;
}
