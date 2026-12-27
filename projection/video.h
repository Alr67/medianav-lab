/* SPDX-License-Identifier: MIT */
#pragma once

typedef struct VideoDecoder VideoDecoder;

VideoDecoder *video_open(void); /* NULL on allocation failure. */
void video_close(VideoDecoder *decoder); /* Accepts NULL. */
int video_reset(VideoDecoder *decoder); /* 1 when ready for a new IDR. */

/* One trusted, complete, writable Annex B access unit per call, starting
 * with in-band SPS, PPS and IDR. Use limited-range BT.601 Baseline video.
 * Supply 800 x 480 top-down, tightly packed RGB565 output pixels.
 * Returns 1 after rendering one frame. On 0, reset before resuming. */
int video_decode(VideoDecoder *decoder, unsigned char *data, unsigned size,
                 unsigned short *pixels);
