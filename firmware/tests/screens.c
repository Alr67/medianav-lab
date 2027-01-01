/* SPDX-License-Identifier: MIT */
/* Every native screen in both themes, with synthetic data: touch layout checks and optional
   native-size PPM previews. Usage: screens-test [existing-directory] */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "view.h"

static unsigned short pixels[LAB_WIDTH * LAB_HEIGHT];

static const char *track_title(int track)
{
    static const char *const titles[] = {
        "Les longues routes départementales de l'été indien",
        "Été à la côte", "Une chanson au titre beaucoup trop long pour tenir sur une seule ligne",
        "Clair de lune", "Le réveil des oiseaux", "Retour à la maison",
        "À bientôt", "Dernière étape avant l'arrivée",
    };
    return titles[track % 8];
}

static void radio(int source, int band, unsigned khz)
{
    MicomAudio a = {.source = source, .volume = 17, .band = band, .preset = 0, .listed = 1,
                    .station = {khz, "RIVAGE", "Émission spéciale : les nouveautés de la chanson "
                                "française, avec des invités en direct jusqu'à 18 heures"},
                    .setting = {3, 128, 126, 131, 128, 130, 1, 1, 0}};
    static const char *const names[] = {"RIVAGE", "Fréquence Côtière", "AURORE", "Info Trafic Sud-Ouest"};
    for (int i = 0; i < 4; ++i) {
        strcpy(a.name[i], names[i]);
        strcpy(a.name[RADIO_PRESETS + i], names[3 - i]);
        static const char *const frequencies[] = {"89,5 MHz", "94,7 MHz", "97,5 MHz", "103,2 MHz"};
        strcpy(a.frequency[i], frequencies[i]);
    }
    if (band) {
        a.station.ps[0] = 0;
        a.station.text[0] = 0;
    }
    lab_set_audio(&a, 1, 0);
}

static void phone(enum LabPhone status)
{
    lab_set_phone(status, 31, LAB_PLAYING);
    lab_set_phone_info(&(LabPhoneInfo){.title = "Les longues routes départementales de l'été indien",
                                       .artist = "Ensemble instrumental des bords de rivière",
                                       .battery = 78});
}

/* Common state: phone connected, FM playing, vehicle values available. */
static void base(void)
{
    lab_reset();
    lab_set_clock(14, 32);
    radio(SRC_FM, 0, 94700);
    phone(LAB_PHONE_READY);
    Vehicle v = {.trip = {0, 0, 4827, 312, 64, 582, 29730, 78, 64, 91, 77, 135},
                 .flags = MICOM_IGNITION | MICOM_LIGHTS, .speed_tenths = 870, .front = 0, .rear = 1,
                 .tilt = {-3, 2}, .start_minutes = 10, .start_program = 2};
    lab_set_vehicle(&v);
    lab_micom_event(0xc9, 21 << 8);
}

static void bluetooth(enum BlueCall call, enum BlueVisibility visibility)
{
    lab_set_bluetooth(&(Bluetooth){.status = BLUE_READY, .paired = 2, .hands_free = 1, .remote = 1,
                                   .call = call, .car_audio = 1, .visibility = visibility, .pin = 4821});
}

