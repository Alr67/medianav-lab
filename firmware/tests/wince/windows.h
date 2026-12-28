/* SPDX-License-Identifier: MIT */
/* Host stand-in for CE storage and worker APIs. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef uint32_t DWORD;
typedef int32_t LONG;
typedef int BOOL;
typedef uint16_t WCHAR;
typedef const WCHAR *LPCTSTR;
typedef void *HANDLE, *LPVOID;
#define IMPORT
#define GENERIC_READ 0x80000000UL
#define GENERIC_WRITE 0x40000000UL
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define INVALID_HANDLE_VALUE ((HANDLE)-1)
#define WAIT_TIMEOUT 258
#define INFINITE 0xffffffffu
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_NO_MORE_FILES 18
#define ERROR_ALREADY_EXISTS 183

HANDLE CreateFileW(LPCTSTR, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
BOOL CreateDirectoryW(LPCTSTR, void *);
DWORD GetFileSize(HANDLE, DWORD *);
BOOL ReadFile(HANDLE, LPVOID, DWORD, DWORD *, LPVOID);
BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, LPVOID);
BOOL SetEndOfFile(HANDLE);
BOOL FlushFileBuffers(HANDLE);
BOOL CloseHandle(HANDLE);
void NKDbgPrintfW(const wchar_t *, ...);
DWORD GetFileAttributesW(LPCTSTR);
DWORD GetTickCount(void);
DWORD GetLastError(void);
HANDLE CreateEventW(void *, int, int, LPCTSTR);
BOOL SetEvent(HANDLE);
HANDLE CreateThread(void *, DWORD, DWORD (*)(LPVOID), LPVOID, DWORD, DWORD *);
DWORD WaitForSingleObject(HANDLE, DWORD);
