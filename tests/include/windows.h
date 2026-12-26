/* SPDX-License-Identifier: MIT */
/* CE 6 MIPS ABI for the waveOut probe and Android Auto audio module. */
#pragma once
#include <stddef.h>

typedef unsigned short WORD;
typedef unsigned long DWORD, DWORD_PTR;
typedef long LONG;
typedef void *HANDLE, *HINSTANCE, *HWAVEIN, *HWAVEOUT, *HWND, *HDC, *LPVOID;
typedef char *LPSTR;
#define WINAPI
#define FALSE 0
#define INFINITE 0xffffffffUL
#define WAVE_FORMAT_PCM 1
#define WHDR_DONE 1
#define WHDR_PREPARED 2
#define CALLBACK_NULL 0
#define CALLBACK_EVENT 0x50000
#define MMSYSERR_NOERROR 0

typedef struct {
    WORD wFormatTag, nChannels;
    DWORD nSamplesPerSec, nAvgBytesPerSec;
    WORD nBlockAlign, wBitsPerSample, cbSize;
} WAVEFORMATEX;
typedef struct {
    LPSTR lpData;
    DWORD dwBufferLength, dwBytesRecorded;
    DWORD_PTR dwUser;
    volatile DWORD dwFlags;
    DWORD dwLoops;
    void *lpNext;
    DWORD_PTR reserved;
} WAVEHDR;

_Static_assert(offsetof(WAVEFORMATEX, cbSize) == 16, "PCM format layout");
_Static_assert(sizeof(WAVEHDR) == 32, "CE wave header layout");

#define IMPORT __declspec(dllimport)
IMPORT unsigned waveOutOpen(HWAVEOUT *, unsigned, const WAVEFORMATEX *, DWORD_PTR, DWORD_PTR, DWORD);
IMPORT unsigned waveOutPrepareHeader(HWAVEOUT, WAVEHDR *, unsigned);
IMPORT unsigned waveOutWrite(HWAVEOUT, WAVEHDR *, unsigned);
IMPORT unsigned waveOutUnprepareHeader(HWAVEOUT, WAVEHDR *, unsigned);
IMPORT unsigned waveOutReset(HWAVEOUT);
IMPORT unsigned waveOutClose(HWAVEOUT);
IMPORT unsigned waveInOpen(HWAVEIN *, unsigned, const WAVEFORMATEX *, DWORD_PTR, DWORD_PTR, DWORD);
IMPORT unsigned waveInPrepareHeader(HWAVEIN, WAVEHDR *, unsigned);
IMPORT unsigned waveInAddBuffer(HWAVEIN, WAVEHDR *, unsigned);
IMPORT unsigned waveInStart(HWAVEIN);
IMPORT unsigned waveInReset(HWAVEIN);
IMPORT unsigned waveInUnprepareHeader(HWAVEIN, WAVEHDR *, unsigned);
IMPORT unsigned waveInClose(HWAVEIN);

IMPORT HANDLE CreateMutexW(void *, int, const wchar_t *);
IMPORT int ReleaseMutex(HANDLE);
IMPORT HANDLE CreateThread(void *, DWORD, DWORD (*)(LPVOID), LPVOID, DWORD, DWORD *);
IMPORT HANDLE CreateEventW(void *, int, int, const wchar_t *);
#define CreateEvent CreateEventW
IMPORT int EventModify(HANDLE, DWORD);
#define SetEvent(event) EventModify((event), 3)
IMPORT DWORD WaitForSingleObject(HANDLE, DWORD);
IMPORT int CloseHandle(HANDLE);
IMPORT void NKDbgPrintfW(const wchar_t *, ...);
IMPORT void Sleep(DWORD);
IMPORT DWORD GetTickCount(void);
