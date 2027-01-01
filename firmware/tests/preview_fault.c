/* SPDX-License-Identifier: MIT */
/* Test-only injection around the production callbacks. No switch in a shipped tool. */
#include "protocol.h"
#include "window.h"
#include "view.h"

#ifdef FAULT_MidGuard
static BOOL launch_and_exit(LPCTSTR path, LPCTSTR command, Process *out)
{
    if (!CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, NULL, out))
        return FALSE;
    NKDbgPrintfW(L"MN test early guard exit\n");
    TerminateProcess((HANDLE)0x42, 1);
    NKDbgPrintfW(L"MN test exit failed\n");
    return FALSE;
}
#define CreateProcessW(path, cmd, a, b, c, d, e, f, g, out) launch_and_exit(path, cmd, out)
#endif

#ifdef FAULT_StopFailure
static BOOL miss_once(HANDLE target, DWORD code)
{
    static int calls;
    if (++calls == 1) {
        NKDbgPrintfW(L"MN test termination failure\n");
        return FALSE;
    }
    return TerminateProcess(target, code);
}
#define TerminateProcess miss_once
#endif

#if defined(FAULT_Busy) || defined(FAULT_MissingCamera)
#define FAULT_Denied
#endif

#if defined(FAULT_Denied) || defined(FAULT_Unsignalled) || defined(FAULT_BlockedLG) || \
    defined(FAULT_MissingLG) || defined(FAULT_LateProbe) || defined(FAULT_LateExit) || defined(FAULT_LateFocus)
static BOOL ignore_stop(HANDLE target, DWORD code)
{
    (void)code;
#ifdef FAULT_Unsignalled
    BOOL result = TRUE;
#else
    BOOL result = FALSE;
#endif
    NKDbgPrintfW(L"MN test no exit self=%d result=%d\n", target == (HANDLE)0x42, result);
    return result;
}
#define TerminateProcess ignore_stop
#define FAULT_Hung
#endif

#ifdef FAULT_Denied
static BOOL observe_focus(HWND app)
{
    HWND front = GetForegroundWindow();
    if (!front || camera_visible() || (front != FindWindowW(PREVIEW_CLASS, NULL) &&
                                       front != FindWindowW(L"RVC WND", NULL)))
        NKDbgPrintfW(L"MN test unsafe focus\n");
    return SetForegroundWindow(app);
}
#define SetForegroundWindow observe_focus
#endif

#ifdef FAULT_Busy
/* A short reverse has ended before fallback starts. Model a service taking
   the foreground temporarily using an unrelated window in the LG guest. */
static HWND busy_front(void)
{
    static DWORD started;
    static BOOL released;
    if (!started) {
        NKDbgPrintfW(L"MN test occupied foreground\n");
        started = GetTickCount();
    }
    if (GetTickCount() - started < 2000)
        return FindWindowW(L"MGRMCM", NULL);
    if (!released) {
        released = TRUE;
        NKDbgPrintfW(L"MN test released foreground\n");
    }
    return GetForegroundWindow();
}
#define GetForegroundWindow busy_front
#endif

#ifdef FAULT_MissingCamera
static HWND lose_camera(LPCTSTR name, LPCTSTR title)
{
    if (name && name[0] == L'R' && name[1] == L'V' && name[2] == L'C') {
        NKDbgPrintfW(L"MN test unknown camera\n");
        return NULL;
    }
    return FindWindowW(name, title);
}
#define FindWindowW lose_camera
#endif

#ifdef FAULT_MissingLG
static DWORD lose_lg(HANDLE process, WCHAR *path, DWORD length)
{
    static int checks;
    if (process && ++checks > 1) {
        NKDbgPrintfW(L"MN test lost LG identity\n");
        return 0;
    }
    return GetModuleFileNameW(process, path, length);
}
#define GetModuleFileNameW lose_lg
#endif

#if defined(FAULT_BlockedLG) || defined(FAULT_LateFocus)
static BOOL block_focus(HWND app)
{
#ifdef FAULT_LateFocus
    Sleep(2000);
    NKDbgPrintfW(L"MN test delayed focus\n");
    return SetForegroundWindow(app);
#else
    (void)app;
    NKDbgPrintfW(L"MN test blocked focus\n");
    Sleep(INFINITE);
    return FALSE;
#endif
}
#define SetForegroundWindow block_focus
#endif

#ifdef FAULT_LateProbe
static long delay_response(HWND app, unsigned msg, unsigned wp, long lp)
{
    long result = SendMessageW(app, msg, wp, lp);
    Sleep(2000);
    NKDbgPrintfW(L"MN test late LG reply\n");
    return result;
}
#define SendMessageW delay_response
#endif

#include "setup.c"

#ifdef FAULT_Slow
#define run_view delayed_view
#endif
#ifdef FAULT_NoWatch
#define CreateThread(a,b,c,d,e,f) ((void)watchdog, (HANDLE)0)
#endif
#if defined(FAULT_PaintCancel) || defined(FAULT_RepaintCancel)
/* Only the post-paint check sees this change. The supervisor still sees LG. */
static BOOL reversing;
static BOOL camera_at_paint(void) { return reversing || camera_visible(); }
#define camera_visible camera_at_paint
#endif
#include "session.c"

#if defined(FAULT_PaintCancel) || defined(FAULT_RepaintCancel)
#undef camera_visible
static BOOL interrupt_paint(void)
{
#ifdef FAULT_PaintCancel
    const LONG phase = OPENING;
#else
    const LONG phase = LIVE;
#endif
    if (session->phase != phase)
        return preview_painted();
    LONG last = session->paint;
    reversing = TRUE;
    BOOL accepted = preview_painted();
    reversing = FALSE;
    if (!accepted && session->phase == phase && session->paint == last)
        NKDbgPrintfW(L"MN test camera during paint\n");
    return accepted;
}
#define preview_painted interrupt_paint
#endif

#ifdef FAULT_Slow
#undef run_view
int run_view(HINSTANCE instance, Session *s, HANDLE guard)
{
    NKDbgPrintfW(L"MN test delayed start\n");
    Sleep(14500);
    return delayed_view(instance, s, guard);
}
#endif

#ifdef FAULT_NoAlloc
#define CreateCompatibleDC(dc) (NKDbgPrintfW(L"MN test allocation failure\n"), (Handle)0)
#endif

#ifdef FAULT_NoInput
#define lab_press(x,y) 0
#define lab_move(x,y) 0
#define lab_release(x,y) (NKDbgPrintfW(L"MN test dropped touch\n"), (LabRequest){0})
#endif

#ifdef FAULT_Startup
static BOOL stall_before_commit(void)
{
    NKDbgPrintfW(L"MN test stalled startup\n");
    Sleep(14500);
    return start_view();
}
#define start_view stall_before_commit
#endif

#if defined(FAULT_Hung) || defined(FAULT_Exit) || defined(FAULT_StopFailure)
static BOOL after_first_paint(void)
{
    if (!preview_painted())
        return FALSE;
    Sleep(1000);
#ifdef FAULT_Exit
    NKDbgPrintfW(L"MN test abrupt exit\n");
    TerminateProcess((HANDLE)0x42, 1);
    NKDbgPrintfW(L"MN test exit failed\n");
#else
    NKDbgPrintfW(L"MN test stalled UI\n");
#ifdef FAULT_LateExit
    Sleep(8000);
    return TRUE; /* Resume the event loop so it observes the pending stop. */
#else
    Sleep(INFINITE);
#endif
#endif
    return FALSE;
}
#define preview_painted after_first_paint
#endif

#include "preview.c"
