/* SPDX-License-Identifier: MIT
 * Offline synthetic phone: RFCOMM responder and Hands-Free Audio Gateway service level connection.
 * One session, one synthetic incoming call (voice link in sco.h), no radio.
 */
#ifndef MEDIANAV_BT_HF_H
#define MEDIANAV_BT_HF_H

#include <stddef.h>
#include <stdint.h>

/*
 * Forget the previous session and serve server_channel (1..30, as in the SDP record).
 * Call when the RFCOMM L2CAP channel opens. Sends nothing: the peer connects with SABM.
 */
void hfp_start(unsigned server_channel);

/* p is one complete RFCOMM frame (one L2CAP payload). Invalid frames are ignored. */
void hfp_receive(const uint8_t *p, size_t n);

/* Provided by the caller: send one complete RFCOMM frame. Must not call back into hfp_receive(). */
extern void hfp_send(const uint8_t *p, size_t n);

/* Ring the hands-free unit, now or as soon as the service level connection exists. */
void call_start(void);
/* The user of the synthetic phone answers, instead of the guest sending ATA. */
void call_answer(void);
/* The synthetic phone or its remote party hangs up. */
void call_end(void);
/* Silently forget the call and the voice link (controller reset, ACL loss). */
void call_reset(void);
/* Call at least every 5 ms with an absolute clock in milliseconds. */
void call_tick(unsigned ms);

#endif
