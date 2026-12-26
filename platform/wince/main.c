/* SPDX-License-Identifier: MIT */
#include <stddef.h>

#include "lab.h"

/* The WinCE MIPS ABI declarations for the coredll imports used here. */
typedef void *Handle;
typedef long (*WindowProc)(Handle, unsigned, unsigned, long);

typedef struct {
    unsigned style;
    WindowProc proc;
    int class_extra, window_extra;
    Handle instance, icon, cursor, background;
    const wchar_t *menu_name, *class_name;
} WindowClass;

typedef struct {
    Handle window;
    unsigned message, wparam;
    long lparam;
    unsigned time;
    long x, y;
} Message;

typedef struct {
    Handle dc;
    int erase;
    long left, top, right, bottom;
    int restore, update;
    unsigned char reserved[32];
} Paint;

typedef struct {
    unsigned size;
    long width, height;
    unsigned short planes, bit_count;
    unsigned compression, image_size;
    long x_pixels_per_meter, y_pixels_per_meter;
    unsigned colors_used, colors_important;
    unsigned masks[3];
} BitmapInfo;

_Static_assert(sizeof(WindowClass) == 40, "WinCE window class layout");
_Static_assert(sizeof(Message) == 28, "WinCE message layout");
_Static_assert(offsetof(BitmapInfo, masks) == 40, "WinCE DIB masks offset");
_Static_assert(sizeof(wchar_t) == 2, "WinCE wide characters");

#define IMPORT __declspec(dllimport)
IMPORT unsigned short RegisterClassW(const WindowClass *);
IMPORT Handle CreateWindowExW(unsigned, const wchar_t *, const wchar_t *,
                              unsigned, int, int, int, int, Handle, Handle,
                              Handle, void *);
IMPORT int DestroyWindow(Handle);
IMPORT long DefWindowProcW(Handle, unsigned, unsigned, long);
IMPORT int GetMessageW(Message *, Handle, unsigned, unsigned);
IMPORT long DispatchMessageW(const Message *);
IMPORT void PostQuitMessage(int);
IMPORT Handle BeginPaint(Handle, Paint *);
IMPORT int EndPaint(Handle, const Paint *);
IMPORT int InvalidateRect(Handle, const void *, int);
IMPORT Handle CreateCompatibleDC(Handle);
IMPORT Handle CreateDIBSection(Handle, const BitmapInfo *, unsigned, void **,
                               Handle, unsigned);
IMPORT Handle SelectObject(Handle, Handle);
IMPORT int DeleteObject(Handle);
IMPORT int DeleteDC(Handle);
IMPORT int BitBlt(Handle, int, int, int, int, Handle, int, int, unsigned);

enum {
    WIDTH = 800, HEIGHT = 480,
    BI_BITFIELDS = 3, DIB_RGB_COLORS = 0, SRCCOPY = 0x00cc0020,
    WM_DESTROY = 0x0002, WM_PAINT = 0x000f, WM_CLOSE = 0x0010,
    WM_ERASEBKGND = 0x0014, WM_KEYDOWN = 0x0100, WM_LBUTTONDOWN = 0x0201,
    VK_ESCAPE = 0x1b
};

static Handle window, memory_dc;
static unsigned short *pixels;

static long window_proc(Handle hwnd, unsigned message, unsigned wparam, long lparam)
{
    switch (message) {
    case WM_PAINT: {
        Paint paint;
        Handle dc = BeginPaint(hwnd, &paint);
        if (dc) {
            BitBlt(dc, 0, 0, WIDTH, HEIGHT, memory_dc, 0, 0, SRCCOPY);
            EndPaint(hwnd, &paint);
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN: {
        int x = (short)(unsigned long)lparam;
        int y = (short)((unsigned long)lparam >> 16);
        if ((unsigned)x < WIDTH && (unsigned)y < HEIGHT) {
            if (lab_tap(x, y)) {
                DestroyWindow(hwnd);
                return 0;
            }
            lab_draw(pixels);
            InvalidateRect(hwnd, NULL, 0);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wparam != VK_ESCAPE)
            break;
        /* Fall through to the normal close path. */
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        window = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

int WinMain(Handle instance, Handle previous, wchar_t *command, int show)
{
    static const wchar_t name[] = L"MediaNav Lab";
    static const BitmapInfo info = {
        .size = 40, .width = WIDTH, .height = -HEIGHT,
        .planes = 1, .bit_count = 16, .compression = BI_BITFIELDS,
        .masks = {0xf800, 0x07e0, 0x001f},
    };
    WindowClass klass = { .proc = window_proc, .instance = instance, .class_name = name };
    void *bits = NULL;
    Handle dib = NULL, previous_bitmap = NULL;
    Message msg;
    int status = 1;

    (void)previous;
    (void)command;
    (void)show;
    memory_dc = CreateCompatibleDC(NULL);
    if (!memory_dc)
        return status;
    dib = CreateDIBSection(memory_dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dib || !bits)
        goto cleanup;
    previous_bitmap = SelectObject(memory_dc, dib);
    if (!previous_bitmap)
        goto cleanup;
    pixels = bits;
    lab_reset();
    lab_draw(pixels);

    if (!RegisterClassW(&klass))
        goto cleanup;
    window = CreateWindowExW(0, name, name, 0x90000000u /* WS_VISIBLE | WS_POPUP */,
                             0, 0, WIDTH, HEIGHT, NULL, NULL, instance, NULL);
    if (!window)
        goto cleanup;
    while ((status = GetMessageW(&msg, NULL, 0, 0)) > 0)
        DispatchMessageW(&msg);
    if (window)
        DestroyWindow(window);

cleanup:
    if (previous_bitmap)
        SelectObject(memory_dc, previous_bitmap);
    DeleteDC(memory_dc);
    if (dib)
        DeleteObject(dib);
    return status < 0 ? 1 : status;
}
