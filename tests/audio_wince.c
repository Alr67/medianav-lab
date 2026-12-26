/* SPDX-License-Identifier: MIT */
/* Send distinct square waves to the primary CE playback device. */
#include <stddef.h>

typedef void *Handle;
typedef struct {
    unsigned short tag, channels;
    unsigned rate, bytes_per_sec;
    unsigned short align, bits, extra;
} Format;
typedef struct {
    void *data;
    unsigned length, recorded, user;
    volatile unsigned flags;
    unsigned loops;
    void *next;
    unsigned reserved;
} Header;

#define IMPORT __declspec(dllimport)
#define WHDR_DONE 1
IMPORT unsigned waveOutOpen(Handle *, unsigned, Format *, unsigned, unsigned, unsigned);
IMPORT unsigned waveOutPrepareHeader(Handle, Header *, unsigned);
IMPORT unsigned waveOutWrite(Handle, Header *, unsigned);
IMPORT unsigned waveOutUnprepareHeader(Handle, Header *, unsigned);
IMPORT unsigned waveOutReset(Handle);
IMPORT unsigned waveOutClose(Handle);
IMPORT void NKDbgPrintfW(const wchar_t *, ...);
IMPORT void Sleep(unsigned);
IMPORT unsigned GetTickCount(void);

static short samples[24000][2];

int WinMain(Handle instance, Handle previous, wchar_t *arg, int show)
{
    Format format = {1, 2, 48000, 192000, 4, 16, 0};
    Header h = {.data = samples, .length = sizeof(samples)};
    Handle dev;
    unsigned elapsed = 0;
    (void)instance;
    (void)previous;
    (void)arg;
    (void)show;

    for (unsigned i = 0; i < 24000; i++) {
        samples[i][0] = i % 48 < 24 ? 8192 : -8192;
        samples[i][1] = i % 96 < 48 ? 4096 : -4096;
    }
    unsigned error = waveOutOpen(&dev, 0, &format, 0, 0, 0);
    if (!error) {
        error = waveOutPrepareHeader(dev, &h, sizeof(h));
        if (!error) {
            unsigned start = GetTickCount();
            error = waveOutWrite(dev, &h, sizeof(h));
            while (!error && !(h.flags & WHDR_DONE) && GetTickCount() - start < 5000) {
                Sleep(10);
            }
            elapsed = GetTickCount() - start;
            if (!(h.flags & WHDR_DONE)) {
                error = 1;
                waveOutReset(dev);
            } else {
                /* CE signals completion while two DMA buffers can still be queued. */
                Sleep(130);
            }
            error |= waveOutUnprepareHeader(dev, &h, sizeof(h));
        }
        error |= waveOutClose(dev);
    }
    if (error || elapsed < 350 || elapsed > 1000) {
        NKDbgPrintfW(L"LAB AUDIO FAIL error %u elapsed %u\n", error, elapsed);
        return 1;
    }
    NKDbgPrintfW(L"LAB AUDIO OK\n");
    return 0;
}
