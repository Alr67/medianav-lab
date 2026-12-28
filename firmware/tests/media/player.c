/* SPDX-License-Identifier: MIT */
/* Format check, track list and player against a fake stick and a fake filter graph. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <local_audio.c>

/* Stick. */

typedef struct {
    char name[300]; /* Path below the stick root. */
    DWORD attributes;
    uint8_t bytes[2048];
    uint32_t size;
} File;

static File stick[300];
static int files, present, found_at, open_files, fail_read, searching, endless;
static char folder[300]; /* Of the open search, with its trailing backslash. */
static uint32_t position;
static File *opened;
static int stopped, deferred, thread_open, event_open, fail_create;
static enum { HEALTHY, ROOT_ERROR, BAD_OPEN, BAD_NEXT, BAD_CLOSE } directory_error;

/* A delayed worker lets a test unplug and replace a stick before collection. */
HANDLE CreateEventW(void *security, int manual, int initial, LPCTSTR name)
{
    assert(!security && manual && !initial && !name && !event_open);
    stopped = 0;
    event_open = 1;
    return &event_open;
}
BOOL SetEvent(HANDLE h)
{
    assert(h == &event_open && event_open);
    stopped = 1;
    return 1;
}
HANDLE CreateThread(void *security, DWORD stack, DWORD (*proc)(LPVOID), LPVOID arg, DWORD flags, DWORD *id)
{
    assert(!security && !stack && proc == walk && arg == &event_open && !flags && !id && !thread_open);
    if (fail_create)
        return NULL;
    thread_open = 1;
    return &thread_open;
}
DWORD WaitForSingleObject(HANDLE h, DWORD timeout)
{
    if (h == &event_open) {
        assert(event_open && !timeout);
        return stopped ? 0 : WAIT_TIMEOUT;
    }
    assert(h == &thread_open && thread_open);
    if (deferred && !timeout)
        return WAIT_TIMEOUT;
    return walk(&event_open);
}
DWORD GetLastError(void)
{
    if ((!folder[0] && directory_error == ROOT_ERROR) ||
        (!strcmp(folder, "bad\\") && (directory_error == BAD_OPEN || directory_error == BAD_NEXT)))
        return 1117;
    return ERROR_NO_MORE_FILES;
}

static int list_stick(void)
{
    local_audio_scan();
    collect_scan(0);
    assert(!event_open && !thread_open && !status.scanning);
    return status.count;
}

HANDLE FindFirstFileW(LPCTSTR pattern, FindData *out)
{
    assert(!searching && !memcmp(pattern, L"\\MD\\", 8));
    int length = 0;
    while (pattern[4 + length]) {
        assert(length < 251);
        folder[length] = (char)pattern[4 + length];
        ++length;
    }
    assert(length && folder[length - 1] == '*');
    folder[length - 1] = 0;
    if (directory_error == BAD_OPEN && !strcmp(folder, "bad\\"))
        return INVALID_HANDLE_VALUE;
    found_at = 0;
    if (!FindNextFileW(NULL, out))
        return INVALID_HANDLE_VALUE;
    searching = 1;
    return (HANDLE)stick;
}
BOOL FindNextFileW(HANDLE search, FindData *out)
{
    (void)search;
    size_t skip = strlen(folder);
    const char *name = endless ? "endless.txt" : NULL;
    memset(out, 0, sizeof *out);
    for (; !name && found_at < files; ++found_at)
        if (!strncmp(stick[found_at].name, folder, skip) && !strchr(stick[found_at].name + skip, '\\')) {
            name = stick[found_at].name + skip;
            out->attributes = stick[found_at].attributes;
        }
    if (!name)
        return 0;
    for (int i = 0; name[i]; ++i)
        out->name[i] = (unsigned char)name[i];
    return 1;
}
BOOL FindClose(HANDLE search)
{
    assert(search == stick && searching);
    searching = 0;
    return directory_error != BAD_CLOSE || strcmp(folder, "bad\\") != 0;
}
HANDLE CreateFileW(LPCTSTR path, DWORD a, DWORD b, void *c, DWORD d, DWORD e, HANDLE g)
{
    (void)a, (void)b, (void)c, (void)d, (void)e, (void)g;
    assert(path[0] == '\\' && path[1] == 'M' && path[2] == 'D' && path[3] == '\\');
    for (int f = 0; present && f < files; ++f) {
        int i = 0;
        while (stick[f].name[i] && path[4 + i] == (unsigned char)stick[f].name[i])
            ++i;
        if (!stick[f].name[i] && !path[4 + i]) {
            assert(!(stick[f].attributes & 0x10));
            opened = &stick[f];
            position = 0;
            ++open_files;
            return opened;
        }
    }
    return INVALID_HANDLE_VALUE;
}
DWORD GetFileSize(HANDLE h, DWORD *high) { (void)h, (void)high; return opened->size; }
DWORD SetFilePointer(HANDLE h, LONG to, LONG *high, DWORD from)
{
    (void)h, (void)high, (void)from;
    return position = (uint32_t)to;
}
BOOL ReadFile(HANDLE h, LPVOID out, DWORD size, DWORD *count, LPVOID overlapped)
{
    (void)h, (void)overlapped;
    if (!present || fail_read)
        return 0;
    *count = position >= opened->size ? 0 : opened->size - position < size ? opened->size - position : size;
    memcpy(out, opened->bytes + position, *count);
    position += *count;
    return 1;
}
BOOL CloseHandle(HANDLE h)
{
    if (h == &thread_open || h == &event_open) {
        assert(*(int *)h);
        *(int *)h = 0;
    } else {
        assert(h == opened && open_files > 0);
        --open_files;
    }
    return 1;
}
DWORD GetFileAttributesW(LPCTSTR path) { (void)path; return present ? 0x10 : 0xffffffffu; }
static DWORD ticks = 12345;
DWORD GetTickCount(void) { return ticks; }

