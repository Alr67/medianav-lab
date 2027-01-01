/* SPDX-License-Identifier: MIT */
#include <windows.h>

int WinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *command, int show)
{
    (void)instance; (void)previous; (void)command; (void)show;
#ifdef EXIT_EARLY
    NKDbgPrintfW(L"MN test early exit\n");
    return 0;
#else
    NKDbgPrintfW(L"MN test no heartbeat\n");
    Sleep(INFINITE);
    return 1;
#endif
}
