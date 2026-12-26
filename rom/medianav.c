/* SPDX-License-Identifier: MIT
 * Experimental Au13xx peripherals for a direct Windows CE image handoff.
 * Register addresses and assumptions are documented in docs/emulation.md.
 */
#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/usb/dwc2-regs.h"
#include "hw/usb/hcd-ehci.h"
#include "hw/usb/hcd-ohci.h"
#include "hw/core/boards.h"
#include "hw/core/clock.h"
#include "hw/core/loader.h"
#include "system/address-spaces.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "target/mips/cpu.h"
#include "target/mips/internal.h"
#include "display.h"
#include "touch.h"
#include "dma.h"
#include "uart.h"

#define RAM_SIZE (256 * MiB)
#define IMAGE_OFFSET 0x00100000
#define ENTRY 0x80100004
#define UART  0x10100000
#define GPIC  0x10200000
#define GPU   0x10500000
#define SYS   0x10900000
#define VSS   0x11003000  /* Address observed in the CE image. */
#define PSC   0x10a00000
#define USB   0x14021000
#define OTG   0x14022000
#define LCD   0x15000000
#define PLL   66

#define TYPE_MEDIANAV_MACHINE MACHINE_TYPE_NAME("medianav")
OBJECT_DECLARE_SIMPLE_TYPE(Lab, MEDIANAV_MACHINE)
typedef struct {
    Lab *lab;
    QEMUTimer *timer;
    int64_t next;
    uint32_t fraction, trim, value, match[3];
} Counter;

struct Lab {
    MachineState parent_obj;
    bool mic_tone, gps_sim;
    MIPSCPU *cpu;
    MediaNavStorage *storage;
    MediaNavDma *dma;
    MemoryRegion io, media;
    bool stopped;
    MediaNavUart *uart3;
    MediaNavGps *gps;
    uint32_t uart[3][11], enable[3], scratch[2], counter;
    Counter rtc, toy;
    uint32_t clocks[3], psc[4][9];
    QEMUTimer *frame;
    uint32_t lcd[0x900 / 4];
    uint32_t tx[8];
    unsigned tx_count;
    MediaNavTouch *touch;
    uint8_t rx[2], rx_count;
    uint32_t gpu_mmu[2][9], gp[28], pp[18];
    uint32_t otg[0x820 / 4], usb[51], vss[12];
    uint32_t pin[128], mask[4], pending[4], level[4], gpic_dma;
};

static void unsupported(Lab *s, hwaddr addr, unsigned size, bool write)
{
    if (!s->stopped) {
        s->stopped = true;
        error_report("unmodelled %s%u at 0x%08" HWADDR_PRIx
                     " (PC 0x%08x)", write ? "write" : "read", size * 8,
                     addr, (unsigned)s->cpu->env.active_tc.PC);
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_SHUTDOWN, 2);
    }
}

