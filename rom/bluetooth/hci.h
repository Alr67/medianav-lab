/* SPDX-License-Identifier: MIT
 * Offline simulated classic Bluetooth HCI controller. No radio, no links, no pairing.
 */
#ifndef MEDIANAV_BT_HCI_H
#define MEDIANAV_BT_HCI_H

#include <stddef.h>
#include <stdint.h>

/* Reported as HCI revision; CSR hosts read it as the firmware build id, so keep BCCMD consistent. */
#define HCI_CSR_BUILD 0x0c5c
/* 00:00:5E:00:53:01 (IANA documentation range), least significant byte first. */
#define HCI_BD_ADDR { 0x01, 0x53, 0x00, 0x5e, 0x00, 0x00 }

/* Restore power-on settings, as HCI_Reset does. */
void hci_reset(void);

/*
 * cmd is an HCI command packet (opcode, parameter length, parameters) without H4 indicator.
 * Writes one Command Complete or Command Status event and returns its size,
 * or 0 if cmd is too short to carry a command header.
 */
size_t hci_command(const uint8_t *cmd, size_t length, uint8_t event[257]);

#endif