/* Filter graph. One object per interface; live counts unreleased references. */

typedef struct { void **methods; } Object;
static int live, running, paused, queries, failing_query = -1, completion;
static int32_t create_result, render_result, run_result;
static int64_t media_length, media_position;

static uint32_t fake_release(void *self) { (void)self; assert(live > 0); return (uint32_t)--live; }
static int32_t fake_run(void *self) { (void)self; running = 1; paused = 0; return run_result; }
static int32_t fake_pause(void *self) { (void)self; paused = 1; return 1; /* S_FALSE */ }
static int32_t fake_stop(void *self) { (void)self; running = paused = 0; return 0; }
static int32_t fake_wait(void *self, int32_t timeout, int32_t *code)
{
    (void)self;
    assert(running && !paused && !timeout);
    *code = completion;
    return completion ? 0 : (int32_t)0x80004004;
}
static int32_t fake_duration(void *self, int64_t *out) { (void)self; *out = media_length; return 0; }
static int32_t fake_position(void *self, int64_t *out) { (void)self; *out = media_position; return 0; }

static void *control_methods[16] = {[2] = (void *)fake_release, [7] = (void *)fake_run,
                                    [8] = (void *)fake_pause, [9] = (void *)fake_stop};
static void *event_methods[16] = {[2] = (void *)fake_release, [9] = (void *)fake_wait};
static void *seeking_methods[16] = {[2] = (void *)fake_release, [10] = (void *)fake_duration,
                                    [12] = (void *)fake_position};
static Object control_object = {control_methods}, event_object = {event_methods},
              seeking_object = {seeking_methods};

static int32_t fake_query(void *self, const void *iid, void **out)
{
    (void)self;
    if (queries++ == failing_query)
        return (int32_t)0x80004002;
    uint32_t first = *(const uint32_t *)iid;
    *out = first == 0x56a868b1 ? &control_object : first == 0x56a868b6 ? &event_object : &seeking_object;
    ++live;
    return 0;
}
static int32_t fake_render(void *self, const wchar_t *path, const wchar_t *playlist)
{
    (void)self, (void)path, (void)playlist;
    completion = 0;
    media_position = 0;
    return render_result;
}
static void *graph_methods[16] = {[0] = (void *)fake_query, [2] = (void *)fake_release,
                                  [13] = (void *)fake_render};
static Object graph_object = {graph_methods};

