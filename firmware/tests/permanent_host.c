/* SPDX-License-Identifier: MIT */
/* Host fault injection for the permanent launcher's update.c.
   Storage is a RAM stand-in with a write-back cache; SHA-256 and RSA come from the host
   OpenSSL with a throwaway key. Any write outside the journal and slot files aborts.
   boot.c (process supervision) is scripted here and is not under test. */
#define _DEFAULT_SOURCE /* fork: campaigns run side by side */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <openssl/evp.h>
#include <openssl/core_names.h>
#include <openssl/bn.h>
#include <openssl/sha.h>
#include <windows.h>

typedef uint8_t BYTE;
typedef HANDLE HWND, HINSTANCE;
enum { FALSE = 0, TRUE = 1 };
void Sleep(DWORD ms) { assert(ms == 1); }

#include "permanent/update.c"

#define INBOX L"\\MD\\MN913.UPD"
#define SECTOR 512
#define BIG (sizeof(Release) + CAPACITY + 1)

static char scenario[256];
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n  scenario: %s\n", \
    __LINE__, #x, scenario); exit(1); } } while (0)

/* ---- storage ---------------------------------------------------------- */
enum { LGCOPY, VERSION, DRIVER, ROOT, PAGE_A, PAGE_B, SLOT_A, SLOT_B, SOURCE, FILES };
typedef struct {
    int present;
    DWORD size;
    BYTE *cache, *disk, dirty[BIG / SECTOR + 1];
} File;
static File files[FILES];
static const WCHAR *path_of(int i)
{
    static const WCHAR *const system_paths[] = {
        LG_COPY, LG_SYSTEM L"Version_Info.txt", LG_SYSTEM L"aausb.dll",
        LG_SYSTEM L"gal-root.pem"
    };
    if (i < PAGE_A) return system_paths[i];
    if (i < SLOT_A) return pages[i - PAGE_A];
    if (i < SOURCE) return slots[i - SLOT_A + 1];
    return INBOX;
}
static struct { int file, open, writable; DWORD position; } handles[4];

/* ---- injection -------------------------------------------------------- */
enum Op { OPEN, SIZE, READ, WRITE, FLUSH, CLOSE, TRIAL, PREVIOUS, WATCH };
enum Fault { F_NONE, F_FAIL, F_SHORT, F_EOF, F_FAIL_FULL, F_HIGH, F_CORRUPT, F_DROP, F_LIE, FAULTS };
enum Cut { LOSE, KEEP, TORN, LOSE_TORN, HOLES, GARBAGE };
static struct { enum Op op; int file; DWORD size; } trace[2048];
static unsigned calls;
static struct { unsigned at; enum Fault kind; int sticky, hit_op, hit_file; } fault;
static struct { unsigned at; enum Cut how; DWORD bytes; } cut;
static jmp_buf power;
static const unsigned NEVER = (unsigned)-1;

/* ---- observation ------------------------------------------------------ */
static enum Launch out_trial = HEALTHY, out_previous = HEALTHY, out_watch = FAILED;
static struct {
    DWORD trial, previous; /* revision launched, 0 if none */
    int lg, unknown, running, writes, trial_log, lg_bad_log;
} seen;
static int silent_media; /* lying flush or corrupted reads: only launch safety applies */
static void (*at_stall)(void); /* what changes on the medium while a dashboard freezes */
static int writes_at_stall;
static unsigned calls_at_stall;

static void stalled(void)
{
    if (at_stall)
        at_stall();
    writes_at_stall = seen.writes;
    calls_at_stall = calls;
}

static void flush_file(File *f, int only_odd)
{
    for (unsigned s = 0; s < sizeof f->dirty; s++)
        if (f->dirty[s] && (!only_odd || (s & 1))) {
            DWORD at = s * SECTOR, n = f->size - at < SECTOR ? f->size - at : SECTOR;
            memcpy(f->disk + at, f->cache + at, n);
        }
}

/* Power is gone: the cache is whatever the medium kept. */
static void power_off(void)
{
    for (int i = 0; i < FILES; i++) {
        memset(files[i].dirty, 0, sizeof files[i].dirty);
        memcpy(files[i].cache, files[i].disk, files[i].size);
    }
}

static void lose_cache(void) { power_off(); }
static void keep_cache(void)
{
    for (int i = 0; i < FILES; i++)
        flush_file(&files[i], 0);
    power_off();
}

static void die(File *f, DWORD at, const BYTE *data, DWORD n)
{
    DWORD k = cut.bytes < n ? cut.bytes : n;
    for (int i = 0; i < FILES; i++) {
        File *g = &files[i];
        if (cut.how == KEEP || cut.how == TORN || cut.how == GARBAGE)
            flush_file(g, 0);
    }
    if (f && data) {
        if (cut.how == KEEP || cut.how == TORN || cut.how == LOSE_TORN || cut.how == GARBAGE)
            memcpy(f->disk + at, data, k);
        if (cut.how == GARBAGE && k < n) {
            DWORD end = (at + k) / SECTOR * SECTOR + SECTOR;
            memset(f->disk + at + k, 0xff, (end < at + n ? end : at + n) - at - k);
        }
        if (cut.how == HOLES) {
            memcpy(f->cache + at, data, n);
            for (DWORD s = at / SECTOR; s <= (at + n - 1) / SECTOR; s++)
                f->dirty[s] = 1;
        }
    }
    if (cut.how == HOLES)
        for (int i = 0; i < FILES; i++)
            flush_file(&files[i], 1);
    power_off();
    longjmp(power, 1);
}

static enum Fault step(enum Op op, int file, DWORD size, File *f, DWORD at, const BYTE *data)
{
    unsigned n = calls++;
    if (n < sizeof trace / sizeof *trace) {
        trace[n].op = op;
        trace[n].file = file;
        trace[n].size = size;
    }
    if (n == cut.at)
        die(f, at, data, size);
    if (n == fault.at) {
        fault.hit_op = op;
        fault.hit_file = file;
        return fault.kind;
    }
    if (fault.sticky && n > fault.at && (int)op == fault.hit_op && file == fault.hit_file)
        return fault.kind;
    return F_NONE;
}

HANDLE CreateFileW(LPCTSTR path, DWORD access, DWORD share, void *security, DWORD creation,
                   DWORD flags, HANDLE template)
{
    CHECK(creation == OPEN_EXISTING && !security && !flags && !template);
    int i = 0;
    for (;; i++) {
        CHECK(i < FILES); /* unknown path */
        const WCHAR *a = path, *b = path_of(i);
        while (*a && *a == *b)
            a++, b++;
        if (*a == *b)
            break;
    }
    int writable = access == GENERIC_WRITE;
    CHECK(writable ? !share : access == GENERIC_READ && share == 1);
    CHECK(!writable || (i >= PAGE_A && i <= SLOT_B)); /* never a system file or the source */
    if (step(OPEN, i, 0, NULL, 0, NULL) != F_NONE || !files[i].present)
        return INVALID_HANDLE_VALUE;
    for (int h = 0; h < 4; h++)
        if (!handles[h].open) {
            handles[h].file = i;
            handles[h].open = 1;
            handles[h].writable = writable;
            handles[h].position = 0;
            return &handles[h];
        }
    CHECK(!"handle leak");
    return INVALID_HANDLE_VALUE;
}

