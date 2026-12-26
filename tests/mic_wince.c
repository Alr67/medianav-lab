/* SPDX-License-Identifier: MIT */
/* Run the upstream Android Auto audio module against CE, with a local PCM sink. */
#include "win.h"

static HANDLE mutex, changed;
static volatile int event;
static unsigned callbacks;
static const char *failure;
static short period[32];

void core_lock(void) { WaitForSingleObject(mutex, INFINITE); }
void core_unlock(void) { ReleaseMutex(mutex); }
FILE *record_open(const char *name) { (void)name; return NULL; }

void plat_log(const char *fmt, ...)
{
    (void)fmt;
}

static void mic_event(int value)
{
    event = value;
    SetEvent(changed);
}

void aa_mic_data(const uint8_t *pcm, size_t len)
{
    if (len != 2048) {
        failure = "callback length";
        return;
    }
    const short *samples = (const short *)pcm;
    /* Skip the filter transient at each change of the block's DC offset. */
    int tag = (callbacks % 64) * 16;
    int sum = 0;
    for (unsigned i = 32; i < 1024; i++) {
        if (!callbacks && i < 64) {
            period[i % 32] = samples[i];
            sum += samples[i];
        } else if (samples[i] != period[i % 32] + tag) {
            failure = "block order or phase";
        }
    }
    if (sum < -32 || sum > 32) {
        failure = "missing first block";
    }
    callbacks++;
}

/* sin(2*pi*i/32) * 16384 */
static const short sine[32] = {
    0, 3196, 6270, 9102, 11585, 13623, 15137, 16069,
    16384, 16069, 15137, 13623, 11585, 9102, 6270, 3196,
    0, -3196, -6270, -9102, -11585, -13623, -15137, -16069,
    -16384, -16069, -15137, -13623, -11585, -9102, -6270, -3196 };

/* Squared amplitude of harmonic k of the 32-sample period (500 Hz at 16 kHz). */
static int power(const short *x, unsigned k)
{
    int re = 0, im = 0;
    for (unsigned i = 0; i < 32; i++) {
        re += x[i] * sine[(k * i + 8) % 32] >> 14;
        im += x[i] * sine[k * i % 32] >> 14;
    }
    re >>= 4;
    im >>= 4;
    return re * re + im * im;
}

static const char *check(void)
{
    static short speech[8000];
    for (unsigned i = 0; i < 8000; i++) {
        speech[i] = i % 40 < 20 ? 4096 : -4096;
    }
    audio_mic_event = mic_event;
    audio_init();
    core_lock();
    /* Open the 48 kHz media stream first, without queuing any media. */
    plat_audio(AA_CH_MEDIA, (const uint8_t *)speech, 0);
    plat_audio(AA_CH_SPEECH, (const uint8_t *)speech, sizeof(speech));
    plat_mic(1);
    core_unlock();
    if (WaitForSingleObject(changed, 2000) || event != MIC_OPENED) {
        return "open";
    }
    DWORD start = GetTickCount();
    Sleep(2000);
    core_lock();
    plat_mic(0);
    core_unlock();
    if (WaitForSingleObject(changed, 2000) || event != MIC_CLOSED) {
        return "close";
    }
    DWORD elapsed = GetTickCount() - start;
    if (failure) {
        return failure;
    }
    if (callbacks * 64 + 130 < elapsed || callbacks * 64 > elapsed + 64) {
        NKDbgPrintfW(L"LAB mic %u blocks in %lu ms\n", callbacks, elapsed);
        return "capture timing";
    }
    /* Square wave fundamentals within 3% of 2608 (500 Hz) and 5215 (1 kHz). */
    int low = power(period, 1), high = power(period, 2);
    if (low < 2530 * 2530 || low > 2686 * 2686 || high < 5059 * 5059 || high > 5371 * 5371) {
        return "fundamental";
    }
    return NULL;
}

int WinMain(HINSTANCE instance, HINSTANCE previous, wchar_t *arg, int show)
{
    (void)instance;
    (void)previous;
    (void)arg;
    (void)show;
    mutex = CreateMutexW(NULL, FALSE, NULL);
    changed = CreateEvent(NULL, FALSE, FALSE, NULL);
    const char *error = mutex && changed ? check() : "synchronization";
    if (error) {
        NKDbgPrintfW(L"LAB MIC FAIL %hs\n", error);
        return 1;
    }
    CloseHandle(changed);
    CloseHandle(mutex);
    NKDbgPrintfW(L"LAB MIC OK\n");
    return 0;
}
