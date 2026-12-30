#!/usr/bin/env python3
"""Check legacy VGA plane-enable writes for all Cirrus revision paths."""

import argparse
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path,
                    default=Path(__file__).resolve().parents[2]
                    / "hw/display/cirrus_vga.c")
source = parser.parse_args().source.read_text()
io = source.index("static void cirrus_vga_ioport_write(")
start = source.index("            case 0x12:", io)
end = source.index("            case 0x13:", start)
case = source[start:end]

program = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#define CIRRUS_GD5446_REV_B 2
typedef struct {
    uint8_t ar[32];
    int graphic_mode;
} VGACommonState;
typedef struct {
    unsigned gd5446_revision;
} CirrusVGAState;

static void write_plane_enable(CirrusVGAState *c, VGACommonState *s,
                               uint64_t val)
{
    unsigned index = 0x12;
    (void)c;
    switch (index) {
""" + case + r"""
    }
}

int main(void)
{
    unsigned checks = 0;

    /* No revision (older chips), revision A and revision B. */
    for (unsigned rev = 0; rev < 3; rev++) {
        CirrusVGAState c = { .gd5446_revision = rev };
        for (unsigned old = 0; old < 64; old++) {
            for (unsigned val = 0; val < 256; val++) {
                VGACommonState s = { .graphic_mode = 1 };

                s.ar[0x12] = old;
                write_plane_enable(&c, &s, val);
                assert(s.ar[0x12] == (val & 0x3f));
                if (s.graphic_mode != (((old ^ val) & 0xf) ? -1 : 1)) {
                    fprintf(stderr, "revision %u, AR12 %#x -> %#x: "
                            "redraw state %d\n", rev, old, val,
                            s.graphic_mode);
                    assert(0);
                }
                checks++;
            }
        }
    }
    printf("%u Cirrus legacy plane-enable writes passed\n", checks);
}
"""

with tempfile.TemporaryDirectory() as temp:
    c = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    c.write_text(program)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