#define HANDLE_INDEX(h) ((int)(((char *)(h) - (char *)handles) / (long)sizeof *handles))

DWORD GetFileSize(HANDLE h, DWORD *high)
{
    int n = HANDLE_INDEX(h);
    CHECK(handles[n].open && high);
    enum Fault f = step(SIZE, handles[n].file, 0, NULL, 0, NULL);
    *high = f == F_HIGH;
    return f == F_FAIL ? (DWORD)-1 : files[handles[n].file].size;
}

BOOL ReadFile(HANDLE h, LPVOID data, DWORD size, DWORD *count, LPVOID overlapped)
{
    int n = HANDLE_INDEX(h);
    CHECK(handles[n].open && !handles[n].writable && count && !overlapped);
    File *file = &files[handles[n].file];
    DWORD left = file->size - handles[n].position, got = size < left ? size : left;
    enum Fault f = step(READ, handles[n].file, size, NULL, 0, NULL);
    if (f == F_FAIL || f == F_EOF)
        got = 0;
    if (f == F_SHORT && got)
        got--;
    memcpy(data, file->cache + handles[n].position, got);
    if (f == F_CORRUPT && got)
        ((BYTE *)data)[got / 2] ^= 1;
    handles[n].position += got;
    *count = got;
    return f != F_FAIL && f != F_FAIL_FULL;
}

static int newest_disk_page(Journal *out)
{
    int found = 0;
    for (int i = PAGE_A; i <= PAGE_B; i++) {
        Journal j;
        if (!files[i].present || files[i].size != sizeof j)
            continue;
        memcpy(&j, files[i].disk, sizeof j);
        if (valid(&j) && (!found || j.seq > out->seq))
            *out = j, found = 1;
    }
    return found;
}

BOOL WriteFile(HANDLE h, const void *data, DWORD size, DWORD *count, LPVOID overlapped)
{
    int n = HANDLE_INDEX(h);
    CHECK(handles[n].open && handles[n].writable && count && !overlapped);
    int i = handles[n].file;
    File *file = &files[i];
    DWORD at = handles[n].position;
    CHECK(size && at + size <= file->size); /* preallocated files never grow */
    seen.writes++;
    Journal j;
    if (i >= SLOT_A && !silent_media && newest_disk_page(&j))
        CHECK(j.slot != (DWORD)(i - SLOT_A + 1)); /* never the active slot */
    enum Fault f = step(WRITE, i, size, file, at, data);
    DWORD done = size;
    if (f == F_FAIL)
        done = 0;
    else if (f == F_SHORT || f == F_FAIL_FULL)
        done = size / 2;
    else if (f == F_EOF)
        done = size - 1;
    memcpy(file->cache + at, data, done);
    for (DWORD s = at / SECTOR; done && s <= (at + done - 1) / SECTOR; s++)
        file->dirty[s] = 1;
    handles[n].position += done;
    *count = done;
    return f != F_FAIL && f != F_FAIL_FULL;
}

BOOL FlushFileBuffers(HANDLE h)
{
    int n = HANDLE_INDEX(h);
    CHECK(handles[n].open && handles[n].writable);
    File *file = &files[handles[n].file];
    enum Fault f = step(FLUSH, handles[n].file, 0, NULL, 0, NULL);
    if (f == F_FAIL)
        return FALSE;
    if (f == F_DROP) {
        memcpy(file->cache, file->disk, file->size);
        memset(file->dirty, 0, sizeof file->dirty);
        return FALSE;
    }
    if (f != F_LIE)
        flush_file(file, 0);
    memset(file->dirty, 0, sizeof file->dirty);
    return TRUE;
}

BOOL CloseHandle(HANDLE h)
{
    int n = HANDLE_INDEX(h);
    CHECK(handles[n].open);
    handles[n].open = 0;
    return step(CLOSE, handles[n].file, 0, NULL, 0, NULL) == F_NONE;
}

/* ---- releases --------------------------------------------------------- */
static EVP_PKEY *signer, *stranger;
enum { RELEASES = 8 };
static struct { Release r; BYTE *image; } book[RELEASES];
static unsigned published;

static void sha(const void *p, size_t n, BYTE out[32]) { SHA256(p, n, out); }

static void sign_with(EVP_PKEY *key, Release *r)
{
    BYTE digest[32];
    size_t n = sizeof r->signature;
    sha(r, offsetof(Release, signature), digest);
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(key, NULL);
    CHECK(c && EVP_PKEY_sign_init(c) == 1);
    CHECK(EVP_PKEY_CTX_set_signature_md(c, EVP_sha256()) == 1);
    CHECK(EVP_PKEY_sign(c, r->signature, &n, digest, 32) == 1 && n == 256);
    EVP_PKEY_CTX_free(c);
}

int br_rsa_i31_pkcs1_vrfy(const unsigned char *x, size_t xlen, const unsigned char *oid,
                          size_t hash_len, const br_rsa_public_key *pk, unsigned char *out)
{
    CHECK(oid == BR_HASH_OID_SHA256 && hash_len == 32 && pk->n == issuer && pk->nlen == 256);
    CHECK(pk->elen == 3 && !memcmp(pk->e, "\1\0\1", 3));
    BYTE plain[256];
    size_t n = sizeof plain;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(signer, NULL);
    CHECK(c && EVP_PKEY_verify_recover_init(c) == 1);
    CHECK(EVP_PKEY_CTX_set_signature_md(c, EVP_sha256()) == 1);
    int ok = EVP_PKEY_verify_recover(c, plain, &n, x, xlen) == 1 && n == 32;
    EVP_PKEY_CTX_free(c);
    if (ok)
        memcpy(out, plain, 32);
    return ok;
}

static void fill(BYTE *p, DWORD size, uint32_t seed)
{
    for (DWORD i = 0; i < size; i++) {
        seed = seed * 1664525u + 1013904223u;
        p[i] = (BYTE)(seed >> 24);
    }
}

/* Returns the index of a signed release in the book. */
static int publish(DWORD revision, DWORD action, uint32_t seed)
{
    CHECK(published < RELEASES);
    Release *r = &book[published].r;
    memcpy(r->family, "MN913v01", 8);
    r->revision = revision;
    r->action = action;
    book[published].image = malloc(CAPACITY);
    fill(book[published].image, CAPACITY, seed);
    sha(book[published].image, CAPACITY, r->image);
    sha(files[DRIVER].cache, files[DRIVER].size, r->driver);
    sha(files[ROOT].cache, files[ROOT].size, r->root);
    sign_with(signer, r);
    return (int)published++;
}

static void set_file(int i, const void *data, DWORD size)
{
    files[i].present = 1;
    files[i].size = size;
    memcpy(files[i].disk, data, size);
    memcpy(files[i].cache, data, size);
    memset(files[i].dirty, 0, sizeof files[i].dirty);
}

