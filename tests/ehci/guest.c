/* SPDX-License-Identifier: MIT */
#include "ehci.h"
#include "string.h"

#define UART ((volatile uint32_t *)0xb0102000u)
#define EHCI_BASE ((volatile uint32_t *)0xb4020000u)
#define DMA_PHYS 0x00200000u
#define IDLE_ASYNC (DMA_PHYS + EHCI_MEM_SIZE)
#define IDLE_CMD 0x00080001u
#define IDLE_INTR 0x20u
#define STS_HALTED 0x1000u
#define STS_PERIODIC 0x4000u
#define STS_ASYNC 0x8000u

enum { CMD, STS, INTR, ASYNC = 6, CONFIG = 16 };

void *memcpy(void *dst, const void *src, size_t count)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (count--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int value, size_t count)
{
    uint8_t *d = dst;
    while (count--) *d++ = (uint8_t)value;
    return dst;
}

int memcmp(const void *first, const void *second, size_t count)
{
    const uint8_t *a = first, *b = second;
    while (count--) {
        if (*a != *b) return *a - *b;
        ++a;
        ++b;
    }
    return 0;
}

size_t strlen(const char *text)
{
    const char *end = text;
    while (*end) ++end;
    return end - text;
}

static void uart(const char *text)
{
    while (*text) UART[1] = (uint8_t)*text++;
}

static void hex(const char *label, uint32_t value)
{
    static const char digits[] = "0123456789abcdef";
    int shift;
    uart(label);
    uart("=0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        UART[1] = digits[(value >> shift) & 15];
    }
    uart("\n");
}

static int unplug_on_wait;

static void delay_ms(unsigned ms)
{
    if (unplug_on_wait) {
        unplug_on_wait = 0;
        uart("unplug now\n");
    }
    /* With QEMU icount shift=1, 500,000 instructions advance about 1 ms. */
    while (ms--) {
        unsigned count = 250000;
        __asm__ volatile(".set push\n"
                         ".set noreorder\n"
                         "1: bnez %0, 1b\n"
                         "addiu %0, %0, -1\n"
                         ".set pop\n"
                         : "+r"(count));
    }
}

static void sync_memory(void)
{
    __asm__ volatile("sync" ::: "memory");
}

static int echo(ehci *host, size_t count, size_t request)
{
    static uint8_t sent[EHCI_BULK_MAX], received[EHCI_BULK_MAX];
    size_t i;
    int result;

    for (i = 0; i < count; ++i) {
        sent[i] = (uint8_t)(i * 73 + (i >> 8) + count);
    }
    memset(received, 0x5c, sizeof(received));
    result = ehci_bulk(host, 0, sent, count, 250);
    hex("out", result);
    if (result != (int)count) return 0;
    result = ehci_bulk(host, 1, received, request, 250);
    hex("in", result);
    if (result != (int)count || memcmp(sent, received, count) ||
        (count < request && received[count] != 0x5c)) return 0;
    if (count && !(count % 512)) {
        result = ehci_bulk(host, 1, received, 64, 250);
        hex("in-zlp", result);
        if (result != 0) return 0;
    }
    return 1;
}

void guest_main(void)
{
    ehci host = {0};
    volatile uint32_t *op = EHCI_BASE + 4;
    int result, echo_ok = 0;

    UART[0x100 / 4] = 3;
    if ((EHCI_BASE[0] & 0xff) != 0x10 || (EHCI_BASE[1] & 15) != 2) {
        uart("FAIL unexpected EHCI layout\n");
        return;
    }

    /* Supply the running controller with idle schedules that ehci_start expects. */
    op[CONFIG] = 1;
    op[ASYNC] = IDLE_ASYNC;
    op[INTR] = IDLE_INTR;
    op[CMD] = IDLE_CMD;

    host.regs = EHCI_BASE;
    host.mem = (uint8_t *)(0xa0000000u | DMA_PHYS);
    host.mem_phys = DMA_PHYS;
    host.delay_ms = delay_ms;
    host.sync = sync_memory;
    result = ehci_start(&host);
    hex("start", result);
    if (result != EHCI_OK) {
        hex("status", op[STS]);
        uart("FAIL start\n");
        return;
    }

    host.ident[0] = "Lab";
    host.ident[1] = "Lab Model";
    host.ident[2] = "Lab Description";
    host.ident[3] = "1.0";
    host.ident[4] = "https://lab.invalid/";
    host.ident[5] = "Lab Serial";
    result = ehci_connect(&host, 1000);
    hex("connect", result);
    hex("port", host.port);
    hex("vid", host.vid);
    hex("pid", host.pid);
    if (result == EHCI_OK && host.port == 0 && host.vid == 0x18d1 &&
        host.pid == 0x2d00 && host.ep_in == 0x81 && host.ep_out == 2 &&
        host.mps_in == 512 && host.mps_out == 512) {
        uint8_t input[64];
        echo_ok = ehci_bulk(&host, 1, input, sizeof(input), 10) == EHCI_TIMEOUT &&
                  echo(&host, 13, 64) && echo(&host, 512, 512) && echo(&host, 513, 1024) &&
                  echo(&host, 1024, 1024) && echo(&host, EHCI_BULK_MAX, EHCI_BULK_MAX) &&
                  echo(&host, 0, 64);
        if (echo_ok) {
            /* Ask for unplug on the first poll after submitting a new read. */
            unplug_on_wait = 1;
            echo_ok = ehci_bulk(&host, 1, input, sizeof(input), 1000) == EHCI_GONE &&
                      !unplug_on_wait;
        }
    }
    ehci_halt(&host);
    hex("cmd", op[CMD]);
    hex("status", op[STS]);
    hex("intr", op[INTR]);
    hex("async", op[ASYNC]);

    /* USBSTS may retain event bits. Both schedules and HCHalted must be clear. */
    if (!host.stop || host.taken || host.busy ||
        op[CMD] != IDLE_CMD || op[INTR] != IDLE_INTR || op[ASYNC] != IDLE_ASYNC ||
        op[CONFIG] != 1 || (op[STS] & (STS_HALTED | STS_PERIODIC | STS_ASYNC))) {
        uart("FAIL idle state\n");
    } else if (result == EHCI_NODEV && host.port == -1 && !host.mps_in && !host.mps_out) {
        uart("PASS EHCI_NODEV idle\n");
    } else if (result == EHCI_NOAOA && host.port == 0 &&
               host.vid == 0x46f4 && host.pid == 1 && !host.mps_in && !host.mps_out) {
        uart("PASS EHCI_NOAOA idle\n");
    } else if (echo_ok) {
        uart("PASS AOA echo idle\n");
    } else {
        uart("FAIL accessory connect or echo\n");
    }
}
