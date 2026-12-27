/* SPDX-License-Identifier: MIT */
#pragma once
#include <windows.h>
#define AAU_STICK L"\\MD"
#define AAU_DLL L"\\Temp\\aa\\rtaausb.dll"
/* The stock USB stack has settled after a plug or unplug by then. */
#define AAU_SETTLE_MS 4000

typedef BOOL (*AccessoryTask)(HANDLE);
BOOL with_accessory_driver(AccessoryTask task);
int accessory_attached(HANDLE device); /* AAU_PORT_* */
BOOL start_accessory(HANDLE device);
int connect_accessory(HANDLE device, DWORD timeout);
BOOL stop_accessory(HANDLE device);
BOOL read_stick(void);
