/* SPDX-License-Identifier: MIT */
/* Exercise the real CE supervisor with a scripted clock, child and camera. */
#include <assert.h>
#include <stdio.h>
#include <windows.h>

typedef uint8_t BYTE;
typedef HANDLE HWND, HINSTANCE;
enum { FALSE, TRUE };
void SetLastError(DWORD);
HANDLE CreateMutexW(void *, BOOL, LPCTSTR);
#include "permanent/boot.c"

static DWORD elapsed, error, reverse_until, exit_at;
static int live, silent, wrong_owner, hidden, event_exists, terminated, denied, no_signal;
static int process, thread, event, camera, app;

DWORD GetTickCount(void) { return UINT32_MAX - 1000 + elapsed; }
DWORD GetLastError(void) { return error; }
void SetLastError(DWORD value) { error = value; }
void NKDbgPrintfW(const wchar_t *message, ...) { assert(message); }
BOOL CloseHandle(HANDLE h) { assert(h); return TRUE; }
HANDLE CreateMutexW(void *security, BOOL owner, LPCTSTR name)
{
    assert(!security && !owner && name);
    return &app;
}

HANDLE CreateEventW(void *security, int manual, int set, LPCTSTR name)
{
    assert(!security && !manual && !set && name);
    if (event_exists)
        error = ERROR_ALREADY_EXISTS;
    return &event;
}

BOOL CreateProcessW(LPCTSTR path, LPCTSTR args, void *p, void *t, BOOL inherit,
                    DWORD flags, void *env, LPCTSTR dir, void *info, Process *out)
{
    assert(path && !p && !t && !inherit && !flags && !env && !dir && !info && !live);
    assert(args == (path[0] == 'D' ? NULL : lg_command));
    *out = (Process){&process, &thread, 42, 1};
    live = TRUE;
    return TRUE;
}

void select_dashboard(void) { assert(start_lg()); }
HWND FindWindowW(LPCTSTR name, LPCTSTR title)
{
    assert(!title);
    if (name[0] == 'R')
        return &camera;
    return live ? &app : NULL;
}
BOOL IsWindowVisible(HWND w) { return w == &camera ? elapsed < reverse_until : !hidden; }
DWORD GetWindowThreadProcessId(HWND w, DWORD *id)
{
    assert(w == &app);
    *id = wrong_owner ? 43 : 42;
    return 1;
}

DWORD WaitForSingleObject(HANDLE h, DWORD timeout)
{
    if (h == &process)
        return live ? WAIT_TIMEOUT : 0;
    assert(h == &event && timeout == 200 && elapsed < 60000);
    elapsed += timeout;
    if (exit_at && elapsed >= exit_at)
        live = FALSE;
    return silent ? WAIT_TIMEOUT : 0;
}

BOOL TerminateProcess(HANDLE h, DWORD status)
{
    assert(h == &process && live && status == 1);
    terminated++;
    if (!denied && !no_signal)
        live = FALSE;
    return !denied;
}

static void reset(void)
{
    elapsed = reverse_until = exit_at = 0;
    live = silent = wrong_owner = hidden = event_exists = terminated = denied = no_signal = 0;
}

int main(void)
{
    WCHAR command[] = L"manager arguments";
    assert(!WinMain(NULL, NULL, command, 0) && live && lg_command == command);
    assert(WinMain(NULL, NULL, command, 0) == 1);
    reset();
    event_exists = TRUE;
    assert(supervise(L"Dashboard") == FAILED && !live);
    for (int fault = 0; fault < 3; fault++) {
        reset();
        wrong_owner = fault == 0;
        hidden = fault == 1;
        silent = fault == 2;
        assert(supervise(L"Dashboard") == STALLED && terminated && elapsed == 15000);
    }
    for (int fault = 0; fault < 2; fault++) {
        reset();
        silent = TRUE;
        denied = fault == 0;
        no_signal = fault == 1;
        assert(supervise(L"Dashboard") == STOP_UNKNOWN && live && terminated);
    }
    reset();
    reverse_until = 20000;
    assert(supervise(L"Dashboard") == HEALTHY && elapsed >= reverse_until + 3000);
    silent = TRUE;
    reverse_until = elapsed + 19000;
    assert(watch_dashboard() == STALLED && terminated && elapsed >= reverse_until + 7800);
    reset();
    assert(supervise(L"Dashboard") == HEALTHY && elapsed >= 3000);
    silent = TRUE;
    exit_at = elapsed + 8000;
    assert(watch_dashboard() == FAILED && !terminated && !live);
    puts("supervisor: ownership, clock wrap, camera, timeout, exit race and unconfirmed stop OK");
    return 0;
}