static void offer(int release)
{
    static BYTE inbox[BIG];
    DWORD size = sizeof(Release);
    memcpy(inbox, &book[release].r, sizeof(Release));
    if (book[release].r.action == DASHBOARD) {
        memcpy(inbox + size, book[release].image, CAPACITY);
        size += CAPACITY;
    }
    set_file(SOURCE, inbox, size);
}

static void seal(Journal *j) { sha(j, offsetof(Journal, checksum), j->checksum); }

static Journal entry(DWORD seq, DWORD slot, DWORD highest, int release)
{
    Journal j = {0};
    memcpy(j.format, "MNJRNL01", 8);
    j.seq = seq;
    j.slot = slot;
    j.highest = highest;
    if (release >= 0)
        j.active = book[release].r;
    seal(&j);
    return j;
}

/* ---- scripted supervisor ---------------------------------------------- */
static int match_release(const BYTE *bytes)
{
    for (unsigned i = 0; i < published; i++)
        if (book[i].r.action == DASHBOARD && !memcmp(bytes, book[i].image, CAPACITY))
            return (int)i;
    return -1;
}

enum Launch supervise(LPCTSTR path)
{
    CHECK(!seen.running && !seen.lg && !seen.unknown);
    int slot = path == slots[1] ? 1 : path == slots[2] ? 2 : 0;
    CHECK(slot);
    File *file = &files[SLOT_A + slot - 1];
    int release = file->size == CAPACITY ? match_release(file->cache) : -1;
    CHECK(release >= 0); /* only a signed, complete image ever runs */
    const Release *r = &book[release].r;
    BYTE driver[32], root[32];
    sha(files[DRIVER].cache, files[DRIVER].size, driver);
    sha(files[ROOT].cache, files[ROOT].size, root);
    CHECK(!memcmp(driver, r->driver, 32) && !memcmp(root, r->root, 32));
    int trial = seen.trial_log;
    seen.trial_log = 0;
    Journal j;
    if (!silent_media) {
        CHECK(newest_disk_page(&j));
        CHECK(!memcmp(file->disk, file->cache, CAPACITY)); /* durable before it runs */
        if (trial) {
            static const BYTE spent[32];
            CHECK(!memcmp(j.copying, spent, 32) && j.highest == r->revision);
            CHECK(j.slot != (DWORD)slot);
        } else
            CHECK(j.slot == (DWORD)slot && j.active.revision == r->revision);
    }
    step(trial ? TRIAL : PREVIOUS, SLOT_A + slot - 1, 0, NULL, 0, NULL);
    enum Launch result = trial ? out_trial : out_previous;
    if (trial)
        seen.trial = r->revision;
    else
        seen.previous = r->revision;
    seen.running = result == HEALTHY;
    seen.unknown = result == STOP_UNKNOWN;
    if (result == STALLED)
        stalled();
    return result;
}

enum Launch watch_dashboard(void)
{
    CHECK(seen.running);
    step(WATCH, 0, 0, NULL, 0, NULL);
    seen.running = 0;
    seen.unknown = out_watch == STOP_UNKNOWN;
    if (out_watch == STALLED)
        stalled();
    return out_watch;
}

BOOL start_lg(void)
{
    CHECK(!seen.running && !seen.unknown && !seen.lg);
    CHECK(files[LGCOPY].present);
    BYTE digest[32];
    sha(files[LGCOPY].cache, files[LGCOPY].size, digest);
    CHECK(!memcmp(digest, original, 32));
    seen.lg = 1;
    return TRUE;
}

void NKDbgPrintfW(const wchar_t *format, ...)
{
    static const wchar_t trial[] = L"MN boot trial";
    size_t i = 0;
    while (trial[i] && format[i] == trial[i])
        i++;
    if (!trial[i])
        seen.trial_log = 1;
}

/* ---- boots and worlds ------------------------------------------------- */
static void boot(void)
{
    memset(&current, 0, sizeof current);
    memset(&prior, 0, sizeof prior);
    memset(handles, 0, sizeof handles);
    memset(payload, 0, sizeof payload);
    page = 0;
    calls = 0;
    memset(&seen, 0, sizeof seen);
    if (!setjmp(power)) {
        select_dashboard();
        for (int h = 0; h < 4; h++)
            CHECK(!handles[h].open);
        CHECK(!seen.running);
    }
}

static void clean_boot(void)
{
    fault.at = cut.at = NEVER;
    fault.sticky = 0;
    out_trial = out_previous = HEALTHY;
    out_watch = FAILED;
    boot();
}

typedef struct { int present; DWORD size; BYTE *bytes; } Saved;
typedef struct { Saved file[FILES]; } World;

static void save_world(World *w)
{
    for (int i = 0; i < FILES; i++) {
        w->file[i].present = files[i].present;
        w->file[i].size = files[i].size;
        w->file[i].bytes = realloc(w->file[i].bytes, files[i].size + 1);
        memcpy(w->file[i].bytes, files[i].disk, files[i].size);
    }
}

static void load_world(const World *w)
{
    for (int i = 0; i < FILES; i++) {
        set_file(i, w->file[i].bytes, w->file[i].size);
        files[i].present = w->file[i].present;
    }
    fault.at = cut.at = NEVER;
    fault.sticky = 0;
    silent_media = 0;
    at_stall = NULL;
    out_trial = out_previous = HEALTHY;
    out_watch = FAILED;
}

/* Releases: 0 = revision 1 (old), 1 = revision 2 (new), 2 = restore 3. */
static int OLD, NEW, RESTORE, NEWER;

enum Base { FRESH, ACTIVE_1, ACTIVE_2, BASES };
static World bases[BASES];

static void build_bases(void)
{
    static BYTE zero[CAPACITY], lg[70000], version_file[100], driver[5000], root[1200];
    fill(lg, sizeof lg, 11);
    fill(version_file, sizeof version_file, 12);
    fill(driver, sizeof driver, 13);
    fill(root, sizeof root, 14);
    sha(lg, sizeof lg, original);
    sha(version_file, sizeof version_file, version);
    set_file(LGCOPY, lg, sizeof lg);
    set_file(VERSION, version_file, sizeof version_file);
    set_file(DRIVER, driver, sizeof driver);
    set_file(ROOT, root, sizeof root);
    OLD = publish(1, DASHBOARD, 100);
    NEW = publish(2, DASHBOARD, 200);
    RESTORE = publish(3, RESTORE_LG, 0);
    NEWER = publish(4, DASHBOARD, 400);
    for (int base = FRESH; base < BASES; base++) {
        set_file(SLOT_A, zero, CAPACITY);
        set_file(SLOT_B, zero, CAPACITY);
        Journal a = entry(1, 0, 0, -1), b = entry(2, 0, 0, -1);
        if (base != FRESH) {
            int slot = base == ACTIVE_1 ? 1 : 2;
            set_file(SLOT_A + slot - 1, book[OLD].image, CAPACITY);
            a = entry(1, slot, 1, OLD);
            b = entry(2, slot, 1, OLD);
        }
        set_file(PAGE_A, &a, sizeof a);
        set_file(PAGE_B, &b, sizeof b);
        offer(NEW);
        save_world(&bases[base]);
    }
}

