/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <limits.h>
#include <string.h>

#include "raster.h"

static unsigned short pixels[LAB_WIDTH * LAB_HEIGHT + 2];

static LabControl control(int index)
{
    LabControl result;
    assert(lab_control(index, &result));
    assert(result.bounds.x >= 0);
    assert(result.bounds.y >= 0);
    assert(result.bounds.x + result.bounds.width <= LAB_WIDTH);
    assert(result.bounds.y + result.bounds.height <= LAB_HEIGHT);
    assert(result.bounds.width >= 44 && result.bounds.height >= 44);
    return result;
}

static void tap(int index)
{
    LabRect r = control(index).bounds;
    assert(!lab_tap(r.x + r.width / 2, r.y + r.height / 2));
}

static unsigned short draw(void)
{
    pixels[0] = 123;
    pixels[LAB_WIDTH * LAB_HEIGHT + 1] = 456;
    lab_draw(pixels + 1);
    assert(pixels[0] == 123 && pixels[LAB_WIDTH * LAB_HEIGHT + 1] == 456);
    return pixels[1];
}

static void render_text(const char *label)
{
    raster_begin(pixels);
    fill((LabRect){0, 0, LAB_WIDTH, LAB_HEIGHT}, 0);
    text(10, 60, DISPLAY, label, 0xffff);
}

/* Every French accented letter has its own glyph; truncated UTF-8 stays in bounds. */
static void check_french_glyphs(void)
{
    static const char *const letters[] = {"À", "Ç", "É", "à", "â", "ç", "è", "é",
                                          "ê", "ë", "î", "ï", "ô", "ù", "û", "ü"};
    static unsigned short fallback[LAB_WIDTH * LAB_HEIGHT];

    render_text("?");
    memcpy(fallback, pixels, sizeof fallback);
    for (unsigned i = 0; i < sizeof letters / sizeof letters[0]; i++) {
        render_text(letters[i]);
        assert(memcmp(fallback, pixels, sizeof fallback) != 0);
    }
    render_text("\xc3");
    assert(memcmp(fallback, pixels, sizeof fallback) == 0);
}

static void check_projection_controls(void)
{
    LabControl unused;
    lab_reset();
    for (int status = LAB_PHONE_READY; status <= LAB_PHONE_ERROR; ++status) {
        int live = status == LAB_PHONE_READY || status == LAB_PHONE_RETRY;
        int restart = status == LAB_PHONE_ENDED || status == LAB_PHONE_INTERRUPTED;
        int connected = live || status == LAB_PHONE_WAITING;
        int first = 7 + (restart || live) + connected;
        enum LabAction expected = restart ? LAB_RELAUNCH_PHONE : live ? LAB_RESUME_PHONE : LAB_NONE;
        lab_set_phone(status, 15, LAB_PLAYING);
        for (int page = 0; page < 4; ++page) {
            tap(page);
            assert(lab_tap(536, 46) == expected);
            if (restart)
                assert(strcmp(control(7).label, "Relancer") == 0);
            if (connected)
                assert(strcmp(control(first - 1).label, "Couper") == 0);
            if (!page) {
                assert(strcmp(control(first).label, "Voir la radio") == 0);
                assert(lab_tap(328, 306) == (live ? LAB_NAVIGATION : LAB_NONE));
            }
            if (page == 2) {
                assert(lab_tap(420, 308) == (live ? LAB_NEXT : LAB_NONE));
                assert(!lab_control(first + (live ? 3 : connected ? 0 : 1), &unused));
            }
            draw();
        }
    }
    lab_set_phone((enum LabPhone)UINT_MAX, 15, LAB_PLAYING);
    assert(lab_tap(536, 46) == LAB_NONE);
    draw();
}

static void check_radio(void)
{
    LabControl unused;
    lab_reset();
    assert(!lab_radio());
    tap(1);
    assert(!strcmp(lab_radio()->ps, "Aurore"));
    tap(8);
    assert(lab_radio()->khz == 94700 && !lab_radio()->ps[0] && !lab_radio()->text[0]);
    RadioStation station = {107950, "WWWWWWWW", ""};
    memset(station.text, 'W', 64);
    lab_set_radio(&station);
    draw();
    assert(!lab_control(7, &unused));
    assert(lab_tap(400, 300) == LAB_NONE && lab_radio()->khz == 107950);
    lab_set_phone(LAB_PHONE_INTERRUPTED, 0, LAB_UNREPORTED);
    assert(lab_tap(536, 46) == LAB_RELAUNCH_PHONE);
    assert(!lab_control(8, &unused));
    lab_set_radio(&(RadioStation){0});
    assert(!lab_radio()->ps[0] && !lab_radio()->text[0]);
    draw();
}