static void route_irq(Lab *s)
{
    unsigned lines = 0;
    for (unsigned bank = 0; bank < 4; ++bank) {
        uint32_t bits = s->pending[bank] & s->mask[bank];
        while (bits) {
            unsigned n = 32 * bank + ctz32(bits);
            bits &= bits - 1;
            lines |= 1U << ((s->pin[n] >> 2) & 3);
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        qemu_set_irq(s->cpu->env.irq[i + 2], (lines >> i) & 1);
    }
}

static void touch_irq(void *opaque, int index, int level)
{
    Lab *s = opaque;
    /* Active-low TIRQ on GPIC 67 is configured for a falling edge. */
    if (level && (s->pin[67] & 0x70) == 0x50) {
        s->pending[2] |= 8;
        route_irq(s);
    }
}

/* A level source stays asserted until the device releases it. */
static void level_irq(void *opaque, int pin, int level)
{
    Lab *s = opaque;
    unsigned bank = pin / 32;
    uint32_t bit = 1U << (pin % 32);

    s->level[bank] = (s->level[bank] & ~bit) | (level ? bit : 0);
    s->pending[bank] = (s->pending[bank] & ~bit) | (s->level[bank] & bit);
    route_irq(s);
}

static void usb_update(Lab *s)
{
    level_irq(s, 90, s->usb[0xc4 / 4] & s->usb[0xc8 / 4]);
}

static void usb_irq(void *opaque, int index, int level)
{
    Lab *s = opaque;
    uint32_t *status = &s->usb[0xc4 / 4];

    *status = (*status & ~(1U << index)) | ((uint32_t)level << index);
    usb_update(s);
}

static void lab_ehci_class(ObjectClass *oc, const void *data)
{
    SysBusEHCIClass *ec = SYS_BUS_EHCI_CLASS(oc);
    ec->opregbase = 0x10;
    ec->portnr = 2;
}

static const TypeInfo host_types[] = {
    {
        .name = "au13xx-ehci",
        .parent = TYPE_SYS_BUS_EHCI,
        .class_init = lab_ehci_class,
    },
};

DEFINE_TYPES(host_types)

static void init_usb(Lab *s)
{
    qemu_irq *irq = qemu_allocate_irqs(usb_irq, s, 3);

    sysbus_create_simple("au13xx-ehci", 0x14020000, irq[2]);
    for (unsigned i = 0; i < 2; ++i) {
        DeviceState *dev = qdev_new(TYPE_SYSBUS_OHCI);
        SysBusDevice *bus = SYS_BUS_DEVICE(dev);
        qdev_prop_set_uint32(dev, "num-ports", 1);
        sysbus_realize_and_unref(bus, &error_fatal);
        sysbus_mmio_map_overlap(bus, 0, 0x14020400 + i * 0x400, 1);
        sysbus_connect_irq(bus, 0, irq[i]);
    }
    g_free(irq);
}

static void next_tick(Counter *c)
{
    /* Carry fractional nanoseconds so that 32,768 source ticks take one second. */
    uint64_t ns = (c->trim + 1ULL) * NANOSECONDS_PER_SECOND + c->fraction;
    c->next += ns / 32768;
    c->fraction = ns % 32768;
    timer_mod_ns(c->timer, c->next);
}

static void tick(void *opaque)
{
    Counter *c = opaque;
    Lab *s = c->lab;
    unsigned irq = c == &s->rtc ? 84 : 80;
    ++c->value;
    for (unsigned i = 0; i <= 3; ++i) {
        if ((s->pin[irq + i] & 0x70) && (!i || c->value == c->match[i - 1])) {
            s->pending[2] |= 1U << ((irq + i) & 31);
        }
    }
    route_irq(s);
    next_tick(c);
}

static void set_counter(Counter *c, bool enabled)
{
    if (!enabled) {
        timer_del(c->timer);
    } else if (!timer_pending(c->timer)) {
        c->fraction = 0;
        c->next = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        next_tick(c);
    }
}

static void lcd_irq(Lab *s)
{
    level_irq(s, 91, s->lcd[0x48 / 4] & s->lcd[0x4c / 4]);
}

static void lcd_refresh(void *opaque)
{
    Lab *s = opaque;
    if (s->lcd[1] & (1U << 31)) {
        s->lcd[0x48 / 4] |= 3; /* sync start and active */
        timer_mod_ns(s->frame, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                     NANOSECONDS_PER_SECOND / 60);
    } else {
        s->lcd[0x48 / 4] |= 4; /* shutdown complete */
    }
    lcd_irq(s);
}

static bool lcd_reg(hwaddr addr, unsigned size)
{
    if (addr < LCD || addr >= LCD + 0x900 ||
        size > 4 || (addr & (size - 1))) {
        return false;
    }
    unsigned offset = addr - LCD;
    return (offset >= 4 && offset < 0x58 && (offset & ~3U) != 0x20) ||
           (offset >= 0x100 && offset < 0x180 && (offset & 31) < 0x18) ||
           offset >= 0x400;
}

static uint64_t lab_read(void *opaque, hwaddr addr, unsigned size)
{
    Lab *s = opaque;
    if (lcd_reg(addr, size)) {
        return extract32(s->lcd[(addr - LCD) / 4], (addr & 3) * 8, size * 8);
    }
    /* Synthetic Ethernet address for the AU1MAC2 registry entry. */
    if (size == 2) {
        switch (addr) {
        case 0x1fe00008: return 0x0002;
        case 0x1fe0000a: return 0;
        case 0x1fe0000c: return 0x0100;
        }
    }
    if (size == 4 && !(addr & 3)) {
        switch (addr) {
        case GPU + 0x206c: return 0x0a070000;
        case GPU + 0x1000: return 0xc8070000;
        case GPU + 0x2068: case GPU + 0x2034: case GPU + 0x2024: case GPU + 0x202c:
            return s->gp[(addr - GPU - 0x2000) / 4];
        case GPU + 0x1008: case GPU + 0x1044: case GPU + 0x1020: case GPU + 0x1028:
            return s->pp[(addr - GPU - 0x1000) / 4];
        case GPU + 0x2030: return s->gp[9] & s->gp[11];
        case GPU + 0x102c: return s->pp[8] & s->pp[10];
        case GPU + 0x3000: case GPU + 0x3004: case GPU + 0x3014: case GPU + 0x301c:
        case GPU + 0x4000: case GPU + 0x4004: case GPU + 0x4014: case GPU + 0x401c:
            return s->gpu_mmu[(addr - GPU - 0x3000) >> 12][(addr & 255) / 4];
        /* Synthetic DWC2 device controller, no cable attached. */
        case OTG + GHWCFG1: return 0;
        case OTG + GHWCFG2:
            return (3U << GHWCFG2_NUM_DEV_EP_SHIFT) |
                (GHWCFG2_HS_PHY_TYPE_UTMI << GHWCFG2_HS_PHY_TYPE_SHIFT) |
                (GHWCFG2_INT_DMA_ARCH << GHWCFG2_ARCHITECTURE_SHIFT) |
                GHWCFG2_OP_MODE_NO_SRP_CAPABLE_DEVICE;
        case OTG + GHWCFG3: return (1024U << GHWCFG3_DFIFO_DEPTH_SHIFT) | 0x44;
        case OTG + GHWCFG4: return 3U << GHWCFG4_NUM_IN_EPS_SHIFT;
        case OTG + GRSTCTL: return GRSTCTL_AHBIDLE;
        case OTG + GINTSTS: case OTG + DSTS: case OTG + DAINT: return 0;
        case OTG + GOTGCTL: return GOTGCTL_CONID_B;
        case OTG + GSNPSID: return 0x4f54294a;  /* QEMU DWC2 revision */
        case OTG + GAHBCFG: case OTG + GUSBCFG: case OTG + GINTMSK:
        case OTG + GRXFSIZ: case OTG + GNPTXFSIZ: case OTG + DCFG:
        case OTG + DCTL: case OTG + DIEPMSK: case OTG + DOEPMSK:
        case OTG + DAINTMSK:
            return s->otg[(addr - OTG) / 4];
        case USB: case USB + 4: case USB + 0x10: case USB + 0x14:
        case USB + 0x18: case USB + 0x1c: case USB + 0x20: case USB + 0x28:
        case USB + 0x2c: case USB + 0x30: case USB + 0x34:
        case USB + 0xc0: case USB + 0xc4: case USB + 0xc8:
            return s->usb[(addr - USB) / 4];
        }
        uint32_t data;
        if (medianav_storage_read(s->storage, addr, &data) ||
            medianav_dma_read(s->dma, addr, &data)) {
            return data;
        }
        if (addr >= VSS && addr < VSS + sizeof(s->vss)) {
            return s->vss[(addr - VSS) / 4];
        }
        if (addr >= PSC && addr < PSC + 0x4000) {
            uint32_t *p = s->psc[(addr - PSC) >> 12];
            switch (addr & 4095) {
            case 0: case 4: case 8: case 12: case 0x18: case 0x20:
                return p[(addr & 4095) / 4];
            case 0x10: return 0;
            case 0x1c:
                if (p == s->psc[3] && s->rx_count) {
                    return s->rx[--s->rx_count];
                }
                break;
            case 0x14:
                /* Empty FIFOs. Ready once controller and device are enabled. */
                return ((s->rx_count && p == s->psc[3]) ? 0xb00 : 0x1300) |
                    p[5] | (p[1] == 3 ? 1 : 0) |
                    ((p[2] & (1 << 26)) ? 2 : 0);
            }
        }
        if (addr >= UART + 0x3000 && addr < UART + 0x4000 &&
            medianav_uart_read(s->uart3, addr & 4095, &data)) {
            return data;
        }
        if (addr >= UART && addr < UART + 0x3000) {
            unsigned n = (addr - UART) >> 12;
            switch (addr & 4095) {
            case 0: case 0x20: return 0;
            case 0xc: return 1;    /* no pending interrupt */
            case 0x1c: return 0x60; /* transmitter always empty */
            case 0x100: return s->enable[n];
            case 8: case 0x14: case 0x18: case 0x28:
                return s->uart[n][(addr & 4095) / 4];
            }
        }
        switch (addr) {
        case SYS + 0x14:
            return s->counter | ((s->counter & 0x100) ? 0x20 : 0);
        case SYS + 0x18: return s->scratch[0];
        case SYS + 0x1c: return s->scratch[1];
        case SYS + 0x20:
        case SYS + 0x24:
        case SYS + 0x28:
            return s->clocks[(addr - SYS - 0x20) / 4];
        case SYS + 0x3c: return 1;      /* assumed bus divisor */
        case SYS + 0x00: return s->toy.trim;
        case SYS + 0x40: return s->toy.value;
        case SYS + 0x44: return s->rtc.trim;
        case SYS + 0x58: return s->rtc.value;
        case GPIC + 0x30:
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t bits = s->pending[i] & s->mask[i];
                if (bits) {
                    return 32 * i + ctz32(bits);
                }
            }
            return 0xff;
        case SYS + 0x60: return PLL;
        case GPIC + 0x60: return s->gpic_dma;
        }
        if (addr >= GPIC && addr < GPIC + 0x10) {
            unsigned base = ((addr - GPIC) / 4) * 32;
            uint32_t bits = 0;
            for (unsigned i = 0; i < 32; ++i) {
                if ((s->pin[base + i] & 3) == 3) {
                    bits |= 1U << i;
                }
            }
            /* shortcut: keep GPIO 35 idle high until its wiring is known. */
            if (base == 32 || (base == 64 && !medianav_touch_down(s->touch))) {
                bits |= 8;
            }
            return bits;
        }
        if (addr >= GPIC + 0x20 && addr < GPIC + 0x30) {
            return s->pending[(addr - GPIC - 0x20) / 4];
        }
        if (addr >= GPIC + 0x40 && addr < GPIC + 0x50) {
            return s->mask[(addr - GPIC - 0x40) / 4];
        }
        if (addr >= GPIC + 0x1000 && addr < GPIC + 0x1200) {
            return s->pin[(addr - GPIC - 0x1000) / 4];
        }
    }
    unsupported(s, addr, size, false);
    return 0;
}

