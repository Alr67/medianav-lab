/* SPDX-License-Identifier: MIT */
/* Synthetic AOA 1.0 accessory endpoint for the Media Nav EHCI smoke test. */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/core/qdev-properties.h"
#include "hw/usb/usb.h"
#include "hw/usb/desc.h"

#define TYPE_USB_LAB_AOA "usb-lab-aoa"
OBJECT_DECLARE_SIMPLE_TYPE(USBLabAOA, USB_LAB_AOA)

enum { AOA_GET_PROTOCOL = 51, AOA_SEND_STRING = 52, AOA_START = 53 };

struct USBLabAOA {
    USBDevice parent_obj;
    bool negotiate;
    unsigned stage;
    QEMUTimer *reattach;
    uint8_t fifo[16384];
    size_t used;
    bool zlp;
    bool echoed;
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

static void usb_lab_aoa_reset(USBDevice *dev)
{
    USBLabAOA *s = USB_LAB_AOA(dev);

    timer_del(s->reattach);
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

static void usb_lab_aoa_data(USBDevice *dev, USBPacket *p)
{
    USBLabAOA *s = USB_LAB_AOA(dev);
    size_t n = p->iov.size;

    if (dev->usb_desc != &accessory || !dev->configuration) {
        p->status = USB_RET_STALL;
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
}

static void usb_lab_aoa_unrealize(USBDevice *dev)
{
    timer_free(USB_LAB_AOA(dev)->reattach);
}

static const Property usb_lab_aoa_properties[] = {
    DEFINE_PROP_BOOL("negotiate", USBLabAOA, negotiate, false),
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
