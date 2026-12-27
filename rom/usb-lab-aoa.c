/* SPDX-License-Identifier: MIT */
/*
 * Synthetic AOA 1.0 accessory endpoint for the Media Nav EHCI smoke test.
 * It echoes bulk data. With chardev=, it bridges bulk data to a lab phone peer
 * instead: a u32 big-endian length then 1..16384 bytes, in both directions.
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bswap.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "chardev/char-fe.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/usb/usb.h"
#include "hw/usb/desc.h"

#define TYPE_USB_LAB_AOA "usb-lab-aoa"
OBJECT_DECLARE_SIMPLE_TYPE(USBLabAOA, USB_LAB_AOA)

enum { AOA_GET_PROTOCOL = 51, AOA_SEND_STRING = 52, AOA_START = 53 };
enum { FRAME_HEADER = 4, FRAME_MAX = 16384 };

struct USBLabAOA {
    USBDevice parent_obj;
    bool negotiate;
    unsigned stage;
    QEMUTimer *reattach;
    uint8_t fifo[16384];
    size_t used;
    bool zlp;
    bool echoed;

    /* Phone bridge. One frame is buffered per direction; the socket holds the rest. */
    CharFrontend phone;
    bool up;                        /* the socket is open */
    bool live;                      /* bulk traffic started, so a USB reset ends the session */
    guint watch;                    /* pending write to the socket */
    uint8_t rx[FRAME_HEADER + FRAME_MAX], tx[FRAME_HEADER + FRAME_MAX];
    size_t rx_len, rx_pos;          /* received from the socket, payload read by the guest */
    size_t tx_len, tx_pos;          /* guest frame, bytes written to the socket */
};

static const USBDescStrings names = {
    [1] = "Lab fixture",
    [2] = "Lab AOA echo",
};

static const USBDescDevice high_speed = {
    .bcdUSB = 0x0200,
    .bMaxPacketSize0 = 64,
    .bNumConfigurations = 1,
    .confs = (const USBDescConfig[]) {
        {
            .bNumInterfaces = 1,
            .bConfigurationValue = 1,
            .bmAttributes = USB_CFG_ATT_ONE,
            .bMaxPower = 1,
            .nif = 1,
            .ifs = (const USBDescIface[]) {
                {
                    .bInterfaceNumber = 0,
                    .bInterfaceClass = USB_CLASS_VENDOR_SPEC,
                    .bInterfaceSubClass = 0xff,
                    .bInterfaceProtocol = 0,
                    .bNumEndpoints = 2,
                    .eps = (USBDescEndpoint[]) {
                        {
                            .bEndpointAddress = USB_DIR_IN | 1,
                            .bmAttributes = USB_ENDPOINT_XFER_BULK,
                            .wMaxPacketSize = 512,
                        }, {
                            .bEndpointAddress = USB_DIR_OUT | 2,
                            .bmAttributes = USB_ENDPOINT_XFER_BULK,
                            .wMaxPacketSize = 512,
                        },
                    },
                },
            },
        },
    },
};

static const USBDesc accessory = {
    .id = { .idVendor = 0x18d1, .idProduct = 0x2d00, .bcdDevice = 0x0100,
            .iManufacturer = 1, .iProduct = 2 },
    .high = &high_speed,
    .str = names,
};

static const USBDesc bootstrap = {
    .id = { .idVendor = 0x46f4, .idProduct = 0x0200, .bcdDevice = 0x0100,
            .iManufacturer = 1, .iProduct = 2 },
    .high = &high_speed,
    .str = names,
};

static void phone_drop(USBLabAOA *s)
{
    s->up = false;
    s->rx_len = s->rx_pos = s->tx_len = s->tx_pos = 0;
    if (s->watch) {
        g_source_remove(s->watch);
        s->watch = 0;
    }
}

/* Closing the socket tells the peer, and no byte of this session can reach the next one. */
static void phone_hangup(USBLabAOA *s)
{
    if (s->up) {
        phone_drop(s);
        qemu_chr_fe_disconnect(&s->phone);
    }
}

static gboolean phone_writable(void *unused, GIOCondition cond, void *opaque);

static void phone_flush(USBLabAOA *s)
{
    while (s->tx_pos < s->tx_len) {
        int ret = qemu_chr_fe_write(&s->phone, s->tx + s->tx_pos, s->tx_len - s->tx_pos);

        if (ret > 0) {
            s->tx_pos += ret;
            continue;
        }
        if (ret < 0 && errno == EAGAIN) {
            s->watch = qemu_chr_fe_add_watch(&s->phone, G_IO_OUT | G_IO_HUP, phone_writable, s);
            if (s->watch) {
                fprintf(stderr, "fixture phone backpressure\n");
                return;
            }
        }
        phone_hangup(s);
        return;
    }
    s->tx_len = s->tx_pos = 0;
}

static gboolean phone_writable(void *unused, GIOCondition cond, void *opaque)
{
    USBLabAOA *s = opaque;

    s->watch = 0;
    phone_flush(s);
    if (s->up && !s->tx_len) {
        usb_wakeup(usb_ep_get(USB_DEVICE(s), USB_TOKEN_OUT, 2), 0);
    }
    return G_SOURCE_REMOVE;
}