/* CE programs one shared PSC2 clock when opening its first wave device. */
static unsigned psc2_rate(const uint32_t *p)
{
    unsigned div = (p[2] >> 13) & 3;
    if (!div || p[1] != 3) {
        return 0;
    }
    switch (p[2] & ~0x6000U) {
    case 0xf42c14f0: return p[0] == 3 ? 64000 >> div : 0;
    case 0xf41d14f0: return p[0] == 3 ? 96000 >> div : 0;
    case 0xf41f14f0: return p[0] == 0x13 ? 88200 >> div : 0;
    default: return 0;
    }
}

static void lab_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    Lab *s = opaque;
    if (s->stopped) {
        return;
    }
    if (lcd_reg(addr, size)) {
        uint32_t *r = &s->lcd[(addr - LCD) / 4];
        if ((addr & ~3ULL) == LCD + 0x48) {
            *r &= ~(value << ((addr & 3) * 8));
        } else {
            *r = deposit32(*r, (addr & 3) * 8, size * 8, value);
        }
        if (r == &s->lcd[1] && (*r & (1U << 31)) && !timer_pending(s->frame)) {
            lcd_refresh(s);
        }
        if (r == &s->lcd[0x48 / 4] || r == &s->lcd[0x4c / 4]) {
            lcd_irq(s);
        }
        return;
    }
    if (size == 4 && !(addr & 3)) {
        switch (addr) {
        case USB: case USB + 4: case USB + 0x10: case USB + 0x14:
        case USB + 0x1c: case USB + 0x20: case USB + 0x2c:
        case USB + 0x30: case USB + 0x34: case USB + 0xc8:
            s->usb[(addr - USB) / 4] = value;
            if (addr == USB + 0xc8) {
                usb_update(s);
            }
            return;
        case OTG + GAHBCFG: case OTG + GUSBCFG: case OTG + GINTMSK:
        case OTG + GRXFSIZ: case OTG + GNPTXFSIZ: case OTG + DCFG:
        case OTG + DCTL: case OTG + DIEPMSK: case OTG + DOEPMSK:
        case OTG + DAINTMSK:
            s->otg[(addr - OTG) / 4] = value;
            return;
        case OTG + GRSTCTL: case OTG + GINTSTS: case OTG + GOTGINT:
            return;
        case USB + 0x18: case USB + 0xc4:
            s->usb[(addr - USB) / 4] &= ~value;
            usb_update(s);
            return;
        case GPU + 0x2020:
            if (value == 0x200) { s->gp[26] |= 4; return; }
            if (value == 0x20) { memset(s->gp, 0, sizeof(s->gp)); return; }
            break;
        case GPU + 0x100c:
            if (value == 1) { s->pp[2] |= 16; return; }
            if (value == 0x20) { memset(s->pp, 0, sizeof(s->pp)); return; }
            break;
        case GPU + 0x2028: s->gp[9] &= ~value; return;
        case GPU + 0x1024: s->pp[8] &= ~value; return;
        case GPU + 0x2034: case GPU + 0x202c:
            s->gp[(addr - GPU - 0x2000) / 4] = value;
            return;
        case GPU + 0x1044: case GPU + 0x1028:
            s->pp[(addr - GPU - 0x1000) / 4] = value;
            return;
        case GPU + 0x3000: case GPU + 0x4000:
            s->gpu_mmu[(addr - GPU - 0x3000) >> 12][0] = value & ~0xfffU;
            return;
        case GPU + 0x301c: case GPU + 0x401c:
            s->gpu_mmu[(addr - GPU - 0x3000) >> 12][7] = value & 3;
            return;
        case GPU + 0x3008: case GPU + 0x4008: {
            uint32_t *mmu = s->gpu_mmu[(addr - GPU - 0x3000) >> 12];
            switch (value) {
            case 0: mmu[1] |= 1; return;
            case 1: mmu[1] &= ~1; return;
            case 2: mmu[1] |= 4; return;
            case 3: mmu[1] &= ~4; return;
            case 4: return;
            case 6:
                mmu[0] = mmu[7] = 0;
                mmu[1] = 0x18;
                return;
            }
            break;
        }
        }
        if (medianav_storage_write(s->storage, addr, value) ||
            medianav_dma_write(s->dma, addr, value)) {
            return;
        }
        if (addr >= VSS && addr < VSS + sizeof(s->vss)) {
            s->vss[(addr - VSS) / 4] = value;
            return;
        }
        if (addr >= PSC && addr < PSC + 0x4000) {
            uint32_t *p = s->psc[(addr - PSC) >> 12];
            switch (addr & 4095) {
            case 0: case 4: case 8: case 12: case 0x20:
                if ((p == s->psc[0] || p == s->psc[2]) && p[5] && (addr & 4095) <= 8 &&
                    p[(addr & 4095) / 4] != value) {
                    break;
                }
                p[(addr & 4095) / 4] = value;
                return;
            case 0x10:
                /* PSC0 runs only in the one format CE programs. */
                if (p == s->psc[0] && (p[0] & 7) == 3 && !(value & ~0x77U)) {
                    if ((value & 0x11) &&
                        (p[0] != 3 || p[1] != 3 || p[2] != 0xf42c60f0)) {
                        break;
                    }
                    if (value & 3) {
                        medianav_dma_psc0(s->dma, false, value & 1);
                        p[5] = (p[5] & ~0x10U) | ((value & 1) << 4);
                    }
                    if (value & 0x30) {
                        medianav_dma_psc0(s->dma, true, value & 0x10);
                        p[5] = (p[5] & ~0x20U) | ((value & 0x10) << 1);
                    }
                    return;
                }
                if (p == s->psc[2] && (p[0] & 7) == 3 && !(value & ~0x77U)) {
                    unsigned rate = psc2_rate(p);
                    if ((value & 0x11) && !rate) {
                        break;
                    }
                    if (value & 3) {
                        medianav_dma_tx(s->dma, value & 1 ? rate : 0);
                        p[5] = (p[5] & ~0x10U) | ((value & 1) << 4);
                    }
                    if (value & 0x30) {
                        medianav_dma_rx(s->dma, value & 0x10 ? rate : 0);
                        p[5] = (p[5] & ~0x20U) | ((value & 0x10) << 1);
                    }
                    return;
                }
                if ((p[0] & 7) == 5 && (value & 1)) {
                    if (!s->tx_count || (s->tx[0] >> 1) != 0x48) {
                        p[6] |= 1U << 29; /* address NACK */
                    } else if (p == s->psc[3] &&
                               medianav_touch_transfer(s->touch, s->tx,
                                                       s->tx_count, s->rx,
                                                       &s->rx_count)) {
                        p[6] |= 1U << 4; /* Master done. */
                    } else {
                        break;
                    }
                    s->tx_count = 0;
                    return;
                }
                if ((p[0] & 7) == 5 && (value & 4)) {
                    s->tx_count = 0;
                }
                if (!(value & 0x11)) {
                    return;
                }
                break;
            case 0x1c:
                if ((p[0] & 7) == 5 && s->tx_count < ARRAY_SIZE(s->tx)) {
                    s->tx[s->tx_count++] = value;
                    return;
                }
                break;
            case 0x18: p[6] &= ~value; return;
            }
        }
        if (addr >= UART + 0x3000 && addr < UART + 0x4000 &&
            medianav_uart_write(s->uart3, addr & 4095, value)) {
            return;
        }
        if (addr >= UART && addr < UART + 0x3000) {
            unsigned n = (addr - UART) >> 12;
            switch (addr & 4095) {
            case 4:
                if (n == 2 && s->enable[n] == 3) {
                    unsigned c = value & 255;
                    if ((c >= 32 && c <= 126) || c == '\n' || c == '\t') {
                        fputc(c, stderr);
                    }
                }
                return;
            case 0x100: s->enable[n] = value & 3; return;
            case 8: case 0x10: case 0x14: case 0x18: case 0x28:
                s->uart[n][(addr & 4095) / 4] = value;
                return;
            }
        }
        switch (addr) {
        case SYS + 0x20:
        case SYS + 0x24:
        case SYS + 0x28:
            s->clocks[(addr - SYS - 0x20) / 4] = value;
            return;
        case SYS + 0x14:
            s->counter = value & 0x2900;
            set_counter(&s->toy, (s->counter & 0x900) == 0x900);
            set_counter(&s->rtc, (s->counter & 0x2100) == 0x2100);
            return;
        case SYS + 0x18: s->scratch[0] = value; return;
        case SYS + 0x1c: s->scratch[1] = value; return;
        case SYS + 0x48: s->rtc.value = value; return;
        case SYS + 0x04: s->toy.value = value; return;
        case 0x14010700: case 0x14010704:
            return; /* ITE setup writes only. */
        case SYS + 0x00: s->toy.trim = value & 0xffff; return;
        case SYS + 0x44: s->rtc.trim = value & 0xffff; return;
        case SYS + 8: case SYS + 12: case SYS + 16:
            s->toy.match[(addr - SYS - 8) / 4] = value;
            return;
        case SYS + 0x4c: case SYS + 0x50: case SYS + 0x54:
            s->rtc.match[(addr - SYS - 0x4c) / 4] = value;
            return;
        case GPIC + 0x60: s->gpic_dma = value; return;
        }
        if (addr >= GPIC && addr < GPIC + 0x20) {
            unsigned base = ((addr & 15) / 4) * 32;
            while (value) {
                unsigned n = base + ctz32(value);
                value &= value - 1;
                s->pin[n] = (s->pin[n] & ~3U) | ((addr & 16) ? 2 : 3);
            }
            return;
        }
        if (addr >= GPIC + 0x1000 && addr < GPIC + 0x1200) {
            s->pin[(addr - GPIC - 0x1000) / 4] = value;
            route_irq(s);
            return;
        }
        if (addr >= GPIC + 0x20 && addr < GPIC + 0x30) {
            unsigned bank = (addr - GPIC - 0x20) / 4;
            s->pending[bank] = (s->pending[bank] & ~value) | s->level[bank];
            route_irq(s);
            return;
        }
        if (addr >= GPIC + 0x40 && addr < GPIC + 0x50) {
            s->mask[(addr - GPIC - 0x40) / 4] |= value;
            route_irq(s);
            return;
        }
        if (addr >= GPIC + 0x50 && addr < GPIC + 0x60) {
            s->mask[(addr - GPIC - 0x50) / 4] &= ~value;
            route_irq(s);
            return;
        }
    }
    unsupported(s, addr, size, true);
}

