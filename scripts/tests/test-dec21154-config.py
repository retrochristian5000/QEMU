#!/usr/bin/env python3
"""Compile the real DEC configuration/reset helpers with PCI config masks."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "hw/pci-bridge/dec.c").read_text()
bridge = (ROOT / "hw/pci/pci_bridge.c").read_text()
constants = "\n".join(re.findall(r"^#define DEC_21154_.*$", source, re.M))
start = source.index("static void dec_21154_init_config")
end = source.index("static void dec_21154_realize", start)
helpers = source[start:end]
io_start = bridge.index("static uint32_t pci_config_get_io_base")
io_end = bridge.index("static pcibus_t pci_config_get_memory_base", io_start)
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "standard-headers/linux/pci_regs.h"
#define PCI_CONFIG_SPACE_SIZE 256
typedef struct { uint8_t config[256], wmask[256]; } PCIDevice;
typedef PCIDevice DeviceState;
#define PCI_DEVICE(dev) (dev)
#define PCI_BRIDGE(dev) (dev)
static uint16_t pci_get_word(const uint8_t *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}
static void pci_set_word(uint8_t *p, uint16_t v)
{
    p[0] = v; p[1] = v >> 8;
}
static void pci_word_test_and_clear_mask(uint8_t *p, uint16_t mask)
{
    pci_set_word(p, pci_get_word(p) & ~mask);
}
static void pci_word_test_and_set_mask(uint8_t *p, uint16_t mask)
{
    pci_set_word(p, pci_get_word(p) | mask);
}
static void pci_bridge_reset(DeviceState *dev)
{
    dev->config[PCI_IO_BASE] &= PCI_IO_RANGE_TYPE_MASK;
    dev->config[PCI_IO_LIMIT] &= PCI_IO_RANGE_TYPE_MASK;
}
static void pci_bridge_update_mappings(PCIDevice *dev)
{
    assert(!(pci_get_word(dev->config + PCI_COMMAND) &
             (PCI_COMMAND_IO | PCI_COMMAND_MEMORY)));
}
static void write_config(PCIDevice *dev, int offset, uint32_t value, int len)
{
    for (int i = 0; i < len; ++i, value >>= 8) {
        unsigned mask = dev->wmask[offset + i];
        dev->config[offset + i] = (dev->config[offset + i] & ~mask) |
                                  (value & mask);
    }
}
''' + constants + "\n" + helpers + bridge[io_start:io_end] + r'''
int main(void)
{
    PCIDevice d = {0};
    /* Generic PCI bridge initialization and capability-list bit. */
    memset(d.wmask + 0x40, 0xff, 0xc0);
    d.wmask[PCI_IO_BASE] = d.wmask[PCI_IO_LIMIT] = PCI_IO_RANGE_MASK & 0xff;
    pci_set_word(d.config + PCI_STATUS,
                 PCI_STATUS_CAP_LIST | PCI_STATUS_66MHZ | PCI_STATUS_FAST_BACK);
    dec_21154_init_config(&d);
    assert(pci_get_word(d.config + PCI_STATUS) == 0x02b0);
    assert(pci_get_word(d.config + PCI_SEC_STATUS) == 0x02a0);
    assert(pci_get_word(d.config + DEC_21154_ARBITER_CONTROL) == 0x0200);
    for (unsigned value = 0; value <= UINT16_MAX; ++value) {
        write_config(&d, DEC_21154_ARBITER_CONTROL, value, 2);
        assert(pci_get_word(d.config + DEC_21154_ARBITER_CONTROL) ==
               (value & 0x03ff));
    }
    write_config(&d, PCI_IO_BASE, 0x21, 1);
    write_config(&d, PCI_IO_BASE_UPPER16, 0x1234, 2);
    assert(pci_config_get_io_base(&d, PCI_IO_BASE, PCI_IO_BASE_UPPER16) ==
           0x12342000);
    write_config(&d, PCI_IO_LIMIT_UPPER16, 0x5678, 2);
    for (int i = 0x44; i < 0x64; ++i) {
        write_config(&d, i, 0xff, 1);
        assert(d.config[i] == 0);
    }
    for (int i = 0x6b; i < 0xdc; ++i) {
        write_config(&d, i, 0xff, 1);
        assert(d.config[i] == 0);
    }
    for (int i = 0xe4; i < 0x100; ++i) {
        write_config(&d, i, 0xff, 1);
        assert(d.config[i] == 0);
    }
    pci_set_word(d.config + PCI_COMMAND, PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    dec_21154_reset(&d);
    assert(pci_get_word(d.config + PCI_IO_BASE_UPPER16) == 0);
    assert(pci_get_word(d.config + PCI_IO_LIMIT_UPPER16) == 0);
    assert(d.config[PCI_IO_BASE] == 1 && d.config[PCI_IO_LIMIT] == 1);
    assert(pci_get_word(d.config + DEC_21154_ARBITER_CONTROL) == 0x0200);
    assert(pci_get_word(d.config + PCI_SEC_STATUS) == 0x02a0);
    puts("65536 arbiter writes, 32-bit I/O decode, reserved registers and reset passed");
}
'''
with tempfile.TemporaryDirectory(prefix="dec21154-") as td:
    path = Path(td)
    (path / "fixture.c").write_text(fixture)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                    str(ROOT / "include"), str(path / "fixture.c"),
                    "-o", str(path / "fixture")], check=True)
    subprocess.run([str(path / "fixture")], check=True)

# Exercise the actual mini-Kconfig selections. The bridge must be available
# outside UniNorth, without implicitly inserting it on every PCI machine.
def kconfig_section(path, name):
    contents = (ROOT / path).read_text()
    return re.search(r"^config " + name + r"\n(?:[ \t].*\n)*",
                     contents, re.M).group()


with tempfile.TemporaryDirectory(prefix="dec21154-selection-") as td:
    path = Path(td)
    (path / "Kconfig").write_text(
        "config PCI\n    bool\n\nconfig OPENPIC\n    bool\n\n"
        + kconfig_section("hw/pci-bridge/Kconfig", "DEC_PCI")
        + kconfig_section("hw/pci-host/Kconfig", "UNIN_PCI")
        + kconfig_section("hw/pci-host/Kconfig", "GRACKLE_PCI")
    )
    meson = (ROOT / "hw/pci-bridge/meson.build").read_text()
    selector = re.search(
        r"pci_ss\.add\(when: '(CONFIG_[A-Z_]+)', if_true: files\('dec\.c'\)\)",
        meson,
    ).group(1)
    cases = [
        (["CONFIG_UNIN_PCI=y"], True),
        (["CONFIG_GRACKLE_PCI=y", "CONFIG_DEC_PCI=y"], True),
        (["CONFIG_GRACKLE_PCI=y"], False),
        (["CONFIG_PCI=y", "CONFIG_DEC_PCI=y"], True),
        (["CONFIG_PCI=y"], False),
    ]
    for selections, expected in cases:
        (path / "config").write_text("\n".join(selections) + "\n")
        result = subprocess.check_output(
            [sys.executable, str(ROOT / "scripts/minikconf.py"),
             str(path / "out"), str(path / "deps"),
             str(path / "Kconfig"), str(path / "config")],
            text=True,
        ).splitlines()
        assert (selector + "=y" in result) == expected, (selections, result)
    print("5 DEC bridge build-selection cases passed")
