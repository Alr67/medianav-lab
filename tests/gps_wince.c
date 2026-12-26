/* SPDX-License-Identifier: MIT */
#include <windows.h>
#include "gps.h"

static int read_fixes(void)
{
    LabPosition fix;
    DWORD start = GetTickCount(), last = 0;
    int received = 0, utc = 0;
    if (!gps_open())
        return 1;
    while (GetTickCount() - start < 5000) {
        DWORD before = GetTickCount();
        int ready = gps_read(&fix);
        DWORD now = GetTickCount();
        if (ready < 0 || now - before >= 100)
            return 2;
        if (ready) {
            if (fix.latitude != 488584 || fix.longitude != 22945 ||
                fix.satellites != 8 || fix.altitude != 35)
                return 3;
            if (received && (fix.utc != (utc + 1) % 86400 ||
                             now - last < 900 || now - last > 1100))
                return 4;
            utc = fix.utc;
            last = now;
            if (++received == 3)
                return 0;
        }
        Sleep(25);
    }
    return 5;
}

int WinMain(HANDLE instance, HANDLE previous, WCHAR *command, int show)
{
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass)
            Sleep(1500); /* A complete transmission occurs while COM4 is closed. */
        int result = read_fixes();
        gps_close();
        if (result) {
            NKDbgPrintfW(L"LAB GPS FAIL pass %d check %d\n", pass, result);
            return result;
        }
    }
    NKDbgPrintfW(L"LAB GPS OK\n");
    return 0;
}
