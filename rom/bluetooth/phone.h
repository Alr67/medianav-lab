/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void phone_reset(void);
void phone_scan(unsigned mode);
bool phone_command(const uint8_t *cmd, size_t length);
void phone_acl(const uint8_t *packet, size_t length);
void controller_send(unsigned channel, const uint8_t *p, size_t length);
void phone_control(uint8_t command);
void phone_tick(unsigned ms);
