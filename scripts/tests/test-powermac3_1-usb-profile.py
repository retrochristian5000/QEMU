#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify that KeyLargo USB settings do not affect PCI expansion controllers."""
import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument("--qemu", type=Path)
args = parser.parse_args()
profile = (ROOT / "hw/ppc/powermac3_1.c").read_text()
source = (ROOT / "hw/ppc/mac_newworld.c").read_text()
assert 'compat_props_add(mc->compat_props, sawtooth_compat' not in profile, (
    "board-wide OHCI properties also change expansion cards")
start = source.index("static void core99_create_ohci(")
end = source.index("\n/* PowerPC Mac99 hardware initialisation */", start)
helper = source[start:end]
assert "core99_create_ohci(south_pci_bus," in source[end:]
assert "core99_create_ohci(south_pci_bus, PCI_DEVFN(9, 0), true);" in source[end:]
harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { int dummy; } PCIBus;
typedef struct {
    int slot;
    unsigned ports, id, size;
    bool realized;
} PCIDevice, DeviceState;
#define DEVICE(x) (x)
static PCIDevice device;
static void *error_fatal;
static PCIDevice *pci_new(int slot, const char *type)
{
    assert(!strcmp(type, "pci-ohci"));
    device = (PCIDevice){slot, 3, 0x003f, 256, false};
    return &device;
}
static void qdev_prop_set_uint32(DeviceState *d, const char *name, uint32_t val)
{
    assert(!d->realized);
    if (!strcmp(name, "num-ports")) d->ports = val;
    else if (!strcmp(name, "bar-size")) d->size = val;
    else assert(0);
}
static void qdev_prop_set_uint16(DeviceState *d, const char *name, uint16_t val)
{
    assert(!d->realized && !strcmp(name, "device-id"));
    d->id = val;
}
static void pci_realize_and_unref(PCIDevice *d, PCIBus *bus, void **err)
{
    assert(bus && err == &error_fatal);
    d->realized = true;
}
'''
main = r'''
int main(void)
{
    PCIBus bus = {0};
    for (int slot = 8; slot <= 9; ++slot) {
        for (int keylargo = 0; keylargo <= 1; ++keylargo) {
            core99_create_ohci(&bus, slot << 3, keylargo);
            assert(device.realized && device.slot == slot << 3);
            assert(device.ports == (keylargo ? 2 : 3));
            assert(device.id == (keylargo ? 0x0019 : 0x003f));
            assert(device.size == (keylargo ? 4096 : 256));
        }
    }
    puts("Four board/generic OHCI realization cases passed");
}
'''
with tempfile.TemporaryDirectory(prefix="sawtooth-usb-") as tmp:
    work = Path(tmp)
    test = work / "test.c"
    test.write_text(harness + helper + main)
    compiler = shlex.split(os.environ.get("CC", "cc"))
    exe = work / "test"
    subprocess.run(compiler + ["-Wall", "-Wextra", "-Werror", str(test),
                               "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

    if args.qemu:
        rom = work / "test.rom"
        rom.write_bytes(bytes(1024 * 1024))
        for machine in ("mac99", "powermac3_1"):
            command = [str(args.qemu.resolve()), "-M", machine, "-bios", str(rom),
                       "-display", "none", "-audio", "none", "-nodefaults",
                       "-serial", "none", "-monitor", "none", "-usb",
                       "-device", "pci-ohci,id=expansion", "-S", "-qmp", "stdio"]
            qmp = [{"execute": "qmp_capabilities", "id": "caps"},
                   {"execute": "query-pci", "id": "pci"},
                   {"execute": "qom-get", "arguments": {
                       "path": "/machine/peripheral/expansion",
                       "property": "num-ports"}, "id": "ports"},
                   {"execute": "quit", "id": "quit"}]
            result = subprocess.run(command, input="\n".join(map(json.dumps, qmp)) + "\n",
                                    capture_output=True, text=True, timeout=30)
            assert result.returncode == 0, result.stderr + result.stdout
            replies = {r.get("id"): r for r in map(json.loads, result.stdout.splitlines())}
            assert replies["ports"]["return"] == 3, replies
            devices = []
            def walk(buses):
                for device in buses:
                    if device.get("class_info", {}).get("class") == 0x0c03:
                        devices.append(device)
                    walk(device.get("pci_bridge", {}).get("devices", []))
            for bus in replies["pci"]["return"]:
                walk(bus["devices"])
            expansion = [d for d in devices if d.get("qdev_id") == "expansion"]
            onboard = [d for d in devices if d.get("qdev_id") != "expansion"]
            assert len(expansion) == 1, devices
            def check(d, product, size):
                assert d["id"]["vendor"] == 0x106b, d
                assert d["id"]["device"] == product, d
                assert any(r.get("bar") == 0 and r.get("size") == size
                           for r in d["regions"]), d
            check(expansion[0], 0x003f, 256)
            if machine == "powermac3_1":
                assert len(onboard) == 2, devices
                assert {d["slot"] for d in onboard} == {8, 9}, devices
                for d in onboard:
                    check(d, 0x0019, 4096)
            else:
                assert len(onboard) == 1, devices
                check(onboard[0], 0x003f, 256)
            print(f"{machine}: onboard and expansion USB PCI profiles verified")
