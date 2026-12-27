/* SPDX-License-Identifier: MIT */
#include "accessory_wince.h"
#include <string.h>
#include <aausb.h>
#include "ehci.h"
#include <rtaa_wince.h>

static BOOL exchange(HANDLE dev)
{
    static rtaa_wince port;
    static BYTE sent[513], received[1024];
    rtaa_transport usb;
    for (unsigned i = 0; i < sizeof(sent); ++i) {
        sent[i] = (BYTE)(i * 37 + (i >> 8) * 19 + 3);
    }
    /* The caller keeps the handle, so nothing here closes the transport. */
    if (rtaa_wince_open(&port, dev, &usb) != RTAA_OK ||
        rtaa_write_all(&usb, sent, sizeof(sent), 5000) != RTAA_OK)
        return FALSE;
    memset(received, 0x5c, sizeof(received));
    if (usb.read(usb.ctx, received, sizeof(received), 5000) != sizeof(sent) ||
        memcmp(sent, received, sizeof(sent)))
        return FALSE;

    /* The host waits until the empty peer has received the second read. */
    NKDbgPrintfW(L"LAB AAU echo verified\n");
    return usb.read(usb.ctx, received, sizeof(received), 60000) == RTAA_EDETACHED;
}

static BOOL probe(HANDLE dev)
{
    Sleep(AAU_SETTLE_MS);
    if (accessory_attached(dev) != AAU_PORT_ABSENT || !start_accessory(dev))
        return FALSE;
    BOOL ok = accessory_attached(dev) == AAU_PORT_UNAVAILABLE && connect_accessory(dev, 50) == EHCI_NODEV;
    if (ok) {
        NKDbgPrintfW(L"LAB AAU attach peer\n");
        ok = connect_accessory(dev, 5000) == EHCI_OK && exchange(dev);
    }
    return stop_accessory(dev) && ok && accessory_attached(dev) == AAU_PORT_ABSENT;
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
