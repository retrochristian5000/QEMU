#!/usr/bin/env python3
"""Compile Rage 128 driver-facing MMIO cases with a small PCI/IRQ fixture."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
src = (ROOT / "hw/display/ati.c").read_text()


def function(signature):
    start = src.index(signature)
    return src[start:src.index("\n}", start) + 2]


def cases(start, end, writer=False):
    offset = src.index("static void ati_mm_write" if writer
                       else "static uint64_t ati_mm_read")
    start = src.index(start, offset)
    return src[start:src.index(end, start)]


harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define BIT(n) (1u << (n))
#define BITS_PER_BYTE 8
#define PCI_DEVICE_ID_ATI_RAGE128_PF 0x5046
#define PCI_BASE_ADDRESS_0 0x10
#define PCI_BASE_ADDRESS_2 0x18
#include "ati_regs.h"
typedef struct {
    struct { uint32_t gen_int_cntl, gen_int_status, dac_cntl; } regs;
    struct { uint32_t vram_size; bool dac_8bit; } vga;
    uint32_t dev_id, linear_aper_sz, linear_aper, mm;
    uint32_t dev[8];
    int vblank_timer;
    unsigned starts, updates;
} ATIVGAState;
static uint32_t extract32(uint32_t v, int start, int len)
{
    return (v >> start) & (UINT32_MAX >> (32 - len));
}
static uint32_t deposit32(uint32_t v, int start, int len, uint32_t data)
{
    uint32_t mask = (UINT32_MAX >> (32 - len)) << start;
    return (v & ~mask) | ((data << start) & mask);
}
static uint32_t pci_default_read_config(void *d, unsigned reg, unsigned size)
{
    (void)size;
    return ((uint32_t *)d)[reg / 4];
}
static uint32_t memory_region_size(uint32_t *size) { return *size; }
static void timer_del(int *t) { *t = 0; }
static void ati_vga_update_irq(ATIVGAState *s) { ++s->updates; }
static void ati_vga_vblank_irq(ATIVGAState *s)
{
    ++s->starts;
    s->vblank_timer = 1;
    s->regs.gen_int_status |= 1;
    ati_vga_update_irq(s);
}
''' + function("static inline uint32_t ati_reg_read_offs(") + "\n" + function(
    "static inline void ati_reg_write_offs(") + r'''
static uint32_t read_reg(ATIVGAState *s, unsigned addr, unsigned size)
{
    uint32_t val = 0;
    switch (addr) {
''' + cases("case GEN_INT_CNTL", "case CRTC_GEN_CNTL") + cases(
    "case DAC_CNTL", "case GPIO_VGA_DDC") + cases(
    "case CNFG_MEMSIZE", "case HOST_PATH_CNTL") + r'''
    default: break;
    }
    return val;
}
static void write_reg(ATIVGAState *s, unsigned addr,
                      uint64_t data, unsigned size)
{
    (void)size;
    switch (addr) {
''' + cases("case GEN_INT_CNTL", "case CRTC_GEN_CNTL", True) + cases(
    "case DAC_CNTL", "/*\n     * GPIO regs", True) + r'''
    default: break;
    }
}
int main(void)
{
    ATIVGAState s = {0};
    s.dev_id = PCI_DEVICE_ID_ATI_RAGE128_PF;
    s.vga.vram_size = 0x01000000;
    s.linear_aper = s.linear_aper_sz = 0x04000000;
    s.mm = 0x4000;
    s.dev[PCI_BASE_ADDRESS_0 / 4] = 0x90000008;
    s.dev[PCI_BASE_ADDRESS_2 / 4] = 0xf1000000;
    unsigned cases = 0;
    const unsigned regs[] = {CNFG_MEMSIZE, CONFIG_APER_0_BASE,
        CONFIG_APER_1_BASE, CONFIG_APER_SIZE, CONFIG_REG_1_BASE,
        CONFIG_REG_APER_SIZE, GEN_INT_CNTL, GEN_INT_STATUS, DAC_CNTL};
    for (unsigned model = 0; model < 2; ++model) {
        s.dev_id = model ? 0x5159 : PCI_DEVICE_ID_ATI_RAGE128_PF;
        s.regs.gen_int_cntl = 0x12345678;
        s.regs.gen_int_status = 0x87654321;
        s.regs.dac_cntl = 0x89abcdef;
        for (unsigned relocation = 0; relocation < 4; ++relocation) {
            s.dev[PCI_BASE_ADDRESS_0 / 4] = 0x90000008 + (relocation << 26);
            uint32_t bar = s.dev[PCI_BASE_ADDRESS_0 / 4] & 0xfffffff0;
            assert(read_reg(&s, CNFG_MEMSIZE, 4) == 0x01000000);
            assert(read_reg(&s, CONFIG_APER_0_BASE, 4) == bar);
            assert(read_reg(&s, CONFIG_APER_1_BASE, 4) ==
                   bar + (model ? 0 : 0x02000000));
            assert(read_reg(&s, CONFIG_APER_SIZE, 4) == 0x02000000);
            for (unsigned r = 0; r < sizeof(regs) / sizeof(regs[0]); ++r) {
                uint32_t full = read_reg(&s, regs[r], 4);
                for (unsigned width = 1; width <= 4; width *= 2) {
                    for (unsigned lane = 0; lane + width <= 4; lane += width) {
                        assert(read_reg(&s, regs[r] + lane, width) ==
                               extract32(full, 8 * lane, 8 * width));
                        ++cases;
                    }
                }
            }
        }
        s.regs.gen_int_cntl = s.regs.gen_int_status = 0;
        s.starts = 0;
        write_reg(&s, GEN_INT_CNTL, 1, 1);
        assert(s.regs.gen_int_cntl == 1 && s.starts == 1);
        write_reg(&s, GEN_INT_STATUS, 1, 1);
        assert(!(s.regs.gen_int_status & 1));
        write_reg(&s, GEN_INT_CNTL + 1, 0x12, 1);
        assert(s.regs.gen_int_cntl == 0x1201 && s.starts == 1);
        assert(!(s.regs.gen_int_status & 1));
        s.regs.gen_int_status = model ? 0x08000201 : 0x00000401;
        write_reg(&s, GEN_INT_STATUS + 1, model ? 2 : 4, 1);
        assert(s.regs.gen_int_status == (model ? 0x08000001 : 1));
        write_reg(&s, GEN_INT_CNTL, 0, 1);
        assert(!s.vblank_timer && s.regs.gen_int_cntl == 0x1200);
        s.regs.dac_cntl = 0;
        write_reg(&s, DAC_CNTL + 1, 1, 1);
        assert(s.vga.dac_8bit);
        write_reg(&s, DAC_CNTL + 3, 0xfe, 1);
        assert(s.vga.dac_8bit && s.regs.dac_cntl == 0xfe000100);
        write_reg(&s, DAC_CNTL + 1, 0, 1);
        assert(!s.vga.dac_8bit && s.regs.dac_cntl == 0xfe000000);
    }
    printf("%u geometry/status lane reads; partial interrupt/DAC writes passed\n", cases);
}
'''
with tempfile.TemporaryDirectory(prefix="ati-agp-registers-") as td:
    p = Path(td)
    (p / "fixture.c").write_text(harness)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I",
                    str(ROOT / "hw/display"), str(p / "fixture.c"),
                    "-o", str(p / "fixture")], check=True)
    subprocess.run([str(p / "fixture")], check=True)
