/* SPDX-License-Identifier: MIT */
#include <windows.h>
#include <string.h>
#include "policy.h"

static BYTE pin[32];

static int marker(const wchar_t *path)
{
    DWORD attr = GetFileAttributesW(path);
    return attr != (DWORD)-1 && !(attr & 0x10);
}

int policy_audio(void) { return marker(L"\\Storage Card\\System\\qemu-audio.lab"); }
int policy_bluetooth(void) { return marker(L"\\Storage Card\\System\\qemu-blue.lab"); }
int policy_preferences(void) { return marker(L"\\Storage Card\\System\\qemu-preferences.lab"); }

static int verify_phone(void *ctx, const uint8_t fingerprint[32])
{
    (void)ctx;
    if (!memcmp(pin, fingerprint, sizeof pin))
        return 0;
    NKDbgPrintfW(L"LAB RT pin rejected\n");
    return -1;
}

int policy_phone(rtaa_tls_config *tls)
{
    HANDLE f = CreateFileW(L"\\Storage Card\\System\\phone.pin", GENERIC_READ, 1, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? google_phone(tls) : -1;
    DWORD high = 0, size = 0;
    BOOL ok = GetFileSize(f, &high) == sizeof pin && !high && ReadFile(f, pin, sizeof pin, &size, NULL);
    if (!CloseHandle(f) || !ok || size != sizeof pin)
        return -1;
    tls->trust_policy = RTAA_TLS_CA_HOSTNAME;
    tls->peer_fingerprint = verify_phone;
    NKDbgPrintfW(L"LAB RT trust phone pin\n");
    return 0;
}

/* The isolated phone fixture enters the same test PIN. */
int policy_pairing_pin(void) { return 1234; }
