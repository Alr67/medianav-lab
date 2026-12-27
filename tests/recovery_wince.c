/* SPDX-License-Identifier: MIT */
/* Reject selected calls before they reach CE. All successful calls use the real driver. */
#include "win.h"

enum { OPEN = 1, PREPARE = 2, WRITE = 4, UNPREPARE = 8 };
static unsigned failures, skip, attempts, accepted, logs;

static int reject(unsigned call)
{
    if (!(failures & call)) return 0;
    failures &= ~call;
    return 1;
}

static unsigned submit(HWAVEOUT stream, WAVEHDR *h, unsigned size)
{
    ++attempts;
    if (skip) --skip;
    else if (reject(WRITE)) return 1;
    unsigned error = waveOutWrite(stream, h, size);
    if (!error) accepted += h->dwBufferLength;
    return error;
}

#define waveOutOpen(...) (reject(OPEN) ? 1u : waveOutOpen(__VA_ARGS__))
#define waveOutPrepareHeader(...) (reject(PREPARE) ? 1u : waveOutPrepareHeader(__VA_ARGS__))
#define waveOutUnprepareHeader(...) (reject(UNPREPARE) ? 1u : waveOutUnprepareHeader(__VA_ARGS__))
#define waveOutWrite submit
#include "projection-audio.c"

void core_lock(void) {}
void core_unlock(void) {}
void aa_mic_data(const uint8_t *pcm, size_t len) { (void)pcm; (void)len; }
FILE *record_open(const char *name) { (void)name; return NULL; }
void audio_handle(int i, HWAVEOUT stream) { (void)i; (void)stream; }
void plat_log(const char *format, ...) { (void)format; ++logs; }

static short block[2 * 960];

static void send(void)
{
    plat_audio(AA_CH_MEDIA, (const uint8_t *)block, sizeof block);
}

static const char *check(void)
{
    failures = OPEN;
    send();
    if (failures || attempts) return "open";
    failures = PREPARE;
    send();
    if (failures || attempts) return "prepare";
    failures = WRITE;
    skip = 1;
    send();
    if (failures || attempts != 2 || accepted != 16384) return "reserve";

    /* Finish the partial prefill, then reject the packet and its first cleanup. */
    failures = WRITE | UNPREPARE;
    skip = 2;
    send();
    if (failures || accepted != 38400 || attempts != 5 || logs < 5) return "write";
    if (!audio_session_end()) return "cleanup";
    Sleep(200);

    /* Cross the 32-slot ring twice. Retry the packet rejected on the first recycle. */
    for (unsigned n = 1; n <= 70; ++n) {
        for (unsigned i = 0; i < 960; ++i) {
            block[2 * i] = n * 256;
            block[2 * i + 1] = -block[2 * i];
        }
        if (n == 2) failures = UNPREPARE;
        unsigned before = accepted, armed = failures;
        send();
        if (armed && !failures) {
            if (accepted != before) return "recycle";
            send();
        }
        if (accepted != before + sizeof block + (n == 1 ? 38400 : 0)) return "packet";
        Sleep(19);
    }
    Sleep(500);
    return failures || !audio_session_end() ? "finish" : NULL;
}

int WinMain(HINSTANCE instance, HINSTANCE previous, wchar_t *arg, int show)
{
    (void)instance;
    (void)previous;
    (void)arg;
    (void)show;
    const char *failure = check();
    if (failure) {
        NKDbgPrintfW(L"LAB RECOVERY FAIL %hs\n", failure);
        return 1;
    }
    NKDbgPrintfW(L"LAB RECOVERY OK\n");
    return 0;
}