static DWORD launched(void) { return seen.trial ? seen.trial : seen.previous; }

/* The committed dashboard is always whole on the medium. */
static void committed_intact(void)
{
    Journal j;
    CHECK(newest_disk_page(&j));
    if (j.slot) {
        int release = match_release(files[SLOT_A + j.slot - 1].disk);
        CHECK(release >= 0 && book[release].r.revision == j.active.revision);
    }
}

/* After a fault or cut: the next boot runs old or new, at most one trial ever, then settles. */
static void recover(int base, int trials)
{
    DWORD old = base == FRESH ? 0 : 1;
    committed_intact();
    clean_boot();
    trials += seen.trial != 0;
    CHECK(trials <= 1);
    CHECK(launched() == 2 || launched() == old);
    CHECK(seen.lg);
    committed_intact();
    DWORD settled = launched();
    clean_boot();
    CHECK(!seen.trial && !seen.writes && launched() == settled && seen.lg);
}

/* ---- campaigns -------------------------------------------------------- */
static unsigned long cuts, faults_run, doubles, tampers, lg_silent;

static unsigned reference(int base)
{
    load_world(&bases[base]);
    boot();
    CHECK(seen.trial == 2 && seen.lg && !seen.previous);
    CHECK(calls < sizeof trace / sizeof *trace);
    return calls;
}

static void one_cut(int base, unsigned at, enum Cut how, DWORD bytes, int source_gone)
{
    snprintf(scenario, sizeof scenario, "cut base=%d call=%u how=%d bytes=%u gone=%d",
             base, at, how, (unsigned)bytes, source_gone);
    load_world(&bases[base]);
    cut.at = at;
    cut.how = how;
    cut.bytes = bytes;
    boot();
    int trials = seen.trial != 0 || (calls && calls - 1 == at && trace[at].op == TRIAL);
    if (source_gone)
        files[SOURCE].present = 0;
    committed_intact();
    if (source_gone) {
        clean_boot();
        DWORD old = base == FRESH ? 0 : 1;
        CHECK(launched() == old || (trials && launched() == 2));
        CHECK(!seen.trial && seen.lg);
        committed_intact();
    } else
        recover(base, trials);
    cuts++;
}

static void power_cuts(int base)
{
    static const DWORD torn[] = {0, 1, 255, 511};
    static struct { enum Op op; DWORD size; int file; } plan[2048];
    {
        unsigned total = reference(base), payload_writes = 0;
        for (unsigned n = 0; n < total; n++)
            plan[n].op = trace[n].op, plan[n].size = trace[n].size, plan[n].file = trace[n].file;
        for (unsigned n = 0; n < total; n++) {
            if (plan[n].op != WRITE) {
                /* Read-only calls change nothing on the medium; one variant suffices. */
                one_cut(base, n, LOSE, 0, 0);
                if (plan[n].op >= FLUSH) {
                    one_cut(base, n, KEEP, 0, 0);
                    one_cut(base, n, HOLES, 0, 0);
                    one_cut(base, n, LOSE, 0, 1);
                    one_cut(base, n, KEEP, 0, 1);
                }
                continue;
            }
            if (plan[n].file <= PAGE_B) {
                for (DWORD k = 0; k <= plan[n].size; k++) {
                    one_cut(base, n, TORN, k, 0);
                    one_cut(base, n, GARBAGE, k, 0);
                }
                one_cut(base, n, LOSE, 0, 0);
                one_cut(base, n, LOSE, 0, 1);
                continue;
            }
            /* Every sector boundary of every payload chunk on one base, chunk ends elsewhere. */
            unsigned chunk = payload_writes++;
            DWORD stride = base == ACTIVE_1 ? SECTOR : plan[n].size;
            for (DWORD k = 0; k <= plan[n].size; k += stride) {
                one_cut(base, n, TORN, k, 0);
                one_cut(base, n, LOSE_TORN, k, 0);
            }
            for (unsigned t = 0; t < sizeof torn / sizeof *torn; t++)
                one_cut(base, n, GARBAGE, torn[t] + chunk % 32 * SECTOR, 0);
            one_cut(base, n, HOLES, 0, 0);
            one_cut(base, n, LOSE, 0, 1);
            one_cut(base, n, KEEP, 0, 1);
        }
        CHECK(payload_writes == CAPACITY / sizeof block);
    }
}

/* Second interruption during the recovery boot. */
static void double_cuts(int base)
{
    static const enum Cut how[] = {LOSE, KEEP, TORN};
    {
        unsigned total = reference(base), picked[64], count = 0, payload_writes = 0;
        for (unsigned n = 0; n < total; n++) {
            if (trace[n].op < WRITE)
                continue;
            if (trace[n].op == WRITE && trace[n].file >= SLOT_A) {
                unsigned chunk = payload_writes++;
                if (chunk != 0 && chunk != 32 && chunk != 63)
                    continue;
            }
            CHECK(count < 64);
            picked[count++] = n;
        }
        for (unsigned a = 0; a < count; a++)
            for (unsigned i = 0; i < 3; i++) {
                load_world(&bases[base]);
                cut.at = picked[a];
                cut.how = how[i];
                cut.bytes = 300;
                boot();
                int trials = seen.trial != 0 || trace[picked[a]].op == TRIAL;
                World after = {0};
                save_world(&after);
                clean_boot();
                unsigned second = calls, next[64], m = 0, writes = 0;
                for (unsigned n = 0; n < second; n++) {
                    if (trace[n].op < WRITE)
                        continue;
                    if (trace[n].op == WRITE && trace[n].file >= SLOT_A) {
                        unsigned chunk = writes++;
                        if (chunk != 0 && chunk != 32 && chunk != 63)
                            continue;
                    }
                    CHECK(m < 64);
                    next[m++] = n;
                }
                for (unsigned b = 0; b < m; b++)
                    for (unsigned k = 0; k < 3; k++) {
                        snprintf(scenario, sizeof scenario, "double base=%d %u/%d then %u/%d",
                                 base, picked[a], how[i], next[b], how[k]);
                        load_world(&after);
                        cut.at = next[b];
                        cut.how = how[k];
                        cut.bytes = 300;
                        boot();
                        int all = trials + (seen.trial != 0 ||
                                            (calls - 1 == next[b] && trace[next[b]].op == TRIAL));
                        CHECK(all <= 1);
                        recover(base, all);
                        doubles++;
                    }
                for (int f = 0; f < FILES; f++)
                    free(after.file[f].bytes);
            }
    }
}