int32_t CoInitializeEx(void *reserved, DWORD model) { (void)reserved, (void)model; return 0; }
int32_t CoCreateInstance(const void *class, void *outer, DWORD context, const void *iid, void **out)
{
    (void)class, (void)outer, (void)context, (void)iid;
    if (create_result < 0)
        return create_result;
    assert(!live);
    queries = 0;
    *out = &graph_object;
    ++live;
    return 0;
}

/* Synthetic files. */

static const uint8_t asf_bytes_header[16] = {0x30, 0x26, 0xb2, 0x75, 0x8e, 0x66, 0xcf, 0x11,
                                             0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c};
static const uint8_t asf_bytes_stream[16] = {0x91, 0x07, 0xdc, 0xb7, 0xb7, 0xa9, 0xcf, 0x11,
                                             0x8e, 0xe6, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65};
static const uint8_t asf_bytes_audio[16] = {0x40, 0x9e, 0x69, 0xf8, 0x4d, 0x5b, 0xcf, 0x11,
                                            0xa8, 0xfd, 0x00, 0x80, 0x5f, 0x5c, 0x44, 0x2b};
static const uint8_t asf_bytes_video[16] = {0xc0, 0xef, 0x19, 0xbc, 0x4d, 0x5b, 0xcf, 0x11,
                                            0xa8, 0xfd, 0x00, 0x80, 0x5f, 0x5c, 0x44, 0x2b};

static void put32(uint8_t *out, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out[i] = (uint8_t)(value >> (8 * i));
}
static File *add(const char *name, uint32_t size)
{
    assert(files < (int)(sizeof stick / sizeof *stick) && strlen(name) < sizeof stick->name);
    File *f = &stick[files++];
    *f = (File){.size = size};
    strcpy(f->name, name);
    return f;
}
static void add_folder(const char *name, DWORD hidden_or_system)
{
    add(name, 0)->attributes = 0x10 | hidden_or_system;
}
static void make_wav(File *f)
{
    memcpy(f->bytes, "RIFF\0\0\0\0WAVEfmt \20\0\0\0\1\0\1\0", 24);
    put32(f->bytes + 4, f->size - 8);
    put32(f->bytes + 24, 8000);
    put32(f->bytes + 28, 8000);
    memcpy(f->bytes + 32, "\1\0\10\0data", 8);
    put32(f->bytes + 40, f->size - 44);
}
/* MPEG-1 layer III, 128 kbit/s, 44100 Hz: 417-byte frames. */
static void make_mp3(File *f, uint32_t at)
{
    for (; at + 4 <= f->size; at += 417)
        memcpy(f->bytes + at, "\xff\xfb\x90\x00", 4);
}
static void make_wma(File *f)
{
    uint8_t *b = f->bytes;
    memcpy(b, asf_bytes_header, 16);
    put32(b + 16, 30 + 106);
    memcpy(b + 30, asf_bytes_stream, 16);
    put32(b + 46, 106);
    memcpy(b + 54, asf_bytes_audio, 16);
    put32(b + 30 + 64, 28);
    b[30 + 78] = 0x61, b[30 + 79] = 1, b[30 + 80] = 2;
    put32(b + 30 + 82, 44100);
    put32(b + 30 + 86, 16000);
    put32(b + 30 + 90, 1487); /* Block alignment, then no bit depth. */
    b[30 + 94] = 10;
}

static int read_memory(void *context, uint32_t offset, void *out, uint32_t size)
{
    const File *f = context;
    assert(offset <= f->size && size <= f->size - offset);
    memcpy(out, f->bytes + offset, size);
    return 1;
}
static int read_fails(void *context, uint32_t offset, void *out, uint32_t size)
{
    (void)context, (void)offset, (void)out, (void)size;
    return 0;
}
static enum FormatResult checked(File *f) { return format_check(read_memory, f, f->size); }

