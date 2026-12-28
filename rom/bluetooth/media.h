/* SPDX-License-Identifier: MIT
 * Offline synthetic phone media: A2DP SBC source (1 kHz tone) and AVRCP target.
 * One session, no radio. The caller owns L2CAP and SDP.
 */
#ifndef MEDIANAV_BT_MEDIA_H
#define MEDIANAV_BT_MEDIA_H

#include <stddef.h>
#include <stdint.h>

/* Both AVDTP channels use PSM 0x19: signalling first, then the media transport. */
enum { MEDIA_SIGNALLING, MEDIA_STREAM, MEDIA_CONTROL /* AVCTP, PSM 0x17 */ };

/* Forget the session. Call on ACL loss or when the signalling channel closes. */
void media_reset(void);
/* The channel is configured in both directions and can carry data. */
void media_open(unsigned channel);
/* p is one complete L2CAP payload. Invalid packets are ignored. */
void media_receive(unsigned channel, const uint8_t *p, size_t n);
/* Call at least every 5 ms with the milliseconds elapsed since boot. */
void media_tick(unsigned ms);

/* Provided by the caller: send one L2CAP payload (n <= 302). Must not call back into this module. */
extern void media_send(unsigned channel, const uint8_t *p, size_t n);
/*
 * Provided by the caller: open an outbound L2CAP channel. Repeated every 2 s until it opens,
 * so ignore it while the phone is not bonded or the channel is already pending or open.
 */
extern void media_connect(unsigned channel);

#endif