/* Every storage call, every failure it can report, once or persistently. */
static void storage_faults(int base)
{
    static const unsigned applicable[] = {
        [OPEN] = 1 << F_FAIL,
        [SIZE] = 1 << F_FAIL | 1 << F_HIGH,
        [READ] = 1 << F_FAIL | 1 << F_SHORT | 1 << F_EOF | 1 << F_FAIL_FULL | 1 << F_CORRUPT,
        [WRITE] = 1 << F_FAIL | 1 << F_SHORT | 1 << F_EOF | 1 << F_FAIL_FULL,
        [FLUSH] = 1 << F_FAIL | 1 << F_DROP | 1 << F_LIE,
        [CLOSE] = 1 << F_FAIL,
    };
    static struct { enum Op op; DWORD size; int file; } plan[2048];
    {
        unsigned total = reference(base);
        for (unsigned n = 0; n < total; n++)
            plan[n].op = trace[n].op, plan[n].size = trace[n].size, plan[n].file = trace[n].file;
        for (unsigned n = 0; n < total; n++) {
            if (plan[n].op > CLOSE)
                continue;
            /* The 1 MiB files are 64 identical chunks: first, middle and last stand for all. */
            if (plan[n].size == sizeof block && n && n + 1 < total &&
                plan[n - 1].op == plan[n].op && plan[n + 1].op == plan[n].op && n % 31)
                continue;
            for (enum Fault kind = F_FAIL; kind < FAULTS; kind++) {
                if (!(applicable[plan[n].op] >> kind & 1))
                    continue;
                for (int variant = 0; variant < 4; variant++) {
                    int sticky = variant & 1, keep = variant >> 1;
                    snprintf(scenario, sizeof scenario,
                             "fault base=%d call=%u op=%d file=%d kind=%d sticky=%d keep=%d",
                             base, n, plan[n].op, plan[n].file, kind, sticky, keep);
                    load_world(&bases[base]);
                    fault.at = n;
                    fault.kind = kind;
                    fault.sticky = sticky;
                    silent_media = kind == F_CORRUPT || kind == F_LIE;
                    boot();
                    faults_run++;
                    DWORD old = base == FRESH ? 0 : 1;
                    if (plan[n].file == LGCOPY && seen.trial) {
                        /* A post-session read fault prevents starting an unverified LG. */
                        CHECK(seen.writes && seen.trial == 2 && !seen.lg);
                    } else if (plan[n].file == LGCOPY) {
                        /* Unreadable LG copy: no write, no LG, last confirmed slot only. */
                        CHECK(!seen.writes && !seen.lg && !seen.trial);
                        if (seen.previous != old)
                            lg_silent++;
                    } else {
                        CHECK(seen.lg);
                        CHECK(!launched() || launched() == 2 || launched() == old);
                    }
                    int trials = seen.trial != 0;
                    if (keep)
                        keep_cache();
                    else
                        lose_cache();
                    if (silent_media) {
                        clean_boot(); /* supervise() still refuses anything unverified */
                        CHECK(seen.lg);
                    } else
                        recover(base, trials);
                }
            }
        }
    }
}

static void expect(const char *name, DWORD trial, DWORD previous, int lg, int writes)
{
    snprintf(scenario, sizeof scenario, "%s: got trial=%u previous=%u lg=%d writes=%d", name,
             (unsigned)seen.trial, (unsigned)seen.previous, seen.lg, seen.writes);
    CHECK(seen.trial == trial && seen.previous == previous && seen.lg == lg);
    CHECK(writes ? seen.writes > 0 : !seen.writes);
}

static void launch_outcomes(void)
{
    static const enum Launch all[] = {FAILED, HEALTHY, STOP_UNKNOWN};
    for (int base = FRESH; base < BASES; base++) {
        DWORD old = base == FRESH ? 0 : 1;
        /* Trial fails before confirmation: previous dashboard, else LG. */
        load_world(&bases[base]);
        out_trial = FAILED;
        boot();
        expect("trial failed", 2, old, 1, 1);
        clean_boot();
        expect("after failed trial", 0, old, 1, 0);
        /* Uncertain stop: nothing else may own the display. */
        load_world(&bases[base]);
        out_trial = STOP_UNKNOWN;
        boot();
        expect("trial unknown", 2, 0, 0, 1);
        clean_boot();
        expect("after unknown trial", 0, old, 1, 0);
        /* Confirmed then hung: LG, never the previous dashboard in the same boot. */
        for (int w = 0; w < 3; w += 2) {
            load_world(&bases[base]);
            out_watch = all[w];
            boot();
            expect("confirmed then stopped", 2, 0, all[w] == FAILED, 1);
            clean_boot();
            expect("confirmed stays", 0, 2, 1, 0);
        }
        /* Previous dashboard failures. */
        for (int p = 0; p < 3; p++)
            for (int w = 0; w < 3; w += 2) {
                load_world(&bases[base]);
                files[SOURCE].present = 0;
                out_previous = all[p];
                out_watch = all[w];
                boot();
                int unknown = old && (all[p] == STOP_UNKNOWN ||
                                      (all[p] == HEALTHY && all[w] == STOP_UNKNOWN));
                expect("previous outcome", 0, old, !unknown, 0);
            }
    }
}

static void lg_copy_invalid(void)
{
    for (int base = FRESH; base < BASES; base++)
        for (int how = 0; how < 3; how++) {
            load_world(&bases[base]);
            if (how == 0)
                files[LGCOPY].present = 0;
            else if (how == 1)
                files[LGCOPY].cache[5] ^= 1;
            else
                files[LGCOPY].size--;
            boot();
            expect("LG copy invalid", 0, base == FRESH ? 0 : 1, 0, 0);
            /* Both slots also invalid: stays visible in the log, launches nothing. */
            files[SLOT_A].cache[9] ^= 1;
            files[SLOT_B].cache[9] ^= 1;
            boot();
            expect("LG and slots invalid", 0, 0, 0, 0);
        }
}

static void targets_and_system(void)
{
    for (int base = FRESH; base < BASES; base++) {
        DWORD old = base == FRESH ? 0 : 1;
        int target = base == ACTIVE_1 ? SLOT_B : SLOT_A;
        for (int how = 0; how < 4; how++) { /* target not preallocated */
            load_world(&bases[base]);
            if (how == 0)
                files[target].present = 0;
            else
                files[target].size = how == 1 ? 0 : how == 2 ? CAPACITY - 1 : CAPACITY + 1;
            World broken = {0};
            save_world(&broken);
            boot();
            expect("target not preallocated", 0, old, 1, 0);
            load_world(&bases[base]); /* once provisioned, the same release still applies */
            boot();
            expect("target repaired", 2, 0, 1, 1);
            for (int f = 0; f < FILES; f++)
                free(broken.file[f].bytes);
        }
        for (int i = PAGE_A; i <= PAGE_B; i++)
            for (int how = 0; how < 3; how++) { /* journal page not preallocated */
                load_world(&bases[base]);
                if (how == 0)
                    files[i].present = 0;
                else
                    files[i].size = how == 1 ? sizeof(Journal) - 1 : sizeof(Journal) + 1;
                boot();
                expect("page not preallocated", 0, 0, 1, 0);
            }
        for (int i = VERSION; i <= ROOT; i++) { /* changed LG system files */
            load_world(&bases[base]);
            files[i].cache[3] ^= 1;
            boot();
            expect("system changed", 0, 0, 1, 0);
        }
    }
}