static void formats(void)
{
    File f = {.size = 1000};
    make_wav(&f);
    assert(checked(&f) == FORMAT_OK);
    assert(format_check(read_fails, &f, f.size) == FORMAT_IO_ERROR);
    f.bytes[20] = 3; /* Floating point. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    static const uint8_t extensible_pcm[24] = {22, 0, 16, 0, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0x10, 0,
                                               0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    f.bytes[16] = 40, f.bytes[20] = 0xfe, f.bytes[21] = 0xff, f.bytes[34] = 16;
    f.bytes[32] = 2;
    memcpy(f.bytes + 36, extensible_pcm, sizeof extensible_pcm);
    memcpy(f.bytes + 60, "data", 4);
    put32(f.bytes + 64, f.size - 68);
    assert(checked(&f) == FORMAT_OK);
    f.bytes[44] = 3; /* Extensible floating point. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);

    f = (File){.size = 1000};
    make_wav(&f);
    put32(f.bytes + 4, f.size - 7); /* RIFF one byte past the file. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wav(&f);
    put32(f.bytes + 40, f.size - 43); /* Data one byte past the file. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    put32(f.bytes + 40, 0); /* Empty data. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    put32(f.bytes + 40, 955); /* An odd length is whole 8-bit mono blocks. */
    assert(checked(&f) == FORMAT_OK);
    f.bytes[32] = 2, f.bytes[34] = 16; /* But not whole 16-bit ones. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    put32(f.bytes + 40, 954);
    assert(checked(&f) == FORMAT_OK);
    f.bytes[32] = 4; /* Block alignment that contradicts the format. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    f.bytes[32] = 0;
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wav(&f);
    put32(f.bytes + 28, 0); /* No byte rate. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);

    f = (File){.size = 1000};
    make_wav(&f);
    f.bytes[16] = 50, f.bytes[20] = 2, f.bytes[34] = 4; /* ADPCM, 256-byte blocks. */
    f.bytes[32] = 0, f.bytes[33] = 1;
    memcpy(f.bytes + 36, "\40\0\364\1\7\0\0\0", 8); /* 32 bytes: 500 samples, 7 pairs. */
    memcpy(f.bytes + 70, "data", 4);
    put32(f.bytes + 74, 768);
    assert(checked(&f) == FORMAT_OK);
    put32(f.bytes + 74, 769);
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    put32(f.bytes + 74, 768);
    static const uint8_t bad_adpcm[][2] = {{36, 31}, {36, 33}, {38, 0}, {40, 0}, {40, 6}, {40, 8}};
    for (unsigned i = 0; i < sizeof bad_adpcm / sizeof *bad_adpcm; ++i) {
        File bad = f;
        bad.bytes[bad_adpcm[i][0]] = bad_adpcm[i][1];
        if (bad_adpcm[i][0] == 38)
            bad.bytes[39] = 0; /* No samples per block. */
        assert(checked(&bad) == FORMAT_UNSUPPORTED);
    }
    f.bytes[16] = 16; /* No extension. */
    memcpy(f.bytes + 36, "data", 4);
    put32(f.bytes + 40, 768);
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    f = (File){.size = 1000};
    make_wav(&f);
    memcpy(f.bytes + 36, "LIST\3\0\0\0abc\0data", 16); /* Odd chunk and its padding. */
    put32(f.bytes + 52, f.size - 56);
    assert(checked(&f) == FORMAT_OK);
    memcpy(f.bytes + 48, "JUNK", 4); /* No data chunk. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wav(&f);
    memcpy(f.bytes + 12, "data\4\0\0\0", 8); /* Data before fmt. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wav(&f);
    put32(f.bytes + 16, 0xfffffff0u); /* fmt chunk longer than the file. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    memcpy(f.bytes + 12, "JUNK", 4);
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    memcpy(f.bytes + 8, "AVI ", 4);
    assert(checked(&f) == FORMAT_UNSUPPORTED);

    f = (File){.size = 1000};
    make_mp3(&f, 0);
    assert(checked(&f) == FORMAT_OK);
    f.size = 300; /* Cut inside the first frame. */
    assert(checked(&f) == FORMAT_OK);
    f.size = 1000;
    f.bytes[417] = 0; /* No second frame. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    memcpy(f.bytes + 417, "TAG", 3);
    assert(checked(&f) == FORMAT_OK);
    memcpy(f.bytes, "\xff\xf1\x50\x80", 4); /* ADTS AAC. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);

    f = (File){.size = 1000};
    memcpy(f.bytes, "ID3\3\0\0\0\0\1\0", 10); /* 128 bytes of tag, then padding. */
    make_mp3(&f, 150);
    assert(checked(&f) == FORMAT_OK);
    f.bytes[6] = 0x7f;
    assert(checked(&f) == FORMAT_UNSUPPORTED);

    f = (File){.size = 1000};
    make_wma(&f);
    assert(checked(&f) == FORMAT_OK);
    f.bytes[30 + 78] = 0x62; /* WMA Pro. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    f.bytes[30 + 78] = 0x61;
    static const uint32_t bad_rates[] = {0, 7999, 48001, 0xffffffffu};
    for (unsigned i = 0; i < sizeof bad_rates / sizeof *bad_rates; ++i) {
        put32(f.bytes + 30 + 82, bad_rates[i]);
        assert(checked(&f) == FORMAT_UNSUPPORTED);
    }
    make_wma(&f);
    put32(f.bytes + 30 + 90, 0); /* No block alignment. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wma(&f);
    put32(f.bytes + 46, 95); /* Too short for a WAVEFORMATEX. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wma(&f);
    put32(f.bytes + 30 + 86, 0); /* No byte rate. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wma(&f);
    /* Below a WAVEFORMATEX, below its extension, past the object. */
    static const uint32_t bad_lengths[] = {0, 17, 27, 29, 0xffffffffu};
    for (unsigned i = 0; i < sizeof bad_lengths / sizeof *bad_lengths; ++i) {
        put32(f.bytes + 30 + 64, bad_lengths[i]);
        assert(checked(&f) == FORMAT_UNSUPPORTED);
    }
    make_wma(&f);
    memcpy(f.bytes + 54, asf_bytes_video, 16);
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wma(&f);
    put32(f.bytes + 16, 800); /* A video type hidden further in the header, across two reads. */
    memcpy(f.bytes + 30 + 505, asf_bytes_video, 16);
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    make_wma(&f);
    put32(f.bytes + 46, 0); /* An object that does not advance. */
    assert(checked(&f) == FORMAT_UNSUPPORTED);

    f = (File){.size = 1000};
    assert(checked(&f) == FORMAT_UNSUPPORTED);
    f.size = 0;
    assert(checked(&f) == FORMAT_UNSUPPORTED);
}

