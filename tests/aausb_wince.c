/* SPDX-License-Identifier: MIT */
/* Test only. The host starts with an empty QEMU bus and attaches devices on demand. */
#include <windows.h>
#include <string.h>
#include <aausb.h>
#include "ehci.h"

static BOOL request(HANDLE dev, DWORD code, DWORD *input, int expected)
{
    DWORD output = 0, count = 0;
    BOOL ok = DeviceIoControl(dev, code, input, input ? sizeof(*input) : 0,
                              &output, sizeof(output), &count, NULL);
    if (!ok || count != sizeof(output) || (int)output != expected) {
        NKDbgPrintfW(L"LAB AAU ioctl %lu result %ld bytes %lu error %lu\n",
                     code, (LONG)output, count, ok ? 0UL : GetLastError());
        return FALSE;
    }
    return TRUE;
}

static BOOL exchange(HANDLE dev)
{
    BYTE sent[513], received[513];
    DWORD count = 0, timeout = 50;
    if (!request(dev, IOCTL_AAU_CONNECT, &timeout, EHCI_NODEV)) {
        return FALSE;
    }

    NKDbgPrintfW(L"LAB AAU attach peer\n");
    timeout = 5000;
    if (!request(dev, IOCTL_AAU_CONNECT, &timeout, EHCI_OK)) {
        return FALSE;
    }
    for (unsigned i = 0; i < sizeof(sent); ++i) {
        sent[i] = (BYTE)(i * 37 + (i >> 8) * 19 + 3);
    }
    if (!WriteFile(dev, sent, sizeof(sent), &count, NULL) || count != sizeof(sent)) {
        return FALSE;
    }
    memset(received, 0x5c, sizeof(received));
    count = 0;
    if (!ReadFile(dev, received, sizeof(received), &count, NULL) ||
        count != sizeof(sent) || memcmp(sent, received, count)) {
        return FALSE;
    }

    /* The host waits until the empty peer has received the second read. */
    NKDbgPrintfW(L"LAB AAU echo verified\n");
    count = 0;
    return !ReadFile(dev, received, sizeof(received), &count, NULL) &&
           GetLastError() == ERROR_DEVICE_NOT_CONNECTED && !count;
}

static BOOL handback(void)
{
    static const char expected[] = "LAB-USB\n";
    BYTE data[sizeof(expected)];
    DWORD count = 0;

    NKDbgPrintfW(L"LAB AAU attach stick\n");
    for (unsigned i = 0; i < 100; ++i) {
        HANDLE file = CreateFileW(L"\\MD\\HANDOFF.TXT", GENERIC_READ, 1, NULL,
                                  OPEN_EXISTING, 0, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            BOOL ok = ReadFile(file, data, sizeof(data), &count, NULL);
            return CloseHandle(file) && ok && count == sizeof(expected) - 1 &&
                   !memcmp(data, expected, count);
        }
        Sleep(100);
    }
    return FALSE;
}

static BOOL test_driver(void)
{
    HANDLE registration = RegisterDevice(L"AAU", 1, AAU_DLL, 0);
    BOOL ok = FALSE;
    if (!registration) {
        NKDbgPrintfW(L"LAB AAU registration error %lu\n", GetLastError());
        return FALSE;
    }
    HANDLE dev = CreateFileW(L"AAU1:", GENERIC_READ | GENERIC_WRITE, 0,
                             NULL, OPEN_EXISTING, 0, NULL);
    if (dev != INVALID_HANDLE_VALUE) {
        if (request(dev, IOCTL_AAU_START, NULL, EHCI_OK)) {
            ok = exchange(dev);
            ok = request(dev, IOCTL_AAU_STOP, NULL, EHCI_OK) && ok;
        }
        ok = CloseHandle(dev) && ok;
    }
    return DeregisterDevice(registration) && ok;
}

int WinMain(HANDLE instance, HANDLE previous, wchar_t *command, int show)
{
    static const wchar_t dir[] = L"\\Temp\\aa";
    BOOL ok = FALSE;
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;

    if (CreateDirectoryW(dir, NULL)) {
        if (CopyFileW(L"\\Storage Card\\System\\aausb.dll", AAU_DLL, TRUE)) {
            Sleep(AAU_SETTLE_MS);
            ok = test_driver();
            ok = DeleteFileW(AAU_DLL) && ok;
        }
        ok = RemoveDirectoryW(dir) && ok;
    }
    if (!ok || !handback()) {
        NKDbgPrintfW(L"LAB AAU FAIL\n");
        return 1;
    }
    NKDbgPrintfW(L"LAB AAU OK\n");
    return 0;
}
