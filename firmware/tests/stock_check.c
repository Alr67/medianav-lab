/* SPDX-License-Identifier: MIT */
/* Host regression of the read-only stock preflight against a fake CE file system.
   WriteFile and other mutating calls have no definition here, so using one fails the build. */
#include <assert.h>
#include <stdio.h>
#include <windows.h>

typedef uint8_t BYTE;
typedef HANDLE HWND, HINSTANCE;
enum { FALSE = 0 };
void SetLastError(DWORD);
HANDLE CreateMutexW(void *, int, LPCTSTR);
static unsigned yields;
void Sleep(DWORD ms)
{
    assert(ms == 1);
    yields++;
}

#include "stock.c"

enum { ABSENT, EXACT, ALPHA, OTHER };
enum { VERSION, APP, MANAGER, BLUE, KERNEL, IMAGE, FILES };
enum { MARKERS = 6 };
enum Op { ATTRIBUTES, OPEN, SIZE, READ, CLOSE };
enum Fault {
    NONE, DENIED, NO_PATH, STALE, NO_OPEN, NO_SIZE, HIGH_SIZE, HUGE_SIZE,
    READ_ERROR, READ_ERROR_FULL, EARLY_EOF, PARTIAL, GREW, NO_CLOSE
};

static const WCHAR *const paths[FILES] = {
    LG_SYSTEM L"Version_Info.txt", LG_APP, LG_SYSTEM L"MicomManager.exe",
    LG_SYSTEM L"Blue.exe", L"\\Storage Card\\NK.bin", L"image.exe"
};
static const WCHAR *const marker_paths[MARKERS] = {
    LG_SYSTEM L"AppMain.lg", LG_SYSTEM L"AppMain.mnnew", LG_SYSTEM L"aausb.dll",
    LG_SYSTEM L"gal-root.pem", LG_SYSTEM L"unit.pem", LG_SYSTEM L"unit.key"
};

static struct { BYTE tag; DWORD size, position; } disk[FILES];
static int present[FILES], marker[MARKERS];
static DWORD last_error, corrupt_at, image_body;
static int opened = -1;
static unsigned calls, fault_call, reads, stop_read, scan_handles;
static int fail_reserve, fail_release;
static volatile LONG phase;
static enum Fault fault;
static enum Op trace[4096];
static int at_end[4096];