static void names(void)
{
    static Library list;
    library_clear(&list);
    assert(library_add(&list, (const uint16_t *)L"\u00e9t\u00e9 \u4e00.Mp3"));
    assert(!strcmp(library_track(&list, 0)->title, "\xc3\xa9t\xc3\xa9 ?"));
    assert(library_add(&list, (const uint16_t *)L"a.WMA") && library_add(&list, (const uint16_t *)L"b.wav"));
    static const wchar_t *const refused[] = {L"._a.mp3", L"wav", L".mp3", L"a.m4a", L"a.aac", L"a.avi",
                                             L"d/a.mp3", L"\\a.mp3", L"d\\", L"d\\\\a.mp3",
                                             L"..\\a.mp3", L"d\\..\\a.mp3", L".d\\a.mp3", L"d\\._a.mp3"};
    for (unsigned i = 0; i < sizeof refused / sizeof *refused; ++i)
        assert(!library_add(&list, (const uint16_t *)refused[i]));

    /* Root first, then each folder ahead of its own subfolders and of longer names. */
    static const wchar_t *const unsorted[] = {L"A B\\a.mp3", L"a\\z\\a.mp3", L"A\\z.mp3", L"z.mp3",
                                              L"A\\b.mp3"};
    static const char *const titles[] = {"z", "b (A)", "z (A)", "a (z)", "a (A B)"};
    library_clear(&list);
    for (int i = 0; i < 5; ++i)
        assert(library_add(&list, (const uint16_t *)unsorted[i]));
    for (int i = 0; i < 5; ++i)
        assert(!strcmp(library_track(&list, i)->title, titles[i]));

    uint16_t longest[64] = {0};
    for (int i = 0; i < 50; ++i)
        longest[i] = 0xe9;
    memcpy(longest + 50, L".wav", 10);
    library_clear(&list);
    assert(library_add(&list, longest) && strlen(library_track(&list, 0)->title) == 46);

    library_clear(&list);
    for (int i = 0; i < LIBRARY_TRACKS + 1; ++i) {
        uint16_t n[] = {(uint16_t)('a' + i / 26), (uint16_t)('a' + i % 26), '.', 'm', 'p', '3', 0};
        assert(library_add(&list, n) == (i < LIBRARY_TRACKS));
    }
    assert(list.partial);
    /* A full list keeps the first ones in order, whatever order they come in. */
    library_clear(&list);
    assert(!list.partial);
    for (int i = LIBRARY_TRACKS; i >= 0; --i) {
        uint16_t n[] = {(uint16_t)('a' + i / 26), (uint16_t)('a' + i % 26), '.', 'm', 'p', '3', 0};
        assert(library_add(&list, n));
    }
    assert(list.partial && list.count == LIBRARY_TRACKS && !strcmp(library_track(&list, 0)->title, "aa") &&
           !strcmp(library_track(&list, LIBRARY_TRACKS - 1)->title, "ex"));
    list.current = 7;
    library_shuffle(&list, 1, 99);
    int seen[LIBRARY_TRACKS] = {0};
    for (int i = 0; i < list.count; ++i)
        assert(!seen[list.order[i]]++);
    assert(list.order[0] == 7);
}