/* Ask only for the rest of the current header or payload: 0 while a frame waits for the guest. */
static int phone_can_read(void *opaque)
{
    USBLabAOA *s = opaque;

    if (s->rx_len < FRAME_HEADER) {
        return FRAME_HEADER - s->rx_len;
    }
    return FRAME_HEADER + ldl_be_p(s->rx) - s->rx_len;
}

static void phone_read(void *opaque, const uint8_t *buf, int size)
{
    USBLabAOA *s = opaque;
    uint32_t length;

    assert(size <= phone_can_read(s));
    memcpy(s->rx + s->rx_len, buf, size);
    s->rx_len += size;
    if (s->rx_len < FRAME_HEADER) {
        return;
    }
    length = ldl_be_p(s->rx);
    if (!length || length > FRAME_MAX) {
        fprintf(stderr, "fixture phone bad frame\n");
        phone_hangup(s);
    } else if (s->rx_len == FRAME_HEADER + length && s->live) {
        usb_wakeup(usb_ep_get(USB_DEVICE(s), USB_TOKEN_IN, 1), 0);
    }
}

static void phone_event(void *opaque, QEMUChrEvent event)
{
    USBLabAOA *s = opaque;

    if (event == CHR_EVENT_OPENED) {
        s->up = true;
        if (USB_DEVICE(s)->configuration) {
            usb_wakeup(usb_ep_get(USB_DEVICE(s), USB_TOKEN_OUT, 2), 0);
        }
    } else if (event == CHR_EVENT_CLOSED) {
        phone_drop(s);
    }
}

static void usb_lab_aoa_reset(USBDevice *dev)
{
    USBLabAOA *s = USB_LAB_AOA(dev);

    timer_del(s->reattach);
    if (s->live) {
        phone_hangup(s);
        s->live = false;
    }
    s->stage = 0;
    s->used = 0;
    s->zlp = false;
    s->echoed = false;
}

static void usb_lab_aoa_switch(void *opaque)
{
    USBLabAOA *s = opaque;
    USBDevice *dev = USB_DEVICE(s);

    if (dev->usb_desc == &bootstrap) {
        usb_device_detach(dev);
        dev->usb_desc = &accessory;
        fprintf(stderr, "fixture detached\n");
        timer_mod(s->reattach, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 20);
    } else {
        Error *err = NULL;
        usb_device_attach(dev, &err);
        if (err) {
            fprintf(stderr, "fixture attach failed: %s\n", error_get_pretty(err));
            error_free(err);
            return;
        }
        fprintf(stderr, "fixture reattached as AOA\n");
    }
}

static void usb_lab_aoa_control(USBDevice *dev, USBPacket *p, int request,
                               int value, int index, int length, uint8_t *data)
{
    USBLabAOA *s = USB_LAB_AOA(dev);

    if (usb_desc_handle_control(dev, p, request, value, index, length, data) >= 0) {
        return;
    }
    if (dev->usb_desc == &bootstrap && value == 0) {
        if (request == (VendorDeviceRequest | AOA_GET_PROTOCOL) &&
            index == 0 && length == 2) {
            data[0] = 1;
            data[1] = 0;
            p->actual_length = 2;
            s->stage = 1;
            fprintf(stderr, "fixture AOA request 51\n");
            return;
        }
        /* This test peer expects all six strings in order. Never log their values. */
        if (request == (VendorDeviceOutRequest | AOA_SEND_STRING) &&
            (unsigned)index < 6 && s->stage == (unsigned)index + 1 &&
            length > 0 && length <= 256 && data[length - 1] == 0 &&
            g_utf8_validate((const char *)data, length - 1, NULL)) {
            s->stage++;
            fprintf(stderr, "fixture AOA request 52 index %d\n", index);
            return;
        }
        if (request == (VendorDeviceOutRequest | AOA_START) &&
            index == 0 && length == 0 && s->stage == 7) {
            /* The control status stage must complete before we disconnect. */
            timer_mod(s->reattach, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 10);
            fprintf(stderr, "fixture AOA request 53\n");
            return;
        }
    }
    p->status = USB_RET_STALL;
}