static void unplugged(void) { phone(LAB_PHONE_UNPLUGGED); }
static void interrupted(void) { phone(LAB_PHONE_INTERRUPTED); }
static void no_picture(void) { phone(LAB_PHONE_RETRY); }
static void unavailable(void) { lab_reset(); }
static void am(void) { radio(0, 1, 900); }
static void aux(void) { radio(1, 0, 94700); }
static void five_sources(void) { bluetooth(BLUE_IDLE, BLUE_HIDDEN); }
static void saving(void) { ui.saving = 1; }
static void save_error(void) { ui.save_error = 1; ui.twelve = 1; }
static void usb(void)
{
    phone(LAB_PHONE_STORAGE);
    radio(2, 0, 94700);
    lab_set_player(LAB_USB_READY);
    LocalAudioStatus s = {.state = LOCAL_PLAYING, .repeat = LOCAL_REPEAT_ONE, .shuffle = 1,
                          .track = 2, .count = 24, .elapsed_ms = 83000, .duration_ms = 247000};
    lab_set_usb(&s, track_title);
}
static void usb_empty(void)
{
    phone(LAB_PHONE_STORAGE);
    lab_set_usb(&(LocalAudioStatus){.error = LOCAL_NO_TRACKS, .track = -1}, track_title);
}
static void video(void) { usb(); ui.player = LAB_USB_MISSING; }
static void bt_player(void) { bluetooth(BLUE_IDLE, BLUE_HIDDEN); radio(5, 0, 94700); }
static void media_picker(void) { unplugged(); bluetooth(BLUE_IDLE, BLUE_HIDDEN); }
static void media_setup(void) { unplugged(); bluetooth(BLUE_IDLE, BLUE_HIDDEN); ui.bluetooth.remote = 0; }
static void last_page(void)
{
    usb();
    ui.usb.count = 128;
    ui.usb.partial = 1;
    ui.usb.track = 126;
    ui.scroll = 15;
}
static void partial_keys(void) { lab_set_phone(LAB_PHONE_READY, 2, LAB_PAUSED); ui.info.battery = 100; }
static void incoming(void) { bluetooth(BLUE_RINGING, BLUE_HIDDEN); }
static void dialing(void) { bluetooth(BLUE_DIALING, BLUE_HIDDEN); }
static void active(void) { bluetooth(BLUE_TALKING, BLUE_HIDDEN); }
static void call_elsewhere(void) { active(); ui.page = HOME; }
static void pairing(void) { bluetooth(BLUE_IDLE, BLUE_VISIBLE); }
static void banner(void) { lab_set_banner(1); }
static void dark(void) { ui.dark = 1; }
static void standby(void) { lab_micom_event(0x70, 0); }

static const struct Screen {
    const char *name;
    enum Page page; /* HOME keeps the page chosen by prepare. */
    void (*prepare)(void);
} screens[] = {
    {"home", HOME, 0},
    {"home-unplugged", HOME, unplugged},
    {"home-interrupted", HOME, interrupted},
    {"home-no-picture", HOME, no_picture},
    {"home-unavailable", HOME, unavailable},
    {"home-in-call", HOME, call_elsewhere},
    {"radio-fm", RADIO, 0},
    {"radio-fm-bluetooth", RADIO, five_sources},
    {"radio-am", RADIO, am},
    {"radio-aux", RADIO, aux},
    {"radio-unavailable", RADIO, unavailable},
    {"radio-presets", PRESETS, 0},
    {"radio-presets-save", PRESETS, saving},
    {"radio-stations", STATIONS, 0},
    {"media-android-auto", MEDIA, 0},
    {"media-unplugged", MEDIA, unplugged},
    {"media-picker", MEDIA, media_picker},
    {"media-setup", MEDIA, media_setup},
    {"media-partial-keys", MEDIA, partial_keys},
    {"media-usb", MEDIA, usb},
    {"media-usb-empty", MEDIA, usb_empty},
    {"media-usb-tracks", TRACKS, usb},
    {"media-usb-last", TRACKS, last_page},
    {"media-video", VIDEO, video},
    {"media-bluetooth", MEDIA, bt_player},
    {"call-incoming", HOME, incoming},
    {"call-outgoing", HOME, dialing},
    {"call-active", HOME, active},
    {"settings", SETTINGS, 0},
    {"settings-unsaved", SETTINGS, save_error},
    {"settings-sound", SOUND, 0},
    {"settings-tone", TONE, 0},
    {"settings-radio-options", OPTIONS, 0},
    {"settings-appearance", APPEARANCE, 0},
    {"settings-clock", CLOCK, save_error},
    {"settings-system", SYSTEM, five_sources},
    {"settings-bluetooth", BLUETOOTH, five_sources},
    {"settings-bluetooth-pairing", BLUETOOTH, pairing},
    {"vehicle", VEHICLE, 0},
    {"vehicle-trip", TRIP, 0},
    {"vehicle-eco", ECO, 0},
    {"vehicle-sensors", SENSORS, 0},
    {"vehicle-banner", VEHICLE, banner},
    {"screen-off", HOME, dark},
    {"standby", HOME, standby},
};