static void complete(void)
{
    completion = 1;
    local_audio_tick(1);
}

static void stopped_with(int error)
{
    assert(status.state == LOCAL_STOPPED && status.error == error && !live && !open_files);
}

static void player(void)
{
    assert(list_stick() == 0 && status.error == LOCAL_NO_MEDIA);
    local_audio_toggle();
    local_audio_skip(1);
    local_audio_play(0);
    assert(status.state == LOCAL_STOPPED);
    present = 1;
    assert(local_audio_tick(1) && status.error == LOCAL_NO_TRACKS);
    make_mp3(add("b.mp3", 1000), 0);
    make_wav(add("a.wav", 1000));
    make_wma(add("c.wma", 1000));
    add("video.avi", 100);
    ticks += 1999;
    assert(!local_audio_tick(1));
    ++ticks;
    assert(local_audio_tick(1) && status.count == 3 && !strcmp(local_audio_title(0), "a") && !*local_audio_title(3));

    /* Play, position, pause, resume, natural advance to the end. */
    media_length = 2500 * 10000;
    local_audio_play(0);
    assert(status.state == LOCAL_PLAYING && status.duration_ms == 2500 && live == 4 && !open_files);
    assert(local_audio_tick(1) && !local_audio_tick(1));
    media_position = 1200 * 10000;
    assert(local_audio_tick(1) && status.elapsed_ms == 1200);
    local_audio_toggle();
    completion = 1; /* Not asked for while paused. */
    local_audio_tick(1);
    assert(status.state == LOCAL_PAUSED && paused && status.elapsed_ms == 1200);
    completion = 0;
    local_audio_play(-1);
    assert(status.state == LOCAL_PLAYING && !paused);
    media_position = 9000 * 10000;
    local_audio_tick(1);
    assert(status.elapsed_ms == 2500);
    complete();
    assert(status.track == 1 && status.state == LOCAL_PLAYING && live == 4);
    complete();
    complete();
    stopped_with(LOCAL_OK);
    assert(status.track == 0 && !status.duration_ms);

    /* Two hours convert without a 64-bit division. */
    media_length = 7200 * 10000000LL;
    local_audio_play(0);
    assert(status.duration_ms >= 7200000 && status.duration_ms < 7200010);

    /* Repeat one, repeat all, manual wrap. */
    local_audio_set_repeat(LOCAL_REPEAT_ONE);
    local_audio_play(2);
    complete();
    assert(status.track == 2 && status.state == LOCAL_PLAYING);
    local_audio_set_repeat(LOCAL_REPEAT_ALL);
    complete();
    assert(status.track == 0 && status.state == LOCAL_PLAYING);
    local_audio_skip(-1);
    assert(status.track == 2);
    local_audio_skip(1);
    assert(status.track == 0);
    local_audio_stop();
    stopped_with(LOCAL_OK);

    /* An unsupported file is passed over by next and reported when chosen. */
    stick[0].bytes[0] = 0; /* b.mp3 */
    local_audio_play(0);
    local_audio_skip(1);
    assert(status.track == 2 && status.state == LOCAL_PLAYING);
    local_audio_play(1);
    stopped_with(LOCAL_BAD_FILE);
    make_mp3(&stick[0], 0);

    /* Every failure releases the graph. */
    fail_read = 1;
    local_audio_play(0);
    stopped_with(LOCAL_READ_ERROR);
    fail_read = 0;
    create_result = (int32_t)0x80040154;
    local_audio_play(0);
    stopped_with(LOCAL_OUTPUT_ERROR);
    create_result = 0;
    render_result = (int32_t)0x80040111;
    local_audio_play(0);
    stopped_with(LOCAL_BAD_FILE);
    render_result = 0x00040258; /* Audio not rendered. */
    local_audio_play(0);
    stopped_with(LOCAL_OUTPUT_ERROR);
    render_result = 0;
    for (failing_query = 0; failing_query < 3; ++failing_query) {
        local_audio_play(0);
        stopped_with(LOCAL_OUTPUT_ERROR);
    }
    failing_query = -1;
    run_result = (int32_t)0x80004005;
    local_audio_play(0);
    stopped_with(LOCAL_OUTPUT_ERROR);
    run_result = 0;
    local_audio_play(0);
    completion = 3; /* EC_ERRORABORT */
    local_audio_tick(1);
    stopped_with(LOCAL_READ_ERROR);

    /* Pulling the stick while paused releases everything and empties the list. */
    local_audio_play(0);
    local_audio_toggle();
    present = 0;
    assert(local_audio_tick(1) && status.count == 0 && status.track == -1 && !*local_audio_title(0));
    stopped_with(LOCAL_NO_MEDIA);
    present = 1;
    ticks += 2000;
    assert(local_audio_tick(1) && status.count == 3);
    assert(local_audio_tick(0) && !status.count);
    assert(local_audio_tick(1) && status.count == 3);
}