static void usb_lab_aoa_bridge(USBLabAOA *s, USBPacket *p)
{
    size_t n = p->iov.size;
    bool out = p->pid == USB_TOKEN_OUT && p->ep->nr == 2;
    bool in = p->pid == USB_TOKEN_IN && p->ep->nr == 1;

    /* A new relay may open only after reset retired the previous socket. */
    if (!s->up && !s->live && out && n <= FRAME_MAX) {
        p->status = USB_RET_NAK;
        return;
    }
    if (!s->up || !(in || (out && n <= FRAME_MAX))) {
        p->status = USB_RET_STALL;
        return;
    }
    s->live = true;

    if (out) {
        if (s->tx_len) {
            p->status = USB_RET_NAK;
            return;
        }
        fprintf(stderr, "fixture OUT %zu\n", n);
        if (n) {                    /* a zero-length packet carries no frame */
            stl_be_p(s->tx, n);
            usb_packet_copy(p, s->tx + FRAME_HEADER, n);
            s->tx_len = FRAME_HEADER + n;
            phone_flush(s);
        }
    } else {
        size_t length = s->rx_len < FRAME_HEADER ? 0 : ldl_be_p(s->rx);

        if (!length || s->rx_len < FRAME_HEADER + length) {
            if (s->echoed) {
                s->echoed = false;
                fprintf(stderr, "fixture pending IN\n");
            }
            p->status = USB_RET_NAK;
            return;
        }
        n = MIN(n, length - s->rx_pos);
        usb_packet_copy(p, s->rx + FRAME_HEADER + s->rx_pos, n);
        s->rx_pos += n;
        s->echoed = true;
        fprintf(stderr, "fixture IN %zu\n", n);
        /*
         * A short packet ends the frame. A multiple of 512 that exactly fills
         * the guest's read keeps it, so the next read gets the zero-length packet.
         */
        if (n < p->iov.size || (s->rx_pos == length && length % 512)) {
            s->rx_len = s->rx_pos = 0;
            qemu_chr_fe_accept_input(&s->phone);
        }
    }
}

static void usb_lab_aoa_data(USBDevice *dev, USBPacket *p)
{
    USBLabAOA *s = USB_LAB_AOA(dev);
    size_t n = p->iov.size;

    if (dev->usb_desc != &accessory || !dev->configuration) {
        p->status = USB_RET_STALL;
        return;
    }
    if (qemu_chr_fe_backend_connected(&s->phone)) {
        usb_lab_aoa_bridge(s, p);
        return;
    }

    if (p->pid == USB_TOKEN_OUT && p->ep->nr == 2) {
        if (n > sizeof(s->fifo)) {
            p->status = USB_RET_STALL;
            return;
        }
        if (n > sizeof(s->fifo) - s->used || s->zlp) {
            p->status = USB_RET_NAK;
            return;
        }
        usb_packet_copy(p, s->fifo + s->used, n);
        s->used += n;
        s->zlp = n == 0;
        fprintf(stderr, "fixture OUT %zu\n", n);
    } else if (p->pid == USB_TOKEN_IN && p->ep->nr == 1) {
        if (!s->used && !s->zlp) {
            if (s->echoed) {
                /* Report the first pending read after echo, not every retry. */
                s->echoed = false;
                fprintf(stderr, "fixture pending IN\n");
            }
            p->status = USB_RET_NAK;
            return;
        }
        n = MIN(n, s->used);
        usb_packet_copy(p, s->fifo, n);
        memmove(s->fifo, s->fifo + n, s->used - n);
        s->used -= n;
        s->echoed = true;
        if ((!n || n < p->iov.size) && !s->used) {
            s->zlp = false;
        }
        fprintf(stderr, "fixture IN %zu\n", n);
    } else {
        p->status = USB_RET_STALL;
    }
}

static void usb_lab_aoa_realize(USBDevice *dev, Error **errp)
{
    USBLabAOA *s = USB_LAB_AOA(dev);

    dev->usb_desc = s->negotiate ? &bootstrap : &accessory;
    usb_desc_init(dev);
    s->reattach = timer_new_ms(QEMU_CLOCK_VIRTUAL, usb_lab_aoa_switch, s);
    if (qemu_chr_fe_backend_connected(&s->phone)) {
        qemu_chr_fe_set_handlers(&s->phone, phone_can_read, phone_read, phone_event,
                                 NULL, s, NULL, true);
    }
}

static void usb_lab_aoa_unrealize(USBDevice *dev)
{
    USBLabAOA *s = USB_LAB_AOA(dev);

    phone_hangup(s);
    timer_free(s->reattach);
}

static const Property usb_lab_aoa_properties[] = {
    DEFINE_PROP_BOOL("negotiate", USBLabAOA, negotiate, false),
    DEFINE_PROP_CHR("chardev", USBLabAOA, phone),
};

static void usb_lab_aoa_class(ObjectClass *oc, const void *data)
{
    USBDeviceClass *uc = USB_DEVICE_CLASS(oc);
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->desc = "Synthetic AOA echo fixture";
    device_class_set_props(dc, usb_lab_aoa_properties);
    uc->product_desc = "Lab AOA echo fixture";
    uc->realize = usb_lab_aoa_realize;
    uc->unrealize = usb_lab_aoa_unrealize;
    uc->handle_attach = usb_desc_attach;
    uc->handle_reset = usb_lab_aoa_reset;
    uc->handle_control = usb_lab_aoa_control;
    uc->handle_data = usb_lab_aoa_data;
}

static const TypeInfo usb_lab_aoa_type = {
    .name = TYPE_USB_LAB_AOA,
    .parent = TYPE_USB_DEVICE,
    .instance_size = sizeof(USBLabAOA),
    .class_init = usb_lab_aoa_class,
};

static void usb_lab_aoa_register(void)
{
    type_register_static(&usb_lab_aoa_type);
}

type_init(usb_lab_aoa_register)
