#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise ATI register byte lanes and live scanout endian updates."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[2] / "hw/display/ati.c").read_text()

def extract(signature):
    start = src.index(signature)
    return src[start:src.index("\n}", start) + 2]

helpers = "\n".join(extract(s) for s in (
    "static void ati_update_fb_endian(",
    "static inline uint32_t ati_reg_read_offs(",
    "static inline void ati_reg_write_offs(",
))
assert src.count("case CNFG_CNTL ... CNFG_CNTL + 3:") == 2
assert src.count("case MM_INDEX ... MM_INDEX + 3:") == 2
assert src.count("(s->regs.mm_index & ~BIT(31)) + addr - MM_DATA") == 2
assert "memory_region_set_dirty(&s->vga.vram, idx, size);" in src
assert "if (s->mode == EXT_MODE) {\n            ati_update_fb_endian(s);" in src

harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define BITS_PER_BYTE 8
#define APER_0_ENDIAN 3U
#define APER_1_ENDIAN 12U
typedef struct {
    struct { uint32_t config_cntl; } regs;
    struct { bool big_endian_fb; } vga;
} ATIVGAState;
static uint32_t extract32(uint32_t v, int start, int len)
{
    assert(start >= 0 && len > 0 && start + len <= 32);
    return (v >> start) & (UINT32_MAX >> (32 - len));
}
static uint32_t deposit32(uint32_t v, int start, int len, uint32_t data)
{
    assert(start >= 0 && len > 0 && start + len <= 32);
    uint32_t mask = (UINT32_MAX >> (32 - len)) << start;
    return (v & ~mask) | ((data << start) & mask);
}
''' + helpers + r'''
int main(void)
{
    ATIVGAState s = {0};
    uint32_t reg = 0x89abcdef;
    assert(ati_reg_read_offs(reg, 0, 4) == reg);
    assert(ati_reg_read_offs(reg, 0, 1) == 0xef);
    assert(ati_reg_read_offs(reg, 1, 1) == 0xcd);
    assert(ati_reg_read_offs(reg, 2, 2) == 0x89ab);
    assert(ati_reg_read_offs(reg, 3, 2) == 0);
    ati_reg_write_offs(&reg, 1, 0x1234, 2);
    assert(reg == 0x891234ef);
    ati_reg_write_offs(&reg, 3, 0xffff, 2);
    assert(reg == 0x891234ef);
    ati_reg_write_offs(&reg, 0, 0xdeadbeef, 4);
    assert(reg == 0xdeadbeef);
    for (unsigned bits = 0; bits < 16; bits++) {
        s.regs.config_cntl = 0x100 | bits;
        ati_update_fb_endian(&s);
        assert(s.vga.big_endian_fb == (bits != 0));
    }
    s.regs.config_cntl = 0x102;
    ati_update_fb_endian(&s);
    ati_reg_write_offs(&s.regs.config_cntl, 0, 0, 1);
    ati_update_fb_endian(&s);
    assert(s.regs.config_cntl == 0x100 && !s.vga.big_endian_fb);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(harness)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c99", "-Wall", "-Wextra", "-Werror", str(c),
                    "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("ATI register lanes and live endian updates: passed")
