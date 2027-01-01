/* SPDX-License-Identifier: MIT */
/* Freeze the real UI thread after the initial health check. */
#include "window.h"
IMPORT void Sleep(unsigned long);
IMPORT void NKDbgPrintfW(const wchar_t *, ...);

static long freeze(const Message *m)
{
    static int ticks;
    if (m->message == WM_TIMER && m->wparam == 4 && ++ticks == 65) {
        NKDbgPrintfW(L"MN test frozen UI\n");
        Sleep(0xffffffffUL);
    }
    return DispatchMessageW(m);
}

#define DispatchMessageW freeze
#include "main.c"
