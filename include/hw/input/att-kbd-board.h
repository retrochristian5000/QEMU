/*
 * Shared AT&T PC 6300 keyboard board interface.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_INPUT_ATT_KBD_BOARD_H
#define HW_INPUT_ATT_KBD_BOARD_H

#include "hw/core/irq.h"
#include "hw/input/intel-8741-device.h"
#include "hw/input/att-kbd302-io.h"

void att_kbd_board_pump(Intel8741State *controller, qemu_irq irq);
uint8_t att_kbd_board_read(Intel8741State *controller, qemu_irq irq,
                           unsigned int port);
void att_kbd_board_write(Intel8741State *controller, qemu_irq irq,
                         unsigned int port, uint8_t value);
bool att_kbd_board_port_available(unsigned int model, unsigned int port,
                                  Error **errp);

#endif