static void damaged_active_slot(void)
{
    for (int base = ACTIVE_1; base < BASES; base++) {
        load_world(&bases[base]);
        files[base == ACTIVE_1 ? SLOT_A : SLOT_B].cache[7] ^= 1;
        files[base == ACTIVE_1 ? SLOT_A : SLOT_B].disk[7] ^= 1;
        silent_media = 1; /* the committed slot is already broken */
        boot();
        snprintf(scenario, sizeof scenario, "damaged active slot");
        expect("damaged active slot", 0, 0, 1, 0);
        offer(RESTORE);
        clean_boot();
        expect("retire damaged slot", 0, 0, 1, 1);
        offer(NEWER);
        clean_boot();
        expect("recover after restore", 4, 0, 1, 1);
    }
}

static void expect_rejected(const char *name)
{
    boot();
    expect(name, 0, 1, 1, 0);
    tampers++;
}

static void bad_sources(void)
{
    static BYTE copy[BIG];
    load_world(&bases[ACTIVE_1]);
    DWORD size = files[SOURCE].size;
    memcpy(copy, files[SOURCE].disk, size);
    for (DWORD at = 0; at < sizeof(Release); at++) {
        files[SOURCE].cache[at] ^= 1;
        expect_rejected("header bit flip");
        files[SOURCE].cache[at] ^= 1;
    }
    for (DWORD at = sizeof(Release); at < size; at += 4093) {
        files[SOURCE].cache[at] ^= 1;
        expect_rejected("payload bit flip");
        files[SOURCE].cache[at] ^= 1;
    }
    files[SOURCE].cache[size - 1] ^= 1;
    expect_rejected("last payload byte");
    set_file(SOURCE, copy, size);
    for (DWORD n = 0; n <= sizeof(Release); n++) {
        files[SOURCE].size = n;
        expect_rejected("truncated header");
    }
    for (DWORD n = sizeof(Release) + 1; n < size; n += 65521) {
        files[SOURCE].size = n;
        expect_rejected("truncated payload");
    }
    files[SOURCE].size = size - 1;
    expect_rejected("one byte short");
    files[SOURCE].size = size + 1;
    expect_rejected("one byte long");
    files[SOURCE].present = 0;
    expect_rejected("source gone");

    /* Validly shaped packages that must not be accepted. */
    for (int how = 0; how < 5; how++) {
        set_file(SOURCE, copy, size);
        Release r = book[NEW].r;
        if (how == 0) r.family[7] = '2';
        if (how == 1) r.revision = 0;
        if (how == 2) r.action = 3;
        if (how == 3) r.action = RESTORE_LG; /* restore must carry no payload */
        sign_with(how == 4 ? stranger : signer, &r);
        memcpy(files[SOURCE].cache, &r, sizeof r);
        expect_rejected("signed but unacceptable");
    }
}

static void restore_and_replay(void)
{
    for (int base = FRESH; base < BASES; base++) {
        DWORD old = base == FRESH ? 0 : 1;
        load_world(&bases[base]);
        offer(RESTORE);
        World start = {0};
        save_world(&start);
        boot();
        expect("restore", 0, 0, 1, 1);
        unsigned total = calls;
        clean_boot();
        expect("restore is stable", 0, 0, 1, 0);
        offer(NEW); /* older than the restore: replay */
        clean_boot();
        expect("replay after restore", 0, 0, 1, 0);
        offer(OLD);
        clean_boot();
        expect("older replay after restore", 0, 0, 1, 0);
        offer(NEWER);
        clean_boot();
        expect("newer after restore", 4, 0, 1, 1);

        for (unsigned n = 0; n < total; n++)
            for (int how = LOSE; how <= GARBAGE; how++)
                for (DWORD k = 0; k <= sizeof(Journal); k += 1) {
                    if (k && how != TORN && how != GARBAGE)
                        break;
                    load_world(&start);
                    cut.at = n;
                    cut.how = how;
                    cut.bytes = k;
                    snprintf(scenario, sizeof scenario, "restore cut base=%d %u/%d/%u",
                             base, n, how, (unsigned)k);
                    boot();
                    enum Op op = trace[n].op;
                    if (op != WRITE && k)
                        break;
                    committed_intact();
                    clean_boot();
                    CHECK(!seen.trial && !seen.previous && seen.lg);
                    cuts++;
                    if (op != WRITE)
                        break;
                }
        /* Cut, then the source disappears: old dashboard or LG, nothing else. */
        for (unsigned n = 0; n < total; n++) {
            load_world(&start);
            cut.at = n;
            cut.how = LOSE;
            snprintf(scenario, sizeof scenario, "restore cut, source gone, call=%u", n);
            boot();
            files[SOURCE].present = 0;
            clean_boot();
            CHECK(!seen.trial && seen.lg && (!seen.previous || seen.previous == old));
            cuts++;
        }
        for (int f = 0; f < FILES; f++)
            free(start.file[f].bytes);
    }
    /* Interrupted copy: only the identical package resumes; another with that revision cannot. */
    int twin = publish(2, DASHBOARD, 201);
    reference(ACTIVE_1);
    unsigned first_payload = 0;
    while (trace[first_payload].op != WRITE || trace[first_payload].file < SLOT_A)
        first_payload++;
    load_world(&bases[ACTIVE_1]);
    cut.at = first_payload + 20;
    boot();
    offer(twin);
    clean_boot();
    expect("same revision, other content", 0, 1, 1, 0);
    offer(NEW);
    clean_boot();
    expect("identical package resumes", 2, 0, 1, 1);
}

/* Damage that is on the medium, so the oracle sees it too. */
static void damage(int file, DWORD at)
{
    files[file].cache[at] ^= 1;
    files[file].disk[at] ^= 1;
}

static void journals(void)
{
    /* Newest page confirms revision 2 in slot 2; older page still designates revision 1. */
    load_world(&bases[ACTIVE_1]);
    boot();
    files[SOURCE].present = 0;
    World done = {0};
    save_world(&done);
    Journal pages_now[2];
    memcpy(&pages_now[0], files[PAGE_A].disk, sizeof(Journal));
    memcpy(&pages_now[1], files[PAGE_B].disk, sizeof(Journal));
    int newest = pages_now[1].seq > pages_now[0].seq;
    CHECK(pages_now[newest].slot == 2);
    for (DWORD at = 0; at < sizeof(Journal); at++)
        for (int which = 0; which < 3; which++) {
            load_world(&done);
            if (which != 1)
                damage(PAGE_A + newest, at);
            if (which != 0)
                damage(PAGE_A + !newest, at);
            snprintf(scenario, sizeof scenario, "journal flip byte=%u which=%d",
                     (unsigned)at, which);
            boot();
            CHECK(!seen.trial && !seen.writes && seen.lg);
            CHECK(seen.previous == (which == 0 ? 1u : which == 1 ? 2u : 0u));
            tampers++;
        }

    /* Self-consistent but impossible newest pages are ignored; incoherent pairs select LG. */
    for (int how = 0; how < 14; how++) {
        load_world(&done);
        Journal j = pages_now[newest], other = pages_now[!newest];
        DWORD expected = 1;
        if (how == 0) j.slot = 3;
        if (how == 1) j.active.signature[0] ^= 1;
        if (how == 2) j.active = book[RESTORE].r;
        if (how == 3) j.highest = 1; /* active revision above highest */
        if (how == 4) j.format[7] = '2';
        if (how == 5) j.seq = 0;
        if (how == 6) j.seq = other.seq + 2, expected = 0;
        if (how == 7) j.seq = other.seq, expected = 0;
        if (how == 8) /* highest regresses */
            other.highest = j.highest + 1, seal(&other), expected = 0;
        if (how == 9) /* sequence exhausted: nothing can be committed any more */
            j.seq = 0xffffffffu, other.seq = 0xfffffffeu, seal(&other), expected = 2;
        if (how == 10) j.target = 3, j.copying[0] = 1;
        if (how == 11) j.target = j.slot, j.copying[0] = 1;
        if (how == 12) j.target = 1;
        if (how == 13) j.copying[0] = 1;
        seal(&j);
        set_file(PAGE_A + newest, &j, sizeof j);
        set_file(PAGE_A + !newest, &other, sizeof other);
        if (how == 9)
            offer(NEWER);
        snprintf(scenario, sizeof scenario, "forged journal %d", how);
        boot();
        CHECK(!seen.trial && !seen.writes && seen.lg && seen.previous == expected);
        tampers++;
    }
    for (int f = 0; f < FILES; f++)
        free(done.file[f].bytes);
}