static void folders_on_stick(void)
{
    files = 0;
    present = 1;
    add_folder("System Volume Information", 6);
    add_folder("hidden", 2);
    add_folder(".Trash", 0);
    make_mp3(add("System Volume Information\\no.mp3", 1000), 0);
    make_mp3(add("hidden\\no.mp3", 1000), 0);
    make_mp3(add(".Trash\\no.mp3", 1000), 0);
    add_folder("Artist B", 0);
    add_folder("Artist", 0);
    add_folder("Artist\\Second", 0);
    add_folder("Artist\\First", 0);
    make_mp3(add("Artist B\\other.mp3", 1000), 0);
    make_wav(add("Artist\\Second\\01.wav", 1000));
    make_mp3(add("Artist\\First\\02.mp3", 1000), 0);
    make_wma(add("Artist\\First\\01.wma", 1000));
    make_wav(add("Artist\\single.wav", 1000));
    make_wav(add("root.wav", 1000));

    static const char *const titles[] = {"root", "single (Artist)", "01 (First)", "02 (First)",
                                         "01 (Second)", "other (Artist B)"};
    assert(list_stick() == 6 && !status.partial && !searching);
    for (int i = 0; i < 6; ++i)
        assert(!strcmp(local_audio_title(i), titles[i]));
    /* A nested track plays, and the next one follows within its folder. */
    local_audio_play(2);
    assert(status.state == LOCAL_PLAYING && status.track == 2 && !strcmp(opened->name, "Artist\\First\\01.wma"));
    complete();
    assert(status.track == 3 && !strcmp(opened->name, "Artist\\First\\02.mp3"));
    local_audio_stop();
    stopped_with(LOCAL_OK);

    /* Paths up to the CE limit of 259 characters open; longer ones are reported. */
    char deep[251] = {0}, path[300];
    memset(deep, 'd', 249);
    files = 0;
    add_folder(deep, 0);
    snprintf(path, sizeof path, "%s\\a.mp3", deep);
    make_mp3(add(path, 1000), 0);
    assert(list_stick() == 1 && !status.partial);
    local_audio_play(0);
    assert(status.state == LOCAL_PLAYING);
    local_audio_stop();
    snprintf(path, sizeof path, "%s\\ab.mp3", deep);
    make_mp3(add(path, 1000), 0);
    assert(list_stick() == 1 && status.partial);
    deep[249] = 'd';
    files = 0;
    add_folder(deep, 0);
    assert(list_stick() == 0 && status.partial && status.error == LOCAL_NO_TRACKS);

    /* The folder limit leaves out the last ones, whatever order the stick gives. */
    files = 0;
    for (int i = 129; i >= 0; --i) {
        snprintf(path, sizeof path, "d%03d", i);
        add_folder(path, 0);
        snprintf(path, sizeof path, "d%03d\\a.mp3", i);
        add(path, 1000);
    }
    assert(list_stick() == 127 && status.partial);
    assert(!strcmp(local_audio_title(0), "a (d000)") && !strcmp(local_audio_title(126), "a (d126)"));

    /* The track limit, then removal. */
    files = 0;
    for (int i = 0; i <= LIBRARY_TRACKS; ++i) {
        snprintf(path, sizeof path, "t%03d.mp3", i);
        add(path, 1000);
    }
    assert(local_audio_tick(1));
    assert(list_stick() == LIBRARY_TRACKS && status.partial);
    assert(local_audio_tick(0) && !status.partial);

    /* A directory that never ends still returns. */
    endless = 1;
    assert(list_stick() == 0 && status.partial && !searching);
    endless = 0;

    /* A readable stick without music is not walked again and again. */
    files = 0;
    add("notes.txt", 10);
    assert(local_audio_tick(1) && status.error == LOCAL_NO_TRACKS && !status.partial);
    make_mp3(add("late.mp3", 1000), 0);
    ticks += 2000;
    local_audio_tick(1);
    assert(!status.count && list_stick() == 1);
}

