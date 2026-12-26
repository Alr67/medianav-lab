/* SPDX-License-Identifier: MIT */
/* Send distinct square waves to the primary CE playback device. */
#include "include/windows.h"

static short samples[48000];

static int play(unsigned rate)
{
    unsigned channels = rate <= 16000 ? 1 : 2;
    unsigned frames = rate / 2;
    WAVEFORMATEX format = {1, channels, rate, rate * channels * 2, channels * 2, 16, 0};
    WAVEHDR h = {.lpData = (char *)samples, .dwBufferLength = frames * channels * 2};
    HWAVEOUT dev;
    unsigned elapsed = 0;
    unsigned queued_ms = 2048 * 1000 / rate;

    for (unsigned i = 0; i < frames; i++) {
        samples[i * channels] = (i * 2000 / rate) & 1 ? -8192 : 8192;
        if (channels == 2) {
            samples[i * 2 + 1] = (i * 1000 / rate) & 1 ? -4096 : 4096;
        }
    }
    unsigned error = waveOutOpen(&dev, 0, &format, 0, 0, 0);
    if (!error) {
        error = waveOutPrepareHeader(dev, &h, sizeof(h));
        if (!error) {
            unsigned start = GetTickCount();
            error = waveOutWrite(dev, &h, sizeof(h));
            while (!error && !(h.dwFlags & WHDR_DONE) && GetTickCount() - start < 5000) {
                Sleep(10);
            }
            elapsed = GetTickCount() - start;
            if (!(h.dwFlags & WHDR_DONE)) {
                error = 1;
                waveOutReset(dev);
            } else {
                /* CE signals completion while two DMA buffers can still be queued. */
                Sleep(queued_ms + 90);
            }
            error |= waveOutUnprepareHeader(dev, &h, sizeof(h));
        }
        error |= waveOutClose(dev);
    }
    if (error || elapsed < 450 - queued_ms || elapsed > 1000) {
        NKDbgPrintfW(L"LAB AUDIO FAIL rate %u error %u elapsed %u\n", rate, error, elapsed);
        return 1;
    }
    return 0;
}

int WinMain(HINSTANCE instance, HINSTANCE previous, wchar_t *arg, int show)
{
    static const unsigned rates[] = {48000, 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100};
    (void)instance;
    (void)previous;
    (void)arg;
    (void)show;
    for (unsigned i = 0; i < sizeof(rates) / sizeof(*rates); i++) {
        if (play(rates[i])) {
            return 1;
        }
    }
    NKDbgPrintfW(L"LAB AUDIO OK\n");
    return 0;
}
