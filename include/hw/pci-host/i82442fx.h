/* Intel 82442FX companion data bus accelerator.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_PCI_HOST_I82442FX_H
#define HW_PCI_HOST_I82442FX_H

#include "hw/core/qdev.h"

#define TYPE_I82442FX "i82442fx-dbx"

void i82442fx_set_dbc(DeviceState *dev, uint8_t dbc);

#endif
