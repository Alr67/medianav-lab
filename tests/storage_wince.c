/* SPDX-License-Identifier: MIT */
/* Create, flush, reopen and verify a 4 KiB file on the synthetic Storage Card. */
#include <stddef.h>

#define IMPORT __declspec(dllimport)
typedef void *Handle;
IMPORT Handle CreateFileW(const wchar_t *, unsigned, unsigned, void *, unsigned,
                          unsigned, Handle);
IMPORT int ReadFile(Handle, void *, unsigned, unsigned *, void *);
IMPORT int WriteFile(Handle, const void *, unsigned, unsigned *, void *);
IMPORT int FlushFileBuffers(Handle);
IMPORT int CloseHandle(Handle);
IMPORT unsigned GetLastError(void);
IMPORT void NKDbgPrintfW(const wchar_t *, ...);

#define GENERIC_READ 0x80000000U
#define GENERIC_WRITE 0x40000000U
#define CREATE_NEW 1
#define OPEN_EXISTING 3
#define FILE_ATTRIBUTE_NORMAL 0x80
#define INVALID_HANDLE ((Handle)-1)
#define WORDS 1024

static const wchar_t path[] = L"\\Storage Card\\LabScratch.tmp";
static unsigned buffer[WORDS];

/* tests/guest_io.py waits for "LAB IO OK" or "LAB IO FAIL". */
static int fail(const wchar_t *step, Handle file)
{
    NKDbgPrintfW(L"LAB IO FAIL %s error %u\n", step, GetLastError());
    if (file != INVALID_HANDLE) {
        CloseHandle(file);
    }
    return 1;
}

int WinMain(Handle instance, Handle previous, wchar_t *command, int show)
{
    unsigned count = 0;
    Handle file;

    (void)instance;
    (void)previous;
    (void)command;
    (void)show;

    /* CREATE_NEW never overwrites an existing file. */
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE) {
        return fail(L"create", file);
    }
    for (unsigned i = 0; i < WORDS; ++i) {
        buffer[i] = 0x12340000U + i;
    }
    if (!WriteFile(file, buffer, sizeof(buffer), &count, NULL) ||
        count != sizeof(buffer)) {
        return fail(L"write", file);
    }
    if (!FlushFileBuffers(file)) {
        return fail(L"flush", file);
    }
    if (!CloseHandle(file)) {
        return fail(L"close", INVALID_HANDLE);
    }

    file = CreateFileW(path, GENERIC_READ, 0, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE) {
        return fail(L"reopen", file);
    }
    for (unsigned i = 0; i < WORDS; ++i) {
        buffer[i] = 0;
    }
    count = 0;
    if (!ReadFile(file, buffer, sizeof(buffer), &count, NULL) ||
        count != sizeof(buffer)) {
        return fail(L"read", file);
    }
    for (unsigned i = 0; i < WORDS; ++i) {
        if (buffer[i] != 0x12340000U + i) {
            return fail(L"compare", file);
        }
    }
    if (!CloseHandle(file)) {
        return fail(L"close", INVALID_HANDLE);
    }
    NKDbgPrintfW(L"LAB IO OK\n");
    return 0;
}
