/* SPDX-License-Identifier: MIT
 * Voice link of the offline synthetic phone: HCI signalling for one SCO connection and its test audio.
 * The stock CSR settings (PSKEY_HOSTIO_MAP_SCO_PCM = 1) route the voice to the controller's PCM port,
 * wired to PSC0 (CE wave device 1), so sco_pcm_read/write carry it. HCI SCO data is a fallback.
 */
#ifndef MEDIANAV_BT_SCO_H
#define MEDIANAV_BT_SCO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Forget the link and its counters without telling the host (controller reset, ACL loss). */
void sco_reset(void);
/* The phone asks for audio (Connection Request event) or drops it. */
void sco_open(void);
void sco_close(void);
/* HCI command packet without indicator. True if it concerned the voice link and was answered. */
bool sco_command(const uint8_t *cmd, size_t n);
/* One HCI SCO data packet from the host (BCSP channel 7). */
void sco_receive(const uint8_t *p, size_t n);
/* Absolute clock in milliseconds. Paces HCI SCO data, unused by the PCM route. */
void sco_tick(unsigned ms);

/* PCM port, 8 kHz, two S16LE slots per frame, n in bytes. */
/* Phone to car: fills the test tone and returns true while connected, else leaves p untouched. */
bool sco_pcm_read(uint8_t *p, size_t n);
/* Car to phone: only counted while connected. */
void sco_pcm_write(const uint8_t *p, size_t n);

#endif
