#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the actual parallel ATA jumper and IDENTIFY word 93 logic."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
dev = (root / "hw/ide/ide-dev.c").read_text()
ata = (root / "hw/ide/ata.c").read_text()
resolver = dev[dev.index("static bool ide_resolve_jumper("):
               dev.index("static void ide_qdev_realize(")]
identify = ata[ata.index("uint16_t ide_identify_reset_word("):
               ata.index("void ide_identify(IDEState")]
stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint32_t unit; const char *jumper; } IDEDevice;
typedef struct { unsigned max_units; IDEDevice *master, *slave; } IDEBus;
typedef struct { unsigned unit; IDEBus *bus; } IDEState;
typedef int Error;
#define error_setg(errp, ...) (**(errp) = 1)
"""
checks = r"""
int main(void)
{
    const char *modes[] = {NULL, "auto", "master", "slave",
                           "cable-select", "", "unknown"};
    const uint32_t units[] = {UINT32_MAX, 0, 1, 2, 255};
    unsigned checks = 0;
    for (unsigned m = 0; m < 7; m++) {
        for (unsigned u = 0; u < 5; u++) {
            for (unsigned n = 1; n <= 2; n++) {
                IDEBus bus = { .max_units = n };
                IDEDevice dev = { units[u], modes[m] };
                Error error = 0, *err = &error;
                bool valid = m < 2 || (n == 2 &&
                    ((m == 2 && (u == 0 || u == 1)) ||
                     (m == 3 && (u == 0 || u == 2)) ||
                     (m == 4 && (u == 1 || u == 2))));
                assert(ide_resolve_jumper(&dev, &bus, &err) == valid);
                assert(error == !valid);
                assert(dev.unit == (valid && m == 2 ? 0 :
                                    valid && m == 3 ? 1 : units[u]));
                checks++;
            }
        }
    }
    const uint16_t master_word[] = {0x600f, 0x600f, 0x600b, 0x600d};
    const uint16_t slave_word[] = {0x6f00, 0x6f00, 0x6b00, 0x6d00};
    for (unsigned master = 0; master < 4; master++) {
        for (unsigned slave = 0; slave < 4; slave++) {
            for (unsigned present = 0; present < 2; present++) {
                IDEDevice d0 = {0, modes[master == 3 ? 4 : master]};
                IDEDevice d1 = {1, modes[slave > 1 ? slave + 1 : slave]};
                IDEBus bus = {2, &d0, present ? &d1 : NULL};
                IDEState s = {0, &bus};
                assert(ide_identify_reset_word(&s) ==
                       (master_word[master] | (present ? 0x30 : 0)));
                checks++;
                if (present) {
                    s.unit = 1;
                    assert(ide_identify_reset_word(&s) == slave_word[slave]);
                    checks++;
                }
                s.unit = 0;
                bus.max_units = 1;
                assert(ide_identify_reset_word(&s) == 0);
                checks++;
            }
        }
    }
    printf("%u IDE jumper selection and IDENTIFY reset-word checks passed\n",
           checks);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "jumpers.c"
    binary = Path(tmp) / "jumpers"
    source.write_text(stub + resolver + identify + checks)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
