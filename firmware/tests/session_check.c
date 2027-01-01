/* SPDX-License-Identifier: MIT */
/* Drive the CE protocol across clock wrap and an intervening phase change. */
#include <assert.h>
#include <stdio.h>
#include <windows.h>

typedef uint8_t BYTE;
typedef HANDLE HWND, HINSTANCE;
enum { FALSE, TRUE, PAGE_READWRITE = 4, FILE_MAP_WRITE = 2 };
void SetLastError(DWORD);
void Sleep(DWORD);
HANDLE CreateFileMappingW(HANDLE, void *, DWORD, DWORD, DWORD, LPCTSTR);
LPVOID MapViewOfFile(HANDLE, DWORD, DWORD, DWORD, DWORD);
#include "protocol.h"

static DWORD clock_ms, error;
static LONG race;
static Session state;
static int exists;

DWORD GetTickCount(void) { return clock_ms; }
DWORD GetLastError(void) { return error; }
void SetLastError(DWORD value) { error = value; }

HANDLE CreateFileMappingW(HANDLE file, void *security, DWORD mode, DWORD high, DWORD size, LPCTSTR name)
{
    assert(file == INVALID_HANDLE_VALUE && !security && mode == PAGE_READWRITE && !high && name);
    assert(!error && (!size || size == sizeof state));
    if (exists)
        error = ERROR_ALREADY_EXISTS;
    return exists || size ? &state : NULL;
}

LPVOID MapViewOfFile(HANDLE mapping, DWORD mode, DWORD high, DWORD low, DWORD size)
{
    assert(mapping == &state && mode == FILE_MAP_WRITE && !high && !low && size == sizeof state);
    return mapping;
}

LONG InterlockedCompareExchange(volatile LONG *word, LONG replacement, LONG expected)
{
    if (race) {
        *word = race;
        race = 0;
    }
    LONG observed = *word;
    if (observed == expected)
        *word = replacement;
    return observed;
}

static void boundary(LONG phase, DWORD deadline)
{
    clock_ms = deadline - 1;
    assert(!expired(&state, phase));
    clock_ms++;
    assert(expired(&state, phase));
}

int main(void)
{
    error = ERROR_ALREADY_EXISTS;
    assert(!map_session(TRUE) && map_session(FALSE) == &state);
    exists = 1;
    assert(map_session(TRUE) == &state && !map_session(FALSE));

    for (DWORD offset = 0; offset <= 30000; ++offset) {
        state.started = UINT32_MAX - offset;
        state.approved = state.started + 14000;
        boundary(STARTING, state.started + 8000);
        boundary(PROMPT, state.started + 15000);
        boundary(CHECKING, state.approved + 8000);
        boundary(OPENING, state.approved + 8000);
        state.paint = (LONG)(state.started + 22000);
        boundary(LIVE, state.started + 25000);
        state.paint = (LONG)(state.started + 29999);
        boundary(LIVE, state.started + 30000);
    }
    for (LONG phase = STARTING; phase <= STOPPING; ++phase) {
        state.phase = phase;
        race = phase + 1;
        assert(cancel(&state) && state.phase == STOPPING);
        race = 0;
        state.phase = phase;
        assert(cancel(&state) && cancel(&state) && state.phase == STOPPING);
    }
    state.phase = LIVE;
    race = STOPPED;
    assert(!cancel(&state) && state.phase == STOPPED);
    state.phase = 0;
    assert(!cancel(&state) && !state.phase);
    puts("session: mapping ownership, 30001 clock positions and stop races OK");
    return 0;
}
