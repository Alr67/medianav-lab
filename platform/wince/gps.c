/* SPDX-License-Identifier: MIT */
#include <windows.h>
#include "gps.h"
#include "stream.h"

static HANDLE port = INVALID_HANDLE_VALUE;
static GpsStream stream;

void gps_close(void)
{
    if (port != INVALID_HANDLE_VALUE) {
        CloseHandle(port);
        port = INVALID_HANDLE_VALUE;
    }
}

int gps_open(void)
{
    DCB state = {.length = sizeof state};
    /* MAXDWORD and zero read totals return immediately with any available bytes. */
    const DWORD timeouts[5] = {0xffffffff, 0, 0, 0, 100};
    DWORD previous, status[3];

    gps_close();
    port = CreateFileW(L"COM4:", GENERIC_READ | GENERIC_WRITE, 0, NULL,
                       OPEN_EXISTING, 0, NULL);
    if (port == INVALID_HANDLE_VALUE || !GetCommState(port, &state))
        goto failed;
    state.baud = 9600;
    state.bits = 8;
    state.parity = state.stop = 0;
    /* The receiver can overrun the UART while the port is closed. */
    if (!SetCommState(port, &state) || !SetCommTimeouts(port, timeouts) ||
        !ClearCommError(port, &previous, status))
        goto failed;
    stream = (GpsStream){0};
    return 1;
failed:
    gps_close();
    return 0;
}

int gps_read(LabPosition *position)
{
    char data[192];
    DWORD count, errors, status[3];
    int updated = 0;
    if (port == INVALID_HANDLE_VALUE || !ReadFile(port, data, sizeof data, &count, NULL) ||
        !ClearCommError(port, &errors, status) || errors || count > sizeof data) {
        gps_close();
        return -1;
    }
    for (DWORD i = 0; i < count; ++i)
        if (gps_byte(&stream, data[i], position))
            updated = 1;
    return updated;
}