static const MemoryRegionOps lab_ops = {
    .read = lab_read, .write = lab_write, .endianness = DEVICE_LITTLE_ENDIAN,
};

static void handoff(void *opaque)
{
    Lab *s = opaque;
    cpu_reset(CPU(s->cpu));
    cpu_mips_store_status(&s->cpu->env, s->cpu->env.CP0_Status & ~(1U << CP0St_ERL));
    cpu_set_pc(CPU(s->cpu), ENTRY);
}

static void lab_init(MachineState *ms)
{
    Lab *s = MEDIANAV_MACHINE(ms);
    Clock *clock = clock_new(OBJECT(ms), "cpu-refclk");
    clock_set_hz(clock, PLL * 12000000);
    s->cpu = mips_cpu_create_with_clock(ms->cpu_type, clock, false);
    cpu_mips_irq_init_cpu(s->cpu);
    cpu_mips_clock_init(s->cpu);
    s->toy.lab = s->rtc.lab = s;
    s->toy.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tick, &s->toy);
    s->rtc.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tick, &s->rtc);
    s->toy.trim = 32767;
    s->frame = timer_new_ns(QEMU_CLOCK_VIRTUAL, lcd_refresh, s);
    /* shortcut: start with an enabled LCD until the bootloader runs. */
    s->lcd[1] = (1U << 31) | (799U << 19) | (479U << 8);
    lcd_refresh(s);
    s->touch = medianav_touch_init(qemu_allocate_irq(touch_irq, s, 0));
    s->uart3 = medianav_uart_init(qemu_allocate_irq(level_irq, s, 27));
    s->gps = medianav_gps_init(s->uart3);
    medianav_gps_enable(s->gps, s->gps_sim);
    init_usb(s);
    qemu_register_reset(handoff, s);
    if (ms->ram_size != RAM_SIZE || !ms->kernel_filename) {
        error_report("medianav requires 256 MiB and a flattened -kernel image");
        exit(1);
    }
    memory_region_add_subregion(get_system_memory(), 0, ms->ram);
    s->storage = medianav_storage_init(qemu_allocate_irq(level_irq, s, 89));
    s->dma = medianav_dma_init(ms->ram, s->storage, qemu_allocate_irq(level_irq, s, 75),
                               s->mic_tone);
    /* Second DDR bank includes the LCD, ITE, GP, MAE and EXT pools. */
    memory_region_init_ram(&s->media, NULL, "medianav.media",
                           256 * MiB, &error_fatal);
    memory_region_add_subregion(get_system_memory(), 0x30000000, &s->media);
    medianav_display_init(s->lcd, &s->media);
    memory_region_init_io(&s->io, NULL, &lab_ops, s, "au13xx-mmio", 1ULL << 36);
    memory_region_add_subregion_overlap(get_system_memory(), 0, &s->io, -1);
    if (load_image_targphys(ms->kernel_filename, IMAGE_OFFSET, 64 * MiB, NULL) < 8) {
        error_report("cannot load kernel");
        exit(1);
    }
}