static void check_layout(const char *name)
{
    LabControl a, b;
    int count = 0;
    for (; lab_control(count, &a); ++count) {
        LabRect r = a.bounds;
        int ok = a.label && a.label[0] && r.x >= 0 && r.y >= 0 && r.width >= 48 && r.height >= 48 &&
                 r.x + r.width <= LAB_WIDTH && r.y + r.height <= LAB_HEIGHT;
        /* Only station names and track titles may need an ellipsis. */
        int metadata = (ui.page == TRACKS || ui.page == STATIONS || ui.page == PRESETS) &&
                       r.y >= 150 && r.y < 395;
        if (ok && !metadata)
            ok = text_width(BUTTON, a.label) <= r.width - 16;
        for (int i = 0; ok && i < count; ++i) {
            lab_control(i, &b);
            LabRect o = b.bounds;
            ok = r.x + r.width <= o.x || o.x + o.width <= r.x ||
                 r.y + r.height <= o.y || o.y + o.height <= r.y;
        }
        if (!ok)
            fprintf(stderr, "%s (language %d): bad control %d \"%s\" at %d,%d %dx%d\n",
                    name, ui.language, count, a.label, r.x, r.y, r.width, r.height);
        assert(ok);
    }
    /* Only the manager's standby may leave nothing to touch. */
    assert(count || ui.standby);
}

/* Taps every control from this screen, then restores it. Returns the pages reached. */
static unsigned check_navigation(const char *name)
{
    unsigned reached = 0;
    Dashboard saved = ui;
    static unsigned short held[LAB_WIDTH * LAB_HEIGHT];
    LabControl c;
    for (int i = 0; lab_control(i, &c); ++i) {
        int x = c.bounds.x + c.bounds.width / 2, y = c.bounds.y + c.bounds.height / 2;
        if (lab_press(x, y)) {
            lab_draw(held);
            if (!memcmp(held, pixels, sizeof pixels)) {
                fprintf(stderr, "%s: no press feedback for %s\n", name, c.label);
                assert(0);
            }
        }
        assert(ui.page == saved.page);
        int back = ui.press.action == GO && !strcmp(c.label, tr(T_BACK));
        LabRequest request = lab_release(x, y);
        if (!strcmp(c.label, "LG")) {
            assert(request.kind == LAB_QUIT);
            assert(!ui.banner || c.bounds.x >= 690);
        }
        assert((unsigned)ui.page <= SENSORS);
        check_layout(name);
        if (!saved.dark) {
            if (i < TABS)
                assert((int)ui.page == i);
            if (back)
                assert(ui.page != saved.page);
        }
        reached |= 1u << ui.page;
        ui = saved;
    }
    return reached;
}

static void write_ppm(const char *directory, const char *name, const char *theme)
{
    char path[1024];
    int length = snprintf(path, sizeof path, "%s/%s-%s.ppm", directory, name, theme);
    assert(length > 0 && length < (int)sizeof path);
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        assert(file);
    }
    fprintf(file, "P6\n%d %d\n255\n", LAB_WIDTH, LAB_HEIGHT);
    for (int i = 0; i < LAB_WIDTH * LAB_HEIGHT; ++i) {
        unsigned c = pixels[i], r = c >> 11, g = c >> 5 & 63, b = c & 31;
        unsigned char rgb[] = {r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2};
        fwrite(rgb, 1, sizeof rgb, file);
    }
    int failed = ferror(file);
    failed |= fclose(file);
    assert(!failed);
}

int main(int argc, char **argv)
{
#ifdef MEDIANAV_PREVIEW
    base();
    for (int visible = 0; visible <= 1; ++visible) {
        lab_set_banner(visible);
        assert(lab_press(740, 44));
        assert(lab_release(740, 44).kind == LAB_QUIT);
    }
#endif
    static const char *const themes[] = {"day", "night"};
    unsigned reached[LANG_COUNT] = {0};
    for (unsigned i = 0; i < sizeof screens / sizeof *screens; ++i) {
        const struct Screen *s = screens + i;
        for (int theme = 0; theme < 2; ++theme) {
            base();
            if (s->prepare)
                s->prepare();
            if (s->page != HOME)
                ui.page = s->page;
            ui.theme = theme + 1;
            for (enum Language lang = LANG_FR; lang < LANG_COUNT; ++lang) {
                ui.language = lang;
                check_layout(s->name);
                lab_draw(pixels);
                reached[lang] |= check_navigation(s->name);
                if (argc > 1 && lang == LANG_FR)
                    write_ppm(argv[1], s->name, themes[theme]);
            }
        }
    }
    /* Every page, including calls, is reachable by touch from some screen. */
    for (int i = 0; i < LANG_COUNT; ++i)
        assert(reached[i] == (1u << (SENSORS + 1)) - 1);
    return 0;
}
