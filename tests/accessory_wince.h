/* SPDX-License-Identifier: MIT */
#pragma once
#include <windows.h>

typedef BOOL (*AccessorySession)(HANDLE);
BOOL run_accessory(AccessorySession session);
BOOL check_stick(void);
