/* SPDX-License-Identifier: MIT */
#pragma once
#include <windows.h>

typedef BOOL (*AccessorySession)(HANDLE);
BOOL run_accessory(AccessorySession session);
BOOL stop_accessory(HANDLE device);
BOOL wait_for_detach(HANDLE device);
BOOL check_stick(void);