static bool get_mic_tone(Object *obj, Error **errp)
{
    return MEDIANAV_MACHINE(obj)->mic_tone;
}

static void set_mic_tone(Object *obj, bool value, Error **errp)
{
    Lab *s = MEDIANAV_MACHINE(obj);
    if (s->dma) {
        error_setg(errp, "Set mic-tone before machine initialization");
        return;
    }
    s->mic_tone = value;
}

static bool get_gps_sim(Object *obj, Error **errp)
{
    return MEDIANAV_MACHINE(obj)->gps_sim;
}

static void set_gps_sim(Object *obj, bool value, Error **errp)
{
    Lab *s = MEDIANAV_MACHINE(obj);
    if (s->gps && s->gps_sim != value) {
        medianav_gps_enable(s->gps, value);
    }
    s->gps_sim = value;
}

static void lab_machine(MachineClass *mc)
{
    object_class_property_add_bool(OBJECT_CLASS(mc), "mic-tone", get_mic_tone, set_mic_tone);
    object_class_property_add_bool(OBJECT_CLASS(mc), "gps-sim", get_gps_sim, set_gps_sim);
    mc->desc = "Media Nav Evolution lab (partial Au13xx, direct entry)";
    mc->init = lab_init;
    mc->default_cpu_type = MIPS_CPU_TYPE_NAME("au13xx-lab");
    mc->default_ram_id = "medianav.ram";
    mc->default_ram_size = RAM_SIZE;
    mc->max_cpus = 1;
}

DEFINE_MACHINE_EXTENDED("medianav", MACHINE, Lab, lab_machine, false, NULL)
