/* SPDX-License-Identifier: MIT */
/* Test only. The host starts with an empty QEMU bus and attaches devices on demand. */
#include "accessory_wince.h"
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

static BOOL connect_phone(HANDLE dev)
{
    DWORD timeout = 50;
    if (!request(dev, IOCTL_AAU_CONNECT, &timeout, EHCI_NODEV)) {
        return FALSE;
    }

    NKDbgPrintfW(L"LAB AAU attach peer\n");
    timeout = 5000;
    return request(dev, IOCTL_AAU_CONNECT, &timeout, EHCI_OK);
}

BOOL stop_accessory(HANDLE dev)
{
    return request(dev, IOCTL_AAU_STOP, NULL, EHCI_OK);
}

BOOL wait_for_detach(HANDLE dev)
{
    /* The fixture uses the first EHCI port. Give the host time to remove a silent peer. */
    DWORD address = AAU_PORTSC(0);
    for (unsigned i = 0; i < 100; ++i) {
        DWORD status = 0, count = 0;
        if (!DeviceIoControl(dev, IOCTL_AAU_PEEK, &address, sizeof(address),
                             &status, sizeof(status), &count, NULL) || count != sizeof(status))
            return FALSE;
        if (!(status & 1))
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

BOOL check_stick(void)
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

static BOOL test_driver(AccessorySession session)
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
            ok = connect_phone(dev) && session(dev);
            ok = stop_accessory(dev) && ok;
        }
        ok = CloseHandle(dev) && ok;
    }
    return DeregisterDevice(registration) && ok;
}

BOOL run_accessory(AccessorySession session)
{
    static const wchar_t dir[] = L"\\Temp\\aa";
    BOOL ok = FALSE;

    if (CreateDirectoryW(dir, NULL)) {
        if (CopyFileW(L"\\Storage Card\\System\\aausb.dll", AAU_DLL, TRUE)) {
            Sleep(AAU_SETTLE_MS);
            ok = test_driver(session);
            ok = DeleteFileW(AAU_DLL) && ok;
        }
        ok = RemoveDirectoryW(dir) && ok;
    }
    return ok;
}