int main(void)
{
    LabControl unused;
    unsigned short dark;

    check_french_glyphs();
    check_radio();
    check_projection_controls();
    lab_reset();
    assert(control(0).selected == 1 && lab_volume() == 6);
    assert(strcmp(control(6).label, "Quitter") == 0);
    assert(lab_tap(714, 46) == LAB_QUIT);
    assert(lab_tap(651, 46) == 0);
    assert(strcmp(control(7).label, "Voir la radio") == 0);
    assert(!lab_control(INT_MIN, &unused) && !lab_control(8, &unused));
    dark = draw();
    lab_tap(-1, -1);
    lab_tap(221, 338);
    lab_tap(23, 411);
    assert(control(0).selected == 1);

    lab_tap(46, 276);
    assert(control(1).selected == 1 && control(7).selected == 1);
    assert(strcmp(control(9).label, "Rivage FM 103,2") == 0);
    tap(9);
    assert(control(9).selected == 1 && control(7).selected == 0);
    assert(draw() == dark);
    lab_set_phone(LAB_PHONE_READY, 0, LAB_UNREPORTED);
    assert(strcmp(control(4).label, "Baisser le volume du téléphone") == 0);
    assert(strcmp(control(5).label, "Augmenter le volume du téléphone") == 0);
    assert(strcmp(control(7).label, "Reprendre") == 0);
    assert(lab_tap(536, 46) == LAB_RESUME_PHONE);
    assert(control(11).selected == 1);
    assert(strcmp(control(8).label, "Couper") == 0);
    tap(4);
    tap(8);
    assert(lab_volume() == 0 && strcmp(control(8).label, "Rétablir") == 0);
    lab_set_phone(LAB_NO_PHONE, 0, LAB_UNREPORTED);
    lab_set_phone(LAB_PHONE_READY, 0, LAB_UNREPORTED);
    tap(8);
    assert(lab_volume() == 5);
    tap(5);
    lab_set_phone(LAB_PHONE_WAITING, 0, LAB_UNREPORTED);
    assert(lab_tap(536, 46) == LAB_NONE);
    tap(9);
    assert(control(9).selected == 1 && draw() == dark);
    lab_set_phone(LAB_PHONE_RETRY, 0, LAB_UNREPORTED);
    assert(lab_tap(536, 46) == LAB_RESUME_PHONE);
    lab_set_phone(LAB_NO_PHONE, 0, LAB_UNREPORTED);
    assert(strcmp(control(4).label, "Baisser le volume de démo") == 0);
    assert(lab_tap(536, 46) == LAB_NONE && control(8).selected == 1);
    tap(9);

    tap(2);
    assert(control(2).selected == 1);
    assert(strcmp(control(7).label, "Lire la démo") == 0);
    tap(7);
    assert(strcmp(control(7).label, "Pause démo") == 0);
    assert(draw() == dark);
    tap(1);
    assert(control(9).selected == 1);
    tap(2);
    assert(strcmp(control(7).label, "Pause démo") == 0);
    tap(7);
    assert(strcmp(control(7).label, "Lire la démo") == 0);

    for (int i = 0; i < 12; i++)
        tap(5);
    assert(lab_volume() == 10);
    for (int i = 0; i < 12; i++)
        tap(4);
    assert(lab_volume() == 0);
    lab_set_phone(LAB_PHONE_READY, 0, LAB_UNREPORTED);
    tap(8);
    assert(lab_volume() == 1);
    tap(8);
    tap(5);
    assert(lab_volume() == 1);
    lab_set_phone(LAB_NO_PHONE, 0, LAB_UNREPORTED);

    tap(3);
    assert(control(3).selected == 1 && control(7).selected == 1 && lab_night());
    tap(8);
    assert(control(8).selected == 1 && control(7).selected == 0 && !lab_night());
    assert(draw() != dark);
    tap(0);
    assert(control(0).selected == 1 && draw() != dark);
    lab_reset();
    assert(control(0).selected == 1 && lab_volume() == 6 && draw() == dark);
    lab_set_phone(LAB_PHONE_READY, 7, LAB_UNREPORTED);
    assert(!lab_control(10, &unused) && lab_tap(328, 306) == LAB_NONE);
    lab_set_phone(LAB_PHONE_READY, 8, LAB_UNREPORTED);
    assert(strcmp(control(10).label, "Navigation") == 0 && !lab_control(11, &unused));
    assert(lab_tap(328, 306) == LAB_NAVIGATION && control(0).selected == 1);
    tap(2);
    assert(!lab_control(9, &unused) && lab_tap(264, 308) == LAB_NONE);
    tap(0);
    lab_set_phone(LAB_PHONE_WAITING, 15, LAB_UNREPORTED);
    assert(!lab_control(9, &unused) && lab_tap(328, 306) == LAB_NONE);
    lab_set_phone(LAB_PHONE_RETRY, 15, LAB_UNREPORTED);
    lab_set_gps(LAB_GPS_WAITING, NULL);
    assert(lab_tap(328, 306) == LAB_NAVIGATION && !lab_showing_gps());
    lab_set_phone(LAB_NO_PHONE, 15, LAB_UNREPORTED);
    assert(strcmp(control(8).label, "Position GPS") == 0);
    tap(8);
    assert(lab_showing_gps() && control(0).selected == 1);
    assert(strcmp(control(7).label, "Retour") == 0 && !lab_control(8, &unused));
    draw();
    LabPosition sample = {-900000, -1800000, 12, -32, 86399};
    lab_set_gps(LAB_GPS_FIX, &sample);
    draw();
    tap(5);
    assert(lab_showing_gps() && lab_volume() == 7);
    tap(7);
    assert(!lab_showing_gps());
    tap(8);
    lab_set_gps(LAB_GPS_ERROR, NULL);
    draw();
    tap(2);
    assert(!lab_showing_gps() && control(2).selected == 1);
    lab_reset();
    assert(!lab_control(8, &unused));
    lab_set_player(LAB_USB_READY);
    tap(2);
    assert(control(4).selected == 1 && control(5).selected == 0);
    assert(strcmp(control(7).label, "Lire la vidéo") == 0);
    assert(lab_tap(120, 300) == LAB_PLAY_AVI);
    lab_set_phone(LAB_PHONE_READY, 0, LAB_UNREPORTED);
    assert(!lab_control(9, &unused) && lab_tap(120, 300) == LAB_NONE);
    lab_set_phone(LAB_PHONE_READY, 5, LAB_UNREPORTED);
    assert(strcmp(control(9).label, "Précédent") == 0);
    assert(strcmp(control(10).label, "Suivant") == 0 && !lab_control(11, &unused));
    assert(lab_tap(108, 308) == LAB_PREVIOUS && lab_tap(420, 308) == LAB_NEXT);
    assert(lab_tap(264, 308) == LAB_NONE);
    lab_set_phone(LAB_PHONE_READY, 7, LAB_PAUSED);
    assert(strcmp(control(10).label, "Lecture / pause") == 0);
    draw();
    assert(pixels[1 + 224 * LAB_WIDTH + 260] == RGB(111, 240, 204));
    assert(lab_tap(264, 308) == LAB_PLAY_PAUSE && lab_tap(420, 308) == LAB_NEXT);
    draw();
    assert(pixels[1 + 224 * LAB_WIDTH + 260] == RGB(111, 240, 204));
    tap(8);
    assert(lab_volume() == 0);
    tap(8);
    lab_set_phone(LAB_PHONE_WAITING, 7, LAB_UNREPORTED);
    assert(lab_tap(264, 308) == LAB_NONE && !lab_control(8, &unused));
    lab_set_phone(LAB_NO_PHONE, 0, LAB_UNREPORTED);
    assert(lab_tap(120, 300) == LAB_PLAY_AVI && lab_volume() == 6);
    lab_set_player(LAB_USB_MISSING);
    draw();
    tap(5);
    assert(control(5).selected == 1 && lab_volume() == 6);
    assert(lab_tap(120, 300) == LAB_PLAY_MKV);
    lab_set_player(LAB_PLAYER_ERROR);
    draw();
    tap(0);
    tap(4);
    assert(lab_volume() == 5);
    tap(2);
    assert(lab_tap(120, 300) == LAB_PLAY_MKV);
    tap(4);
    assert(lab_tap(120, 300) == LAB_PLAY_AVI);
    lab_reset();
    tap(2);
    assert(strcmp(control(7).label, "Lire la démo") == 0);
    lab_set_phone(LAB_PHONE_RETRY, 2, LAB_UNREPORTED);
    assert(lab_tap(264, 308) == LAB_PLAY_PAUSE && !lab_control(10, &unused));
    lab_set_phone(LAB_NO_PHONE, 0, LAB_UNREPORTED);
    assert(strcmp(control(7).label, "Lire la démo") == 0);
    return 0;
}
