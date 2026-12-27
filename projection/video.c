/* SPDX-License-Identifier: MIT */
#include "video.h"
#include "h264bsd_decoder.h"

enum { WIDTH = 800, HEIGHT = 480 };

static int clip(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

static void rgb565(const u8 *yuv, u16 *dst)
{
    const u8 *u = yuv + WIDTH * HEIGHT;
    const u8 *v = u + WIDTH * HEIGHT / 4;
    for (unsigned y = 0; y < HEIGHT; ++y) {
        for (unsigned x = 0; x < WIDTH; ++x) {
            unsigned i = (y / 2) * (WIDTH / 2) + x / 2;
            int c = 298 * (*yuv++ - 16) + 128;
            int d = u[i] - 128, e = v[i] - 128;
            int r = clip((c + 409 * e) >> 8);
            int g = clip((c - 100 * d - 208 * e) >> 8);
            int b = clip((c + 516 * d) >> 8);
            *dst++ = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        }
    }
}

struct VideoDecoder {
    storage_t storage;
    enum { FAILED, NEED_IDR, PLAYING } state;
};

static int start(VideoDecoder *decoder)
{
    decoder->state = h264bsdInit(&decoder->storage, 1) ? FAILED : NEED_IDR;
    return decoder->state == NEED_IDR;
}

VideoDecoder *video_open(void)
{
    VideoDecoder *decoder = malloc(sizeof(*decoder));
    if (decoder && !start(decoder)) {
        free(decoder);
        return NULL;
    }
    return decoder;
}

void video_close(VideoDecoder *decoder)
{
    if (decoder) {
        h264bsdShutdown(&decoder->storage);
        free(decoder);
    }
}

int video_reset(VideoDecoder *decoder)
{
    if (!decoder)
        return 0;
    h264bsdShutdown(&decoder->storage);
    return start(decoder);
}

int video_decode(VideoDecoder *decoder, u8 *data, u32 size, u16 *pixels)
{
    if (!decoder || decoder->state == FAILED)
        return 0;
    storage_t *storage = &decoder->storage;
    int need_idr = decoder->state == NEED_IDR;
    decoder->state = FAILED;
    if (!data || !pixels || size < 4 || data[0] || data[1] ||
        !(data[2] == 1 || (!data[2] && data[3] == 1)))
        return 0;
    int headers = 0;
    while (size) {
        u32 used = 0;
        u32 result = h264bsdDecode(storage, data, size, 0, &used);
        if (result == H264BSD_HDRS_RDY) {
            /* The decoder resubmits the first slice after activating the SPS. */
            u32 matrix = h264bsdMatrixCoefficients(storage);
            if (headers || used || h264bsdProfile(storage) != 66 ||
                h264bsdPicWidth(storage) != WIDTH / 16 ||
                h264bsdPicHeight(storage) != HEIGHT / 16 ||
                storage->activeSps->frameCroppingFlag || h264bsdVideoRange(storage) ||
                (matrix != 2 && matrix != 5 && matrix != 6))
                return 0;
            headers = 1;
            continue;
        }
        if (!used || used > size)
            return 0;
        if (result == H264BSD_PIC_RDY && used == size) {
            u32 id, idr, errors;
            u8 *yuv = h264bsdNextOutputPicture(storage, &id, &idr, &errors);
            if (!yuv || errors || (need_idr && (!headers || !idr)))
                return 0;
            rgb565(yuv, pixels);
            decoder->state = PLAYING;
            return 1;
        }
        if (result != H264BSD_RDY)
            return 0;
        data += used;
        size -= used;
    }
    return 0;
}