/* ---- frozen UI: only a proven freeze of a confirmed dashboard selects LG ---- */
static void expect_journal(DWORD slot, DWORD highest)
{
    Journal j;
    CHECK(newest_disk_page(&j) && j.slot == slot && j.highest == highest);
}

/* "current" and "page" below are update.c's own view at the moment of the freeze. */
static void reseal(unsigned which, int what)
{
    Journal j;
    memcpy(&j, files[PAGE_A + which].disk, sizeof j);
    if (what == 0) j.seq -= 1;                    /* older page no longer adjacent */
    if (what == 1) j.highest = current.highest + 1;
    if (what == 2) j.reserved[0] ^= 1;            /* valid, but not what was loaded */
    seal(&j);
    set_file(PAGE_A + which, &j, sizeof j);
}

static void current_missing(void) { files[PAGE_A + page].present = 0; }
static void other_missing(void) { files[PAGE_A + !page].present = 0; }
static void current_torn(void) { damage(PAGE_A + page, 40); }
static void other_torn(void) { damage(PAGE_A + !page, 40); }
static void other_gap(void) { reseal(!page, 0); }
static void other_higher(void) { reseal(!page, 1); }
static void current_replaced(void) { reseal(page, 2); }
static void lg_damaged(void) { damage(LGCOPY, 5); }
static void slot_damaged(void) { damage(SLOT_A + current.slot - 1, 9); }
static void slot_missing(void) { files[SLOT_A + current.slot - 1].present = 0; }

/* Path 0 freezes right after confirmation, path 1 on a later boot of the confirmed slot. */
static void freeze(const World *w, int path)
{
    load_world(w);
    if (path)
        files[SOURCE].present = 0;
    out_watch = STALLED;
}

