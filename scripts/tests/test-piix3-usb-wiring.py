#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise actual PC PIRQ mapping for integrated and slot-attached devices."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "hw/i386/pc_piix.c").read_text()
start = source.index("static int pc_pci_slot_get_pirq(")
body = source[start:source.index("\n}", start) + 2]
program = r"""
#include <assert.h>
#include <stddef.h>
typedef struct Object {struct Object *parent; int type;} Object;
typedef struct PCIDevice {Object obj; unsigned devfn;} PCIDevice;
typedef struct PIIXState {Object obj; struct {PCIDevice dev;} uhci;} PIIXState;
#define OBJECT(p) ((Object *)(p))
#define TYPE_PIIX3_DEVICE 3
#define PIIX_PCI_DEVICE(p) ((PIIXState *)(p))
#define PCI_SLOT(p) ((p) >> 3)
static __attribute__((unused)) Object *object_dynamic_cast(Object *o, int t)
{
    return o->type == t ? o : NULL;
}
""" + body + r"""
int main(void)
{
    for (unsigned slot = 0; slot < 32; slot++) {
        for (unsigned pin = 0; pin < 4; pin++) {
            for (unsigned chipset = 3; chipset <= 4; chipset++) {
                PIIXState sb = {.obj.type = chipset};
                PCIDevice card = {.obj.parent = &sb.obj,
                                  .devfn = (slot << 3) | 2};
                sb.uhci.dev = card;
                int swizzled = (pin + slot - 1) & 3;
                assert(pc_pci_slot_get_pirq(&sb.uhci.dev, pin) ==
                        (chipset == 3 && pin == 3 ? 3 : swizzled));
                assert(pc_pci_slot_get_pirq(&card, pin) == swizzled);
                card.obj.parent = NULL;
                assert(pc_pci_slot_get_pirq(&card, pin) == swizzled);
            }
        }
    }
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="piix3-usb-pin-") as tmp:
    p = Path(tmp)
    (p / "test.c").write_text(program)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall",
                    "-Wextra", "-Werror", str(p / "test.c"),
                    "-o", str(p / "test")], check=True)
    subprocess.run([str(p / "test")], check=True)
print("768 PIIX3/PIIX4 integrated and slot USB PIRQ cases passed")
