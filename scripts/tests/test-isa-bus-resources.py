#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Native regression for ISA route bounds and optional high DMA."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / "hw/isa/isa-bus.c").read_text()
header = (root / "include/hw/isa/isa.h").read_text()
defines = "\n".join(line for line in header.splitlines()
                    if line.startswith(("#define ISA_XT_NUM_IRQS ",
                                        "#define ISA_NUM_IRQS ")))
irq = src[src.index("void isa_bus_register_input_irqs_count("):
          src.index("/*\n * isa_get_irq()")]
dma = src[src.index("void isa_bus_dma("):
          src.index("static inline void isa_init_ioport")]
stub = r"""
#include <assert.h>
#include <limits.h>
#include <stddef.h>
typedef int *qemu_irq;
typedef int MemoryRegion;
typedef int IsaDma;
typedef struct {
    MemoryRegion *address_space_io;
    qemu_irq *irqs_in;
    unsigned int num_irqs;
    IsaDma *dma[2];
} ISABus;
static ISABus *isabus;
"""
checks = r"""
int main(void)
{
    int pins[16], io, other, low, high;
    qemu_irq xt[ISA_XT_NUM_IRQS], at[ISA_NUM_IRQS];
    ISABus bus = {.address_space_io = &io};
    isabus = &bus;
    for (unsigned i = 0; i < ISA_NUM_IRQS; i++) {
        at[i] = &pins[i];
        if (i < ISA_XT_NUM_IRQS) {
            xt[i] = &pins[i];
        }
    }
    xt[5] = NULL;
    at[5] = NULL;
    for (unsigned count = 0; count <= ISA_NUM_IRQS; count++) {
        qemu_irq *routes = count ? (count <= ISA_XT_NUM_IRQS ? xt : at)
                                 : NULL;
        isa_bus_register_input_irqs_count(&bus, routes, count);
        for (unsigned i = 0; i < 32; i++) {
            qemu_irq expected = i < count ? routes[i] : NULL;
            assert(isa_bus_get_irq(&bus, i) == expected);
            assert(isa_io_get_irq(&io, i) == expected);
            assert(!isa_io_get_irq(&other, i));
        }
        assert(!isa_bus_get_irq(&bus, UINT_MAX));
        assert(!isa_io_get_irq(&io, UINT_MAX));
    }
    isa_bus_register_input_irqs(&bus, at);
    assert(bus.num_irqs == ISA_NUM_IRQS);
    assert(isa_bus_get_irq(&bus, 15) == at[15]);
    isa_bus_register_input_irqs(&bus, NULL);
    assert(!bus.num_irqs && !isa_bus_get_irq(&bus, 0));
    assert(!isa_bus_get_irq(NULL, 0));
    isabus = NULL;
    assert(!isa_io_get_irq(&io, 0));

    for (int paired = 0; paired <= 1; paired++) {
        ISABus dma_bus = {0};
        isa_bus_dma(&dma_bus, &low, paired ? &high : NULL);
        for (int n = -2; n <= 9; n++) {
            IsaDma *expected = n >= 0 && n <= 3 ? &low :
                (paired && n >= 5 && n <= 7 ? &high : NULL);
            assert(isa_bus_get_dma(&dma_bus, n) == expected);
        }
        assert(!isa_bus_get_dma(&dma_bus, INT_MIN));
        assert(!isa_bus_get_dma(&dma_bus, INT_MAX));
    }
    return 0;
}
"""
cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
if not cc:
    raise SystemExit("native C compiler required")
with tempfile.TemporaryDirectory(prefix="isa-bus-resources-") as tmp:
    source = Path(tmp) / "test.c"
    binary = Path(tmp) / "test"
    source.write_text(defines + "\n" + stub + irq + dma + checks)
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("ISA resource routes: 17 IRQ counts and two DMA topologies passed")