static void stalls(void)
{
    unsigned long checked = 0, retried = 0;
    for (int base = FRESH; base < BASES; base++) {
        DWORD old = base == FRESH ? 0 : 1;
        DWORD old_slot = base == FRESH ? 0 : base == ACTIVE_1 ? 1 : 2;
        DWORD new_slot = base == ACTIVE_1 ? 2 : 1;

        /* Trial freeze before confirmation: the confirmed dashboard stays selected. */
        static const enum Launch after[] = {HEALTHY, FAILED};
        for (int a = 0; a < 2; a++) {
            load_world(&bases[base]);
            out_trial = STALLED;
            out_previous = after[a];
            boot();
            expect("frozen trial", 2, old, 1, 1);
            expect_journal(old_slot, 2);
            clean_boot();
            expect("after frozen trial", 0, old, 1, 0);
        }
        /* Trial and confirmed dashboard both freeze: LG is recorded, if there was one. */
        load_world(&bases[base]);
        out_trial = out_previous = STALLED;
        boot();
        expect("trial and previous frozen", 2, old, 1, 1);
        expect_journal(0, 2);
        clean_boot();
        expect("after both froze", 0, 0, 1, 0);

        /* Confirmed, then frozen: LG now and on every later boot, never the older one. */
        load_world(&bases[base]);
        out_watch = STALLED;
        boot();
        expect("frozen after confirmation", 2, 0, 1, 1);
        CHECK(seen.writes > writes_at_stall);
        expect_journal(0, 2);
        clean_boot();
        expect("LG stays selected", 0, 0, 1, 0);
        offer(NEWER);
        clean_boot();
        expect("newer release after a freeze", 4, 0, 1, 1);

        /* Ordinary exit and uncertain stop record nothing. */
        static const enum Launch quiet[] = {FAILED, STOP_UNKNOWN};
        for (int q = 0; q < 2; q++) {
            load_world(&bases[base]);
            out_watch = quiet[q];
            boot();
            expect("exit after confirmation", 2, 0, quiet[q] == FAILED, 1);
            expect_journal(new_slot, 2);
            clean_boot();
            expect("still selected", 0, 2, 1, 0);
        }
        if (old) {
            for (int how = 0; how < 2; how++) { /* later boot: never ready, or frozen later */
                load_world(&bases[base]);
                files[SOURCE].present = 0;
                if (how == 0)
                    out_previous = STALLED;
                else
                    out_watch = STALLED;
                boot();
                expect("confirmed slot frozen", 0, 1, 1, 1);
                expect_journal(0, 1);
                clean_boot();
                expect("LG after confirmed freeze", 0, 0, 1, 0);
            }
            for (int q = 0; q < 2; q++)
                for (int how = 0; how < 2; how++) {
                    load_world(&bases[base]);
                    files[SOURCE].present = 0;
                    if (how == 0)
                        out_previous = quiet[q];
                    else
                        out_watch = quiet[q];
                    boot();
                    expect("confirmed slot exit", 0, 1, quiet[q] == FAILED, 0);
                }
        }

        /* A confirmation that could not be verified is not a confirmation. */
        load_world(&bases[base]);
        boot();
        unsigned flush = 0;
        while (trace[flush].op != TRIAL)
            flush++;
        while (trace[flush].op != FLUSH)
            flush++;
        load_world(&bases[base]);
        out_watch = STALLED;
        fault.at = flush;
        fault.kind = F_FAIL;
        boot();
        snprintf(scenario, sizeof scenario, "unverified confirmation base=%d", base);
        CHECK(seen.trial == 2 && seen.lg && seen.writes == writes_at_stall);
        checked++;

        /* An interrupted copy is pending work: a freeze must not cancel it. */
        if (old) {
            load_world(&bases[base]);
            boot();
            unsigned chunk = 0;
            while (trace[chunk].op != WRITE || trace[chunk].file < SLOT_A)
                chunk++;
            load_world(&bases[base]);
            cut.at = chunk + 20;
            boot();
            files[SOURCE].present = 0;
            fault.at = cut.at = NEVER;
            out_previous = STALLED;
            boot();
            expect("frozen with a copy pending", 0, 1, 1, 1);
            expect_journal(0, 2);
            clean_boot();
            expect("still missing stick after freeze", 0, 0, 1, 0);
            offer(NEW);
            clean_boot();
            expect("resume after freeze", 2, 0, 1, 1);
            expect_journal(new_slot, 2);
            CHECK(!memcmp(files[SLOT_A + old_slot - 1].disk, book[OLD].image, CAPACITY));
            checked++;
        }

        /* Anything unreadable or doubtful at the time of the freeze: no write. */
        static void (*const doubt[])(void) = {
            current_missing, other_missing, current_torn, other_torn, other_gap,
            other_higher, current_replaced, lg_damaged, slot_damaged, slot_missing,
        };
        for (int path = 0; path <= (int)old; path++)
            for (unsigned d = 0; d < sizeof doubt / sizeof *doubt; d++) {
                freeze(&bases[base], path);
                at_stall = doubt[d];
                boot();
                snprintf(scenario, sizeof scenario, "doubt %u base=%d path=%d", d, base, path);
                CHECK(seen.lg == (doubt[d] != lg_damaged) && seen.writes == writes_at_stall);
                checked++;
            }

        for (int path = 0; path <= (int)old; path++) {
            static struct { enum Op op; int file; DWORD size; } plan[2048];
            freeze(&bases[base], path);
            boot();
            unsigned total = calls, from = calls_at_stall, first_write = from;
            CHECK(total < sizeof trace / sizeof *trace);
            for (unsigned n = 0; n < total; n++)
                plan[n].op = trace[n].op, plan[n].file = trace[n].file, plan[n].size = trace[n].size;
            while (first_write < total && plan[first_write].op != WRITE)
                first_write++;
            CHECK(first_write < total && plan[first_write].file <= PAGE_B);

            /* Any failing read between the freeze and the write cancels the write. */
            for (unsigned n = from; n < first_write; n++) {
                if (plan[n].op == OPEN && plan[n].file <= PAGE_B && n > first_write - 4)
                    continue; /* save() opening its page: the write itself has begun */
                for (enum Fault kind = F_FAIL; kind < F_DROP; kind++) {
                    int fits = plan[n].op == OPEN || plan[n].op == CLOSE ? kind == F_FAIL :
                               plan[n].op == SIZE ? kind == F_FAIL || kind == F_HIGH :
                               plan[n].op == READ && kind != F_HIGH;
                    if (!fits)
                        continue;
                    freeze(&bases[base], path);
                    fault.at = n;
                    fault.kind = kind;
                    boot();
                    snprintf(scenario, sizeof scenario, "freeze fault base=%d path=%d %u/%d",
                             base, path, n, kind);
                    /* The last page open and size check belong to the write attempt. */
                    CHECK(seen.lg == (plan[n].file != LGCOPY) && seen.writes == writes_at_stall);
                    checked++;
                }
            }
            /* Power cut while LG is being recorded: the new slot or LG, nothing else. */
            for (unsigned n = from; n < total; n++) {
                DWORD last = plan[n].op == WRITE ? sizeof(Journal) : 0;
                for (DWORD k = 0; k <= last; k += k < last && k + 16 > last ? last - k : 16)
                    for (int how = LOSE; how <= (plan[n].op == WRITE ? TORN : KEEP); how++) {
                        if (plan[n].op == WRITE && how == KEEP)
                            continue; /* same medium as TORN for a one-sector record */
                        freeze(&bases[base], path);
                        cut.at = n;
                        cut.how = how;
                        cut.bytes = k;
                        boot();
                        snprintf(scenario, sizeof scenario, "freeze cut base=%d path=%d %u/%d/%u",
                                 base, path, n, how, (unsigned)k);
                        committed_intact();
                        clean_boot();
                        DWORD selected = path ? 1 : 2;
                        CHECK(!seen.trial && !seen.writes && seen.lg);
                        CHECK(!seen.previous || seen.previous == selected);
                        if (seen.previous) { /* freezes again: can it still be recorded? */
                            out_watch = STALLED;
                            at_stall = NULL;
                            boot();
                            CHECK(seen.writes && seen.lg);
                            expect_journal(0, selected);
                            clean_boot();
                            expect("LG after repeat freeze", 0, 0, 1, 0);
                            if (plan[n].op == WRITE && how == TORN && k > 0)
                                retried++;
                        }
                        checked++;
                        if (k == last)
                            break;
                    }
            }
        }
    }
    printf("freeze: %lu doubtful, faulted or interrupted cases OK\n", checked);
    CHECK(retried > 0);
    printf("freeze: %lu partial LG records recovered on repeat freeze\n", retried);
}

static void keys(void)
{
    signer = EVP_PKEY_Q_keygen(NULL, NULL, "RSA", (size_t)2048);
    stranger = EVP_PKEY_Q_keygen(NULL, NULL, "RSA", (size_t)2048);
    CHECK(signer && stranger);
    BIGNUM *n = NULL;
    CHECK(EVP_PKEY_get_bn_param(signer, OSSL_PKEY_PARAM_RSA_N, &n) == 1);
    CHECK(BN_bn2binpad(n, issuer, 256) == 256);
    BN_free(n);
}

int main(void)
{
    for (int i = 0; i < FILES; i++) {
        files[i].cache = malloc(BIG);
        files[i].disk = malloc(BIG);
        CHECK(files[i].cache && files[i].disk);
    }
    fault.at = cut.at = NEVER;
    keys();
    build_bases();
    launch_outcomes();
    lg_copy_invalid();
    targets_and_system();
    damaged_active_slot();
    bad_sources();
    journals();
    stalls();
    restore_and_replay();
    printf("directed: %lu restore cuts, %lu rejected inputs OK\n", cuts, tampers);
    /* QUICK=1 keeps the directed cases; JOBS limits the exhaustive workers (default 2). */
    const char *env = getenv("JOBS");
    int jobs = env && atoi(env) > 0 ? atoi(env) : 2, children = 0, failed = 0;
    for (int n = 0; !getenv("QUICK") && n < 3 * BASES; n++) {
        static void (*const campaign[])(int) = {power_cuts, double_cuts, storage_faults};
        if (children == jobs) {
            int status = 0;
            CHECK(wait(&status) > 0);
            failed |= !WIFEXITED(status) || WEXITSTATUS(status);
            children--;
        }
        int base = n % BASES;
        fflush(stdout);
        pid_t child = fork();
        CHECK(child >= 0);
        if (!child) {
            cuts = 0; /* the directed cases already counted theirs */
            campaign[n / BASES](base);
            printf("base %d: %lu power cuts, %lu double cuts, %lu storage faults OK\n",
                   base, cuts, doubles, faults_run);
            if (lg_silent)
                printf("note: base %d, %lu LG-copy faults left the confirmed slot unlaunched\n",
                       base, lg_silent);
            exit(0);
        }
        children++;
    }
    while (children--) {
        int status = 0;
        CHECK(wait(&status) > 0);
        failed |= !WIFEXITED(status) || WEXITSTATUS(status);
    }
    CHECK(!failed);
    return 0;
}
