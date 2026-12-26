/* SPDX-License-Identifier: MIT */
/* Run both CE wave devices in both directions at once. Needs --mic-tone. */
#include "include/windows.h"

/* 500 ms each. CE can cancel up to 96 frames at the end of device 1 playback. */
enum { FRAMES0 = 24000, FRAMES1 = 4000, PADDING1 = 256, STREAMS = 4 };

static short out0[2 * FRAMES0], in0[2 * FRAMES0];
static short out1[FRAMES1 + PADDING1], in1[FRAMES1];

static int square(unsigned i, unsigned period, int level)
{
    return i % period < period / 2 ? level : -level;
}

/* Every input sample since waveInStart, so loss, replay and reorder all fail. */
static int check_input(void)
{
    for (unsigned i = 0; i < FRAMES0; i++) {
        int tag = i / 3072 % 64 * 16;
        int left = tag + square(i, 48, 8192), right = tag + square(i, 96, 4096);
        if (in0[2 * i] != left || in0[2 * i + 1] != right) {
            NKDbgPrintfW(L"LAB DUPLEX FAIL device 0 input frame %u got %d %d want %d %d\n",
                         i, in0[2 * i], in0[2 * i + 1], left, right);
            return 1;
        }
    }
    for (unsigned i = 0; i < FRAMES1; i++) {
        /* CE records the average of the two PSC0 slots. */
        int tag = i / 64 % 64 * 16;
        int want = tag + (square(i, 4, 8192) + square(i, 32, 4096)) / 2;
        if (in1[i] != want) {
            NKDbgPrintfW(L"LAB DUPLEX FAIL device 1 input frame %u got %d want %d\n",
                         i, in1[i], want);
            return 1;
        }
    }
    return 0;
}

int WinMain(HINSTANCE instance, HINSTANCE previous, wchar_t *arg, int show)
{
    (void)instance;
    (void)previous;
    (void)arg;
    (void)show;
    static const WAVEFORMATEX wide = {1, 2, 48000, 192000, 4, 16, 0};
    static const WAVEFORMATEX narrow = {1, 1, 8000, 16000, 2, 16, 0};
    static WAVEHDR h[STREAMS] = {
        {.lpData = (char *)out0, .dwBufferLength = sizeof(out0)},
        {.lpData = (char *)out1, .dwBufferLength = sizeof(out1)},
        {.lpData = (char *)in0, .dwBufferLength = sizeof(in0)},
        {.lpData = (char *)in1, .dwBufferLength = sizeof(in1)},
    };
    HWAVEOUT play0, play1;
    HWAVEIN record0, record1;

    /* The level steps every 1,024 frames, so the host can place every frame. */
    for (unsigned i = 0; i < FRAMES0; i++) {
        int step = i / 1024 * 128;
        out0[2 * i] = square(i, 48, 2048 + step);
        out0[2 * i + 1] = square(i, 96, 1024 + step);
    }
    for (unsigned i = 0; i < FRAMES1; i++) {
        out1[i] = i + 1;
    }

    unsigned error = waveOutOpen(&play0, 0, &wide, 0, 0, 0);
    error |= waveOutOpen(&play1, 1, &narrow, 0, 0, 0);
    error |= waveInOpen(&record0, 0, &wide, 0, 0, 0);
    error |= waveInOpen(&record1, 1, &narrow, 0, 0, 0);
    if (!error) {
        error |= waveOutPrepareHeader(play0, &h[0], sizeof(*h));
        error |= waveOutPrepareHeader(play1, &h[1], sizeof(*h));
        error |= waveInPrepareHeader(record0, &h[2], sizeof(*h));
        error |= waveInPrepareHeader(record1, &h[3], sizeof(*h));
        error |= waveInAddBuffer(record0, &h[2], sizeof(*h));
        error |= waveInAddBuffer(record1, &h[3], sizeof(*h));
    }
    if (error) {
        NKDbgPrintfW(L"LAB DUPLEX FAIL setup %u\n", error);
        return 1;
    }

    unsigned start = GetTickCount(), done[STREAMS] = {0}, pending = STREAMS;
    error |= waveOutWrite(play0, &h[0], sizeof(*h));
    error |= waveInStart(record0);
    error |= waveOutWrite(play1, &h[1], sizeof(*h));
    error |= waveInStart(record1);
    while (!error && pending && GetTickCount() - start < 5000) {
        for (unsigned i = 0; i < STREAMS; i++) {
            if (!done[i] && (h[i].dwFlags & WHDR_DONE)) {
                done[i] = GetTickCount() - start;
                pending--;
            }
        }
        Sleep(1);
    }
    /* WHDR_DONE precedes the last DMA blocks. */
    Sleep(300);
    NKDbgPrintfW(L"LAB duplex done after %u %u %u %u ms\n", done[0], done[1], done[2], done[3]);

    /* Playback may finish early by the DMA queue. Capture cannot. */
    int late = 0;
    for (unsigned i = 0; i < STREAMS; i++) {
        late |= done[i] < (i < 2 ? 440 : 495) || done[i] > 560;
    }
    int short_input = h[2].dwBytesRecorded != sizeof(in0) || h[3].dwBytesRecorded != sizeof(in1);

    error |= waveInReset(record0);
    error |= waveInReset(record1);
    error |= waveInUnprepareHeader(record0, &h[2], sizeof(*h));
    error |= waveInUnprepareHeader(record1, &h[3], sizeof(*h));
    error |= waveOutUnprepareHeader(play0, &h[0], sizeof(*h));
    error |= waveOutUnprepareHeader(play1, &h[1], sizeof(*h));
    error |= waveInClose(record0);
    error |= waveInClose(record1);
    error |= waveOutClose(play0);
    error |= waveOutClose(play1);
    if (error || late || short_input) {
        NKDbgPrintfW(L"LAB DUPLEX FAIL error %u timing %u short input %u\n",
                     error, late, short_input);
        return 1;
    }
    if (check_input()) {
        return 1;
    }
    NKDbgPrintfW(L"LAB DUPLEX OK\n");
    return 0;
}
