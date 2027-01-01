/* SPDX-License-Identifier: MIT */
/* Test helper on a virtual stick. None of these entry points ships in a kit. */
#include "protocol.h"
#include "partner.h"

IMPORT BOOL GetExitCodeProcess(HANDLE, DWORD *);

static BOOL start(LPCTSTR path, LPCTSTR args, Process *process)
{
    if (!CreateProcessW(path, args, NULL, NULL, FALSE, 0, NULL, NULL, NULL, process)) {
        NKDbgPrintfW(L"MN check launch failed %u\n", (unsigned)GetLastError());
        return FALSE;
    }
    CloseHandle(process->thread);
    return TRUE;
}

static BOOL wait_exit(Process *process, DWORD expected)
{
    DWORD code;
    BOOL ok = !WaitForSingleObject(process->process, 45000) &&
              GetExitCodeProcess(process->process, &code) && code == expected;
    CloseHandle(process->process);
    if (!ok)
        NKDbgPrintfW(L"MN check status failed\n");
    return ok;
}

#define UPDATE L"\\MD\\Update.exe"
#define RESTORE L"\\MD\\RestoreLG.exe"

int WinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *command, int show)
{
    (void)instance; (void)previous; (void)show;
    Process launcher, other;
    if (!command || !*command) {
        BYTE value;
        DWORD length;
        HANDLE f = CreateFileW(L"\\MD\\ZCase.lab", GENERIC_READ, 1, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE || !ReadFile(f, &value, 1, &length, NULL) || length != 1)
            return 1;
        CloseHandle(f);
        if (value == 'x') {
            /* No running LG and no service helper on the damaged-disk fixtures. */
            if (!start(UPDATE, NULL, &launcher) || !wait_exit(&launcher, 1) ||
                !start(RESTORE, NULL, &other) || !wait_exit(&other, 1))
                return 1;
            NKDbgPrintfW(L"MN check inspected\n");
            return 0;
        }
        /* Detach the stick during stock startup. Only the two test helpers are
           copied. The actual programs run from the reinserted virtual stick. */
        WCHAR arg[] = {value, 0};
        return !CopyFileW(L"\\MD\\probe.exe", L"\\Temp\\probe.exe", TRUE) ||
               !CopyFileW(L"\\MD\\Check.exe", L"\\Temp\\Check.exe", TRUE) ||
               !start(L"\\Temp\\Check.exe", arg, &other);
    }
    WCHAR mode = command[0];
    NKDbgPrintfW(L"MN check copied\n");
    Sleep(2000);
    if (!start(L"\\Temp\\probe.exe", NULL, &other))
        return 1;
    CloseHandle(other.process);
    for (unsigned i = 0; i < 300; i++) {
        HWND app = FindWindowW(L"AppMain", NULL);
        if (!app || !IsWindowVisible(app)) {
            Sleep(100);
            continue;
        }
        NKDbgPrintfW(L"MN check stock\n");
        Sleep(5000);
        if (mode == 'c')
            return 0;
        for (i = 0; i < 150 && GetFileAttributesW(UPDATE) == (DWORD)-1; i++)
            Sleep(100);
        if (mode == 'w') {
            /* Keep a stand-alone check in progress while Update tries to scan. */
            if (!start(RESTORE, NULL, &other))
                return 1;
            Sleep(750);
            if (!start(UPDATE, NULL, &launcher) || !wait_exit(&launcher, 1) || !wait_exit(&other, 1))
                return 1;
            NKDbgPrintfW(L"MN check scan excluded\n");
            return 0;
        }
        if (mode == 'a' || mode == 'u' || mode == 'f') {
            Session *s = NULL;
            if (mode != 'a') {
                s = map_session(FALSE);
                if (!s)
                    return 1;
                memcpy(s->build, partner, sizeof partner);
                InterlockedExchange(&s->phase, LIVE);
            }
            if (!start(RESTORE, NULL, &other))
                return 1;
            if (mode == 'f') {
                /* An acknowledged stop must still fail with a bad LG file. */
                for (i = 0; i < 500 && s->phase == LIVE; ++i)
                    Sleep(10);
                if (s->phase != STOPPING)
                    return 1;
                InterlockedExchange(&s->phase, STOPPED);
                NKDbgPrintfW(L"MN check simulated exit\n");
            }
            if (!wait_exit(&other, 1))
                return 1;
            NKDbgPrintfW(L"MN check restore failed\n");
            return 0;
        }
        if (!start(UPDATE, NULL, &launcher))
            return 1;
        if (mode == 'b')
            NKDbgPrintfW(L"MN check process created\n");
        if (mode == 'e') {
            Session *s = NULL;
            for (i = 0; i < 500; ++i) {
                if (!s)
                    s = map_session(TRUE);
                if (s && s->phase == STARTING)
                    break;
                Sleep(10);
            }
            if (i == 500 || !start(RESTORE, NULL, &other) || !wait_exit(&other, 0) ||
                !wait_exit(&launcher, 1))
                return 1;
            NKDbgPrintfW(L"MN check cancelled startup\n");
            return 0;
        }
        if (mode == 'p' || mode == 'v') {
            for (i = 0; i < 150 && !FindWindowW(NULL, L"Media Nav 9.1.3"); i++)
                Sleep(100);
            if (i == 150)
                return 1;
            if (mode == 'v') {
                Session *s = map_session(TRUE);
                if (!s)
                    return 1;
                for (i = 0; i < 1500 && s->phase == PROMPT; ++i)
                    Sleep(10);
                if (s->phase != CHECKING)
                    return 1;
            }
            if (!start(RESTORE, NULL, &other) || !wait_exit(&other, 0))
                return 1;
            NKDbgPrintfW(L"MN check cancelled prompt\n");
            return 0;
        }
        if (mode == 'i' || mode == 't') {
            if (!wait_exit(&launcher, mode == 't'))
                return 1;
            NKDbgPrintfW(L"MN check retry\n");
            return !start(UPDATE, NULL, &launcher) || !wait_exit(&launcher, mode == 't');
        }
        for (i = 0; i < 250 && !FindWindowW(PREVIEW_CLASS, NULL); i++)
            if (!WaitForSingleObject(launcher.process, 100))
                return 0;
        if (i == 250)
            return 1;
        if (mode == 'o') {
            for (i = 0; i < 300 && !camera_visible(); ++i)
                Sleep(50);
            if (i == 300)
                return 1;
        } else {
            Sleep(1500);
        }
        if (mode == 'g' || mode == 'o') {
            if (!TerminateProcess(launcher.process, 1) || WaitForSingleObject(launcher.process, 2000))
                return 1;
            NKDbgPrintfW(L"MN check guard stopped\n");
        } else if (mode == 'l') {
            Session *s = map_session(TRUE);
            if (!s || !wait_exit(&launcher, 1) || s->phase != STOPPING)
                return 1;
            NKDbgPrintfW(L"MN check late stop unconfirmed\n");
        } else if (mode == 'z') {
            Session *s = map_session(TRUE);
            Process second;
            if (!s || s->phase != LIVE || !start(RESTORE, NULL, &other))
                return 1;
            for (i = 0; i < 5000 && s->phase != STOPPED; ++i)
                Sleep(1);
            if (s->phase != STOPPED || WaitForSingleObject(other.process, 0) != WAIT_TIMEOUT ||
                !start(RESTORE, NULL, &second) || !wait_exit(&second, 1) || !wait_exit(&other, 0))
                return 1;
            NKDbgPrintfW(L"MN check restore returned\n");
        } else if (mode == 'r' || mode == 'm') {
            if (!start(RESTORE, NULL, &other) || !wait_exit(&other, mode == 'm'))
                return 1;
            NKDbgPrintfW(L"MN check restore returned\n");
        } else if (mode == 'd') {
            if (!start(UPDATE, NULL, &other) || !wait_exit(&other, 1))
                return 1;
            NKDbgPrintfW(L"MN check second refused\n");
        } else if (mode == 's') {
            if (!start(UPDATE, L"view.ffffffff", &other) || !wait_exit(&other, 1))
                return 1;
            NKDbgPrintfW(L"MN check stale view refused\n");
        }
        return 0;
    }
    return 1;
}