static void background_scan(void)
{
    assert(local_audio_tick(0));
    deferred = 1;
    assert(local_audio_tick(1) && status.scanning && !status.count && thread_open);
    local_audio_scan(); /* A second tap must not start another worker. */
    assert(!*local_audio_title(0));
    local_audio_play(0);
    assert(status.state == LOCAL_STOPPED && !open_files);
    assert(local_audio_tick(0) && stopped && !status.scanning && !status.count);
    files = 0;
    make_wav(add("replacement.wav", 1000));
    local_audio_tick(1);
    assert(stopped && !status.count && !*local_audio_title(0));
    deferred = 0;
    assert(local_audio_tick(1) && status.count == 1 && !strcmp(local_audio_title(0), "replacement"));
    assert(!searching && !thread_open && !event_open);

    add_folder("bad", 0);
    add("bad\\notes.txt", 1);
    add_folder("good", 0);
    make_wav(add("good\\song.wav", 1000));
    for (int fault = BAD_OPEN; fault <= BAD_CLOSE; ++fault) {
        directory_error = fault;
        assert(list_stick() == 2 && status.partial && status.error == LOCAL_OK && !searching);
        assert(!strcmp(local_audio_title(0), "replacement") && !strcmp(local_audio_title(1), "song (good)"));
        local_audio_play(1);
        assert(status.state == LOCAL_PLAYING);
        local_audio_stop();
    }
    directory_error = ROOT_ERROR;
    assert(!list_stick() && status.error == LOCAL_READ_ERROR && !searching);
    directory_error = HEALTHY;
    fail_create = 1;
    assert(!list_stick() && status.error == LOCAL_READ_ERROR);
    fail_create = 0;
    deferred = 1;
    local_audio_scan();
    local_audio_shutdown();
    assert(stopped && !searching && !thread_open && !event_open && !status.scanning);
}

static void empty_stick(void)
{
    files = 0;
    for (int fault = HEALTHY; fault <= ROOT_ERROR; ++fault) {
        local_audio_tick(0);
        directory_error = fault;
        deferred = 0;
        assert(local_audio_tick(1) && status.error == (fault ? LOCAL_READ_ERROR : LOCAL_NO_TRACKS));
        deferred = 1;
        ticks += 2000;
        assert(local_audio_tick(1) && status.scanning);
        deferred = 0;
        assert(local_audio_tick(1) && !status.scanning);
        deferred = 1;
        ticks += 2000;
        assert(!local_audio_tick(1) && !thread_open && !status.scanning);
        deferred = 0;
        directory_error = HEALTHY;
        assert(list_stick() == 0 && status.error == LOCAL_NO_TRACKS);
    }
}

int main(void)
{
    formats();
    names();
    player();
    folders_on_stick();
    background_scan();
    empty_stick();
    puts("local audio: ok");
    return 0;
}