static int same(const WCHAR *a, const WCHAR *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static enum Fault call(enum Op op, int end)
{
    assert(calls < sizeof trace / sizeof trace[0]);
    trace[calls] = op;
    at_end[calls] = end;
    return ++calls == fault_call ? fault : NONE;
}

void SetLastError(DWORD error) { last_error = error; }
DWORD GetLastError(void) { return last_error; }

HANDLE CreateMutexW(void *security, int owner, LPCTSTR name)
{
    assert(!security && !owner && same(name, L"MediaNavPreviewScan") && !last_error);
    if (fail_reserve)
        return NULL;
    if (scan_handles++)
        last_error = ERROR_ALREADY_EXISTS;
    return &scan_handles;
}

DWORD GetFileAttributesW(LPCTSTR path)
{
    assert(scan_handles == 1);
    int i = 0;
    while (i < MARKERS && !same(path, marker_paths[i]))
        i++;
    assert(i < MARKERS);
    switch (call(ATTRIBUTES, 0)) {
    case DENIED: last_error = 5; return (DWORD)-1;
    case NO_PATH: last_error = ERROR_PATH_NOT_FOUND; return (DWORD)-1;
    case STALE: return (DWORD)-1; /* Fails without reporting why. */
    default: break;
    }
    if (marker[i])
        return 0x80;
    last_error = ERROR_FILE_NOT_FOUND;
    return (DWORD)-1;
}

HANDLE CreateFileW(LPCTSTR path, DWORD access, DWORD share, void *security, DWORD creation,
                   DWORD flags, HANDLE template)
{
    assert(access == GENERIC_READ && share == 1 && !security);
    assert(creation == OPEN_EXISTING && !flags && !template);
    assert(opened < 0);
    int i = 0;
    while (i < FILES && !same(path, paths[i]))
        i++;
    assert(i < FILES);
    if (call(OPEN, 0) == NO_OPEN || !present[i])
        return INVALID_HANDLE_VALUE;
    opened = i;
    disk[i].position = 0;
    return &disk[i];
}

DWORD GetFileSize(HANDLE file, DWORD *high)
{
    assert(opened >= 0 && file == &disk[opened] && high);
    enum Fault f = call(SIZE, 0);
    *high = f == HIGH_SIZE;
    if (f == NO_SIZE)
        return (DWORD)-1;
    return f == HUGE_SIZE ? 64u * 1024 * 1024 + 1 : disk[opened].size;
}

static BYTE file_byte(int i, DWORD at)
{
    BYTE value = (BYTE)(disk[i].tag + at % 251);
    if (i == IMAGE && at >= image_body) { /* appended digest, then zeros */
        DWORD n = at - image_body;
        value = !n ? disk[i].tag : n >= 2 && n < 6 ? (BYTE)(image_body >> 8 * (n - 2)) : 0;
    }
    return at == corrupt_at ? value ^ 0x80 : value;
}

BOOL ReadFile(HANDLE file, LPVOID data, DWORD size, DWORD *count, LPVOID overlapped)
{
    assert(opened >= 0 && file == &disk[opened] && count && !overlapped);
    assert(size && size <= 16384);
    DWORD *position = &disk[opened].position, left = disk[opened].size - *position;
    DWORD n = size < left ? size : left;
    enum Fault f = call(READ, !left);
    if (++reads == stop_read)
        phase = STOPPING;
    if (f == READ_ERROR || f == EARLY_EOF)
        n = 0;
    DWORD consumed = n;
    if (f == PARTIAL)
        n--; /* The missing byte is lost: a later end-of-file probe cannot reveal it. */
    for (DWORD i = 0; i < n; i++)
        ((BYTE *)data)[i] = file_byte(opened, *position + i);
    *position += consumed;
    *count = f == GREW ? 1 : n;
    return f != READ_ERROR && f != READ_ERROR_FULL;
}

BOOL CloseHandle(HANDLE file)
{
    if (file == &scan_handles) {
        assert(scan_handles);
        --scan_handles;
        return !fail_release;
    }
    assert(opened >= 0 && file == &disk[opened]);
    opened = -1;
    return call(CLOSE, 0) != NO_CLOSE;
}

static DWORD length(const BYTE *digest)
{
    return digest[2] | digest[3] << 8 | (DWORD)digest[4] << 16 | (DWORD)digest[5] << 24;
}

/* EXACT is the reference file, OTHER differs in content, ALPHA in content and size. */
static void put(int i, int state)
{
    static const BYTE *const digests[] = {version, original, manager, blue, kernel};
    present[i] = state != ABSENT;
    disk[i].tag = (BYTE)(digests[i][0] + (state == OTHER));
    disk[i].size = length(digests[i]);
    if (state == ALPHA) {
        disk[i].tag = 'a';
        disk[i].size = disk[i].size / 2 + 1;
    }
}

static void healthy(void)
{
    for (int i = VERSION; i <= KERNEL; i++)
        put(i, EXACT);
    memset(marker, 0, sizeof marker);
    corrupt_at = (DWORD)-1;
}

static void arm(unsigned number, enum Fault kind)
{
    calls = reads = 0;
    fault_call = number;
    fault = kind;
    last_error = ERROR_FILE_NOT_FOUND; /* A stale value must never prove absence. */
}

static enum StockStatus run(unsigned number, enum Fault kind)
{
    arm(number, kind);
    enum StockStatus status = check_stock(NULL);
    assert(opened < 0);
    return status;
}

static int image_ok(unsigned number, enum Fault kind)
{
    BYTE image[32] = {0}; /* The digest ends in zero, so a short trailer read must be refused. */
    arm(number, kind);
    BOOL ok = check_image(paths[IMAGE], image);
    assert(opened < 0);
    if (ok)
        assert(image[0] == disk[IMAGE].tag && length(image) == disk[IMAGE].size - 32);
    return ok;
}

static int applies(enum Fault kind, unsigned n)
{
    switch (trace[n]) {
    case ATTRIBUTES: return kind >= DENIED && kind <= STALE;
    case OPEN: return kind == NO_OPEN;
    case SIZE: return kind >= NO_SIZE && kind <= HUGE_SIZE;
    case READ: return kind == READ_ERROR || (at_end[n] ? kind == GREW
                      : kind >= READ_ERROR_FULL && kind <= PARTIAL);
    case CLOSE: return kind == NO_CLOSE;
    }
    return 0;
}

static unsigned file_states(void)
{
    unsigned total = 0;
    /* Base-4 digits: three application names. Base-3: four supporting files, version. */
    for (unsigned apps = 0; apps < 64; apps++)
        for (unsigned rest = 0; rest < 243; rest++, total++) {
            int app = apps % 4, lg = apps / 4 % 4, staged = apps / 16;
            int support = rest % 81, mark = rest / 81; /* 0 absent, 1 exact, 2 other */
            healthy();
            put(APP, app);
            put(VERSION, mark == 2 ? OTHER : mark);
            marker[0] = lg;
            marker[1] = staged;
            for (int i = 2, digits = support; i < MARKERS; i++, digits /= 3)
                marker[i] = digits % 3;
            enum StockStatus expected =
                lg || staged || support ? STOCK_RESIDUE :
                mark != 1 ? (mark ? STOCK_CHANGED : STOCK_UNREADABLE) :
                app == EXACT ? STOCK_MATCH : app ? STOCK_CHANGED : STOCK_UNREADABLE;
            assert(run(0, NONE) == expected);
        }
    return total;
}

static unsigned faults(void)
{
    unsigned injected = 0;
    healthy();
    assert(run(0, NONE) == STOCK_MATCH);
    unsigned total = calls;
    /* 6 markers, 5 x (open, size, EOF probe, close), 1 + 3 + 1 + 3 + 1 data reads. */
    assert(total == 35);
    for (unsigned n = 0; n < total; n++)
        for (enum Fault kind = DENIED; kind <= NO_CLOSE; kind++) {
            if (!applies(kind, n))
                continue;
            assert(run(n + 1, kind) == STOCK_UNREADABLE);
            assert(run(0, NONE) == STOCK_MATCH && calls == total);
            injected++;
        }
    return injected;
}

static void other_reference_files(void)
{
    for (int i = MANAGER; i <= KERNEL; i++)
        for (int state = ABSENT; state <= OTHER; state++) {
            healthy();
            put(i, state);
            assert(run(0, NONE) == (state == EXACT ? STOCK_MATCH :
                                    state ? STOCK_CHANGED : STOCK_UNREADABLE));
        }
    healthy();
    corrupt_at = 20000; /* Past the first block; only the application is that long there. */
    assert(run(0, NONE) == STOCK_CHANGED);
    /* A failed close outranks a mismatch. */
    healthy();
    put(VERSION, OTHER);
    assert(run(0, NONE) == STOCK_CHANGED);
    assert(run(calls, NO_CLOSE) == STOCK_UNREADABLE);
    /* Rejected sizes are never read. */
    healthy();
    for (enum Fault kind = NO_SIZE; kind <= HUGE_SIZE; kind++)
        assert(run(MARKERS + 2, kind) == STOCK_UNREADABLE && !reads);
}

static void overlapping_checks(void)
{
    healthy();
    fail_reserve = 1;
    assert(run(0, NONE) == STOCK_UNREADABLE && !calls && !scan_handles);
    fail_reserve = 0;
    HANDLE first = reserve_activity(L"MediaNavPreviewScan");
    assert(first && scan_handles == 1);
    phase = STARTING;
    assert(check_stock(&phase) == STOCK_UNREADABLE && !calls && scan_handles == 1);
    assert(run(0, NONE) == STOCK_UNREADABLE && !calls && scan_handles == 1);
    assert(CloseHandle(first) && !scan_handles);
    fail_release = 1;
    assert(run(0, NONE) == STOCK_UNREADABLE && reads && !scan_handles);
    fail_release = 0;
    assert(run(0, NONE) == STOCK_MATCH && !scan_handles);
}

static void cancellation(void)
{
    healthy();
    for (int approved = 0; approved <= 1; ++approved) {
        arm(0, NONE);
        phase = approved ? CHECKING : STARTING;
        stop_read = 3; /* Version and EOF, then the first AppMain block. */
        assert(check_stock(&phase) == STOCK_CANCELLED);
        assert(reads == stop_read && disk[APP].position == 16384 && opened < 0 && !scan_handles);
    }
    assert(run(0, NONE) == STOCK_MATCH && reads > stop_read); /* RestoreLG scans independently. */
    stop_read = 0;
}

static void images(void)
{
    healthy();
    present[IMAGE] = 1;
    disk[IMAGE].tag = 'I';
    for (DWORD body = 131072; body <= 131073; body++) {
        image_body = body;
        disk[IMAGE].size = body + 32;
        yields = 0;
        assert(image_ok(0, NONE) && yields == (body - 1) / 65536);
    }
    for (DWORD body = 1; body <= 40000; body += body == 1 ? 16383 : 23616) {
        image_body = body;
        disk[IMAGE].size = body + 32;
        assert(image_ok(0, NONE));
    }
    unsigned total = calls;
    for (unsigned n = 0; n < total; n++)
        for (enum Fault kind = DENIED; kind <= NO_CLOSE; kind++)
            if (applies(kind, n)) {
                assert(!image_ok(n + 1, kind));
                assert(image_ok(0, NONE));
            }
    DWORD size = disk[IMAGE].size;
    for (DWORD at = 1; at < size; at += 97) { /* body and trailing digest */
        corrupt_at = at;
        assert(!image_ok(0, NONE));
    }
    for (DWORD at = size - 32; at < size; at++) {
        corrupt_at = at;
        assert(!image_ok(0, NONE));
    }
    corrupt_at = (DWORD)-1;
    for (disk[IMAGE].size = size - 1; disk[IMAGE].size > size - 40; disk[IMAGE].size--)
        assert(!image_ok(0, NONE)); /* truncated copy */
    disk[IMAGE].size = size + 1;
    assert(!image_ok(0, NONE));
    for (disk[IMAGE].size = 0; disk[IMAGE].size <= 32; disk[IMAGE].size++)
        assert(!image_ok(0, NONE) && !reads);
    present[IMAGE] = 0;
    assert(!image_ok(0, NONE));
}

int main(void)
{
    unsigned states = file_states();
    assert(states == 15552);
    unsigned injected = faults();
    other_reference_files();
    overlapping_checks();
    cancellation();
    images();
    printf("stock: %u file states, %u injected faults OK\n", states, injected);
    return 0;
}
