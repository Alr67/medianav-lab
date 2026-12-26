/* SPDX-License-Identifier: MIT */
#ifndef MEDIANAV_UART_H
#define MEDIANAV_UART_H

#include "qemu/typedefs.h"

typedef struct MediaNavUart MediaNavUart;

MediaNavUart *medianav_uart_init(qemu_irq irq);
bool medianav_uart_read(MediaNavUart *uart, unsigned offset, uint32_t *value);
bool medianav_uart_write(MediaNavUart *uart, unsigned offset, uint32_t value);
void medianav_uart_receive(MediaNavUart *uart, unsigned baud, uint8_t byte);
void medianav_gps_init(MediaNavUart *uart);

#endif
