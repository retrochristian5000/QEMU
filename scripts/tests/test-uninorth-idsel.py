#!/usr/bin/env python3
"""Exercise actual UniNorth PCI address-select decoding and data callbacks."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "hw/pci-host/uninorth.c").read_text()
start = source.index("static ", source.index("static void pci_unin_set_irq") + 1)
end = source.index("static const MemoryRegionOps unin_data_ops", start)
fixture = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t hwaddr;
typedef struct { uint32_t config_reg; void *bus; } PCIHostState;
typedef PCIHostState UNINHostState;
#define PCI_HOST_BRIDGE(s) (s)
#define PCI_FUNC(f) ((f) & 7)
#define PCI_DEVFN(s, f) ((((s) & 31) << 3) | ((f) & 7))
#define trace_unin_get_config_reg(...) ((void)0)
#define trace_unin_data_write(...) ((void)0)
#define trace_unin_data_read(...) ((void)0)
static unsigned reads, writes;
static uint32_t last_addr;
static unsigned ctz32(uint32_t n)
{
    return n ? __builtin_ctz(n) : 32;
}
static void pci_data_write(void *bus, uint32_t addr, uint32_t val, unsigned len)
{
    (void)bus; (void)val; (void)len;
    last_addr = addr;
    ++writes;
}
static uint32_t pci_data_read(void *bus, uint32_t addr, unsigned len)
{
    (void)bus; (void)len;
    last_addr = addr;
    ++reads;
    return 0x12345678;
}
''' + source[start:end] + r'''
int main(void)
{
    UNINHostState host = {0};

    /* All 20 unambiguous CFA0 IDSEL pins, including multi-pin selects. */
    for (uint32_t mask = 0; mask < (1u << 20); ++mask) {
        bool single = mask && !(mask & (mask - 1));
        host.config_reg = mask << 11;
        reads = writes = 0;
        uint64_t value = unin_data_read(&host, 0, 4);
        unin_data_write(&host, 0, 0xdeadbeef, 4);
        if (single) {
            assert(reads == 1 && writes == 1);
            assert(value == 0x12345678);
            assert(last_addr == (PCI_DEVFN(ctz32(mask) + 11, 0) << 8));
        } else {
            assert(reads == 0 && writes == 0);
            assert(value == UINT32_MAX);
        }
    }

    /* Native one-hot selects preserve function and all eight data lanes. */
    for (unsigned slot = 11; slot < 31; ++slot) {
        for (unsigned fn = 0; fn < 8; ++fn) {
            for (unsigned reg = 0; reg < 256; ++reg) {
                host.config_reg = (1u << slot) | (fn << 8) | (reg & ~3u);
                unin_data_read(&host, reg & 7, 1);
                assert(last_addr == ((PCI_DEVFN(slot, fn) << 8) | reg));
            }
        }
    }
    /* Invalid select still returns no-device data at all byte lanes. */
    host.config_reg = 0x80;
    for (unsigned lane = 0; lane < 8; ++lane) {
        reads = writes = 0;
        assert(unin_data_read(&host, lane, 1) == UINT32_MAX);
        unin_data_write(&host, lane, 0x12, 1);
        assert(reads == 0 && writes == 0);
    }
    /* Type 1 and the existing OpenBIOS bit-31 selector stay compatible. */
    host.config_reg = (4u << 16) | (PCI_DEVFN(7, 2) << 8) | 0x41;
    unin_data_read(&host, 5, 1);
    assert(last_addr == ((4u << 16) | (PCI_DEVFN(7, 2) << 8) | 0x45));
    host.config_reg = 0x80000000u | (PCI_DEVFN(31, 0) << 8) | 0x0c;
    unin_data_read(&host, 0, 4);
    assert(last_addr == host.config_reg);
    puts("1048576 IDSEL masks, 40960 function/lane combinations, CFA1 and OpenBIOS passed");
}
'''
with tempfile.TemporaryDirectory(prefix="uninorth-idsel-") as td:
    path = Path(td)
    (path / "fixture.c").write_text(fixture)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path / "fixture.c"), "-o", str(path / "fixture")],
                   check=True)
    subprocess.run([str(path / "fixture")], check=True)
