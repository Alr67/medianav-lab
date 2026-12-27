/* SPDX-License-Identifier: MIT */
#include "accessory_wince.h"
#include <string.h>
#include <aausb.h>
#include "ehci.h"

static BOOL exchange(HANDLE dev)
{
    BYTE sent[513], received[513];
    DWORD count = 0;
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

static BOOL probe(HANDLE dev)
{
    Sleep(AAU_SETTLE_MS);
    if (!start_accessory(dev))
        return FALSE;
    BOOL ok = connect_accessory(dev, 50) == EHCI_NODEV;
    if (ok) {
        NKDbgPrintfW(L"LAB AAU attach peer\n");
        ok = connect_accessory(dev, 5000) == EHCI_OK && exchange(dev);
    }
    return stop_accessory(dev) && ok;
}

static BOOL check_stick(void)
{
    NKDbgPrintfW(L"LAB AAU attach stick\n");
    for (unsigned i = 0; i < 100; ++i) {
        if (read_stick())
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

int WinMain(HANDLE instance, HANDLE previous, wchar_t *command, int show)
{
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;
    if (!with_accessory_driver(probe) || !check_stick()) {
        NKDbgPrintfW(L"LAB AAU FAIL\n");
        return 1;
    }
    NKDbgPrintfW(L"LAB AAU OK\n");
    return 0;
}
