#!/usr/bin/env python3
"""Test the CF6 resistor strap and GR16/GR17 read/write paths."""

import os
import re
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
src = (ROOT / "hw/display/cirrus_vga.c").read_text()


def function(signature):
    start = src.index(signature)
    return src[start:src.index("\n}", start) + 2]


read_start = src.index("static int cirrus_vga_read_gr(")
read_end = src.index("    if (reg_index == 0x23)", read_start)
writer = src.index("cirrus_vga_write_gr(CirrusVGAState * s, unsigned reg_index, int reg_value)\n{")
write_start = writer + re.search(r"    if \([^\n]*reg_index == 0x16\) \{",
                                 src[writer:]).start()
write_end = src.index("    if (s->device_id == CIRRUS_ID_CLGD5430)", write_start)
reset = function("static bool cirrus_gd5446_has_gr17(") + "\n" + function(
    "static void cirrus_gd5446_reset_feature_connector(")
reset_body = function("static void cirrus_reset(")
assert reset_body.index("vga_common_reset(") < reset_body.index(
    "cirrus_gd5446_reset_feature_connector(s);")
assert 'DEFINE_PROP_BOOL("md54-pulldown"' in src
harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "cirrus_vga_vport.h"
enum { CIRRUS_GD5446_REV_GENERIC, CIRRUS_GD5446_REV_A, CIRRUS_GD5446_REV_B };
typedef struct {
    struct { uint8_t gr[256]; void (*update_retrace_info)(void *); } vga;
    int gd5446_revision;
    bool md54_pulldown;
    unsigned line;
} CirrusVGAState;
static void cirrus_gd5446_update_retrace_info(void *vga) { (void)vga; }
static unsigned cirrus_gd5446_display_line(CirrusVGAState *s) { return s->line; }
''' + reset + "\n" + src[read_start:read_end] + r'''
    return s->vga.gr[reg_index];
}
static void write_gr(CirrusVGAState *s, unsigned reg_index, int reg_value)
{
''' + src[write_start:write_end] + r'''
}
int main(void)
{
    unsigned cases = 0;
    for (unsigned rev = CIRRUS_GD5446_REV_A;
         rev <= CIRRUS_GD5446_REV_B; ++rev) {
        for (unsigned pull = 0; pull <= 1; ++pull) {
            CirrusVGAState s = {0};
            s.gd5446_revision = rev;
            s.md54_pulldown = pull;
            s.vga.update_retrace_info = cirrus_gd5446_update_retrace_info;
            for (unsigned boot = 0; boot < 2; ++boot) {
                cirrus_gd5446_reset_feature_connector(&s);
                assert((cirrus_vga_read_gr(&s, 0x17) & 0xfc) == (pull ? 8 : 0));
                for (unsigned val = 0; val < 256; ++val) {
                    write_gr(&s, 0x16, val);
                    write_gr(&s, 0x17, val);
                    for (unsigned high = 0; high < 4; ++high) {
                        s.line = (high << 8) | 0x5a;
                        assert(cirrus_vga_read_gr(&s, 0x16) == 0x5a);
                        assert((unsigned)cirrus_vga_read_gr(&s, 0x17) ==
                               ((val & 0x6c) | high));
                        ++cases;
                    }
                }
            }
        }
    }
    printf("%u CF6 and GR17 register/counter combinations passed\n", cases);
}
'''
with tempfile.TemporaryDirectory(prefix="cirrus-strap-") as td:
    p = Path(td)
    (p / "fixture.c").write_text(harness)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                    str(ROOT / "hw/display"), str(p / "fixture.c"),
                    "-o", str(p / "fixture")], check=True)
    subprocess.run([str(p / "fixture")], check=True)
