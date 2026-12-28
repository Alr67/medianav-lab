/* SPDX-License-Identifier: MIT */
/* Keep the bytes on disk even when the OS reports a late write error. */
#include <assert.h>
#include <stdio.h>
#include "view.h"
#include <preferences_wince.c>

static Preferences slots[2];
static DWORD ticks;
static int writes;
static enum { OK, WRITE, FLUSH, CLOSE, READ } fault;

int policy_preferences(void) { return 1; }
void NKDbgPrintfW(const wchar_t *s, ...) { (void)s; }
DWORD GetTickCount(void) { return ticks; }
DWORD GetLastError(void) { return ERROR_FILE_NOT_FOUND; }
BOOL CreateDirectoryW(LPCTSTR path, void *security) { return path && !security; }
HANDLE CreateFileW(LPCTSTR path, DWORD access, DWORD share, void *security,
                   DWORD mode, DWORD flags, HANDLE template)
{
    assert((path == paths[0] || path == paths[1]) && !security && !flags && !template);
    Preferences *file = &slots[path == paths[1]];
    if (access == GENERIC_READ) {
        assert(share == 1 && mode == OPEN_EXISTING);
        if (!file->bytes[0])
            return INVALID_HANDLE_VALUE;
    } else {
        assert(access == GENERIC_WRITE && !share && mode == OPEN_ALWAYS);
    }
    return file;
}
DWORD GetFileSize(HANDLE f, DWORD *high)
{
    assert(f && high);
    *high = 0;
    return sizeof(Preferences);
}
BOOL ReadFile(HANDLE f, LPVOID out, DWORD size, DWORD *count, LPVOID overlap)
{
    assert(!overlap && size == sizeof(Preferences));
    memcpy(out, f, size);
    *count = size;
    return fault != READ;
}
BOOL WriteFile(HANDLE f, const void *data, DWORD size, DWORD *count, LPVOID overlap)
{
    assert(!overlap && size == sizeof(Preferences));
    ++writes;
    *count = fault == WRITE ? size - 1 : size;
    memcpy(f, data, *count);
    return 1;
}
BOOL SetEndOfFile(HANDLE f) { return f != NULL; }
BOOL FlushFileBuffers(HANDLE f) { return f && fault != FLUSH; }
BOOL CloseHandle(HANDLE f) { return f && fault != CLOSE; }

static void boot(void)
{
    enabled = target = dirty = sequence = writes = 0;
    lab_reset();
    preferences_load();
}

int main(void)
{
    for (int failure = WRITE; failure <= READ; ++failure) {
        memset(slots, 0, sizeof slots);
        boot();
        ui.theme = 1;
        preferences_tick(1); /* Close before the debounce expires. */
        assert(writes == 1 && preferences_sequence(&slots[0]) == 0);

        fault = failure;
        ui.theme = 2;
        preferences_tick(0);
        assert(writes == 1);
        ticks += 1500;
        assert(preferences_tick(0) && ui.save_error && writes == 2);
        fault = OK;
        ticks += 5000;
        assert(!preferences_tick(0) && writes == 2);
        ui.theme = 1; /* Undo even if the newer slot made it to disk. */
        preferences_tick(0);
        assert(ui.save_error && writes == 2);
        ticks += 1500;
        assert(preferences_tick(0) && !ui.save_error && writes == 3);
        boot();
        assert(ui.theme == 1 && !writes);
    }
    slots[0] = preferences_capture(65535);
    ui.theme = 2;
    slots[1] = preferences_capture(0);
    boot();
    assert(ui.theme == 2 && !writes);
    fault = READ;
    boot();
    fault = OK;
    ui.theme = 1;
    preferences_tick(1);
    assert(ui.save_error && !writes);
    puts("preference storage: ok");
    return 0;
}
