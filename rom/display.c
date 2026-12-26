/* SPDX-License-Identifier: MIT */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "system/memory.h"
#include "ui/console.h"
#include "ui/pixel_ops.h"
#include "display.h"

#define WIDTH 800
#define HEIGHT 480
#define MEDIA_BASE 0x30000000U
#define FRAME_BYTES (WIDTH * HEIGHT * 2U)

enum {
    LCD_SCREEN = 0x004 / 4,
    LCD_WINENABLE = 0x024 / 4,
    LCD_WINCTRL0 = 0x100 / 4,
    LCD_WINCTRL1 = 0x104 / 4,
    LCD_WINCTRL2 = 0x108 / 4,
    LCD_WINBUF0 = 0x10c / 4,
    LCD_WINBUFCTRL = 0x114 / 4,
};

typedef struct MediaNavDisplay {
    const uint32_t *lcd;
    MemoryRegion *media;
    QemuConsole *console;
} MediaNavDisplay;

static const uint8_t *framebuffer(const MediaNavDisplay *s)
{
    const uint32_t *lcd = s->lcd;
    uint32_t addr = lcd[LCD_WINBUF0];

    /*
     * The observed mode uses one full-screen window with packed LE RGB565,
     * a 1600-byte stride and buffer zero.
     */
    if (lcd[LCD_SCREEN] != ((1U << 31) | ((WIDTH - 1U) << 19) |
                            ((HEIGHT - 1U) << 8)) ||
        lcd[LCD_WINENABLE] != 1 || lcd[LCD_WINCTRL0] != 0x3fe ||
        lcd[LCD_WINCTRL1] != 0x2c58f9df || lcd[LCD_WINCTRL2] != 0x864000 ||
        lcd[LCD_WINBUFCTRL] != 0 || !memory_region_is_ram(s->media) ||
        addr < MEDIA_BASE || (addr & 3) ||
        (uint64_t)(addr - MEDIA_BASE) + FRAME_BYTES >
            memory_region_size(s->media)) {
        return NULL;
    }

    return (const uint8_t *)memory_region_get_ram_ptr(s->media) +
           (addr - MEDIA_BASE);
}

static bool display_update(void *opaque)
{
    MediaNavDisplay *s = opaque;
    DisplaySurface *surface = qemu_console_surface(s->console);
    uint8_t *data = surface_data(surface);
    int stride = surface_stride(surface);
    const uint8_t *src = framebuffer(s);

    if (!src) {
        memset(data, 0, stride * HEIGHT);
    } else {
        for (int y = 0; y < HEIGHT; y++) {
            uint32_t *dst = (uint32_t *)(data + y * stride);

            for (int x = 0; x < WIDTH; x++, src += 2) {
                unsigned pixel = lduw_le_p(src);
                unsigned r = pixel >> 11;
                unsigned g = (pixel >> 5) & 63;
                unsigned b = pixel & 31;

                dst[x] = rgb_to_pixel32((r << 3) | (r >> 2),
                                        (g << 2) | (g >> 4),
                                        (b << 3) | (b >> 2));
            }
        }
    }
    qemu_console_update_full(s->console);
    return true;
}

static const GraphicHwOps display_ops = {
    .gfx_update = display_update,
};

void medianav_display_init(uint32_t *lcd, MemoryRegion *media)
{
    MediaNavDisplay *s = g_new0(MediaNavDisplay, 1);

    s->lcd = lcd;
    s->media = media;
    s->console = qemu_graphic_console_create(NULL, 0, &display_ops, s);
    qemu_console_set_surface(s->console,
                             qemu_create_displaysurface(WIDTH, HEIGHT));
    display_update(s);
}
