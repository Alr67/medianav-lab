/* SPDX-License-Identifier: MIT */
/* Disposable CE guest only. Never write into an existing producer's mapping. */
#include <windows.h>
#include <string.h>
#include "micom_radio.h"

typedef struct {
    HANDLE process, thread;
    DWORD process_id, thread_id;
} ProcessInfo;
IMPORT int CreateProcessW(const wchar_t *, wchar_t *, void *, void *, int,
                          unsigned, void *, const wchar_t *, void *, ProcessInfo *);

static int exercise(BYTE *map)
{
    RadioStation station;
    map[8] = 0x20;
    map[9] = 0x93;
    map[10] = 0x01; /* 103200 kHz */
    map[0xa8c] = 1;
    memcpy(map + 0xa97, "Rivage  ", 8);
    static const char message[] = "Le journal de la r\x82gion";
    memcpy(map + 0xaa3, message, sizeof message);
    if (micom_radio_read(&station, NULL) != MICOM_FM || station.khz != 103200 ||
        memcmp(station.ps, "Rivage", 7) ||
        memcmp(station.text, "Le journal de la région", sizeof "Le journal de la région"))
        return 3;
    NKDbgPrintfW(L"LAB RADIO first\n");
    Sleep(3200);

    static const char weather[] = "M\x82t\x82o : soleil ce matin, quelques nuages en fin de journ\x82" "e.";
    memcpy(map + 0xaa3, weather, sizeof weather);
    NKDbgPrintfW(L"LAB RADIO weather\n");
    Sleep(3200);

    map[0xa8c] = 0;
    if (micom_radio_read(&station, NULL) != MICOM_FM || station.khz != 103200 ||
        station.ps[0] || station.text[0] || map[0xa97] != 'R')
        return 4;
    NKDbgPrintfW(L"LAB RADIO fallback\n");
    Sleep(3200);

    memset(map + 0xaa3, 'W', 64);
    memset(map + 0xa97, 'W', 8);
    DWORD frequency = 107950;
    memcpy(map + 8, &frequency, sizeof frequency);
    map[0xa8c] = 1;
    NKDbgPrintfW(L"LAB RADIO long\n");
    Sleep(3200);

    map[4] = 1;
    if (micom_radio_read(&station, NULL) != MICOM_UNAVAILABLE || station.khz)
        return 5;
    map[4] = 0;
    return 0;
}

static int check(void)
{
    RadioStation station;
    if (micom_radio_read(&station, NULL) != MICOM_UNAVAILABLE || station.khz)
        return 1;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                        0, MICOM_SIZE, L"MgrMcmShm");
    BYTE *data = mapping && GetLastError() != ERROR_ALREADY_EXISTS
        ? MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, MICOM_SIZE) : NULL;
    int result = data ? exercise(data) : 2;
    if (data)
        UnmapViewOfFile(data);
    if (mapping)
        CloseHandle(mapping);
    Sleep(200); /* Let any in-flight dashboard poll release its read handle. */
    if (micom_radio_read(&station, NULL) != MICOM_UNAVAILABLE || station.khz || station.ps[0] || station.text[0])
        return 6;
    return result;
}

int WinMain(HANDLE instance, HANDLE previous, WCHAR *command, int show)
{
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;
    ProcessInfo child;
    if (!CreateProcessW(L"\\Storage Card\\System\\ReadFM.exe", NULL, NULL, NULL, 0, 0, NULL, NULL, NULL, &child)) {
        NKDbgPrintfW(L"LAB RADIO FAIL launch\n");
        return 7;
    }
    CloseHandle(child.thread);
    NKDbgPrintfW(L"LAB RADIO waiting\n");
    Sleep(4000);
    int result = check();
    if (result)
        NKDbgPrintfW(L"LAB RADIO FAIL check %d\n", result);
    else {
        NKDbgPrintfW(L"LAB RADIO missing\n");
        if (WaitForSingleObject(child.process, 10000) == 0)
            NKDbgPrintfW(L"LAB RADIO OK\n");
        else
            result = 8;
    }
    CloseHandle(child.process);
    return result;
}
