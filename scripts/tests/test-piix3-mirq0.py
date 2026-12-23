#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check PIIX3 opt-in MIRQ0 routing and the secondary busmaster latch."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "hw/isa/piix-irq.c").read_text()
# Compile the actual route decoder, pin state, config update and BMDMA callback.
first = source.index("static int piix_decode_pirq")
init = source.index("void piix_mirq0_init(")
rest = source.index("static void piix_set_pci_irq_level_internal")
pci = (root / "hw/ide/pci.c").read_text()
bm = pci.index("static void bmdma_irq(")
program = r"""
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#define PIIX_NUM_PIRQS 4
#define ISA_NUM_IRQS 16
#define PIIX_PIRQCA 0x60
#define PIIX_MBIRQ0 0x70
#define PIIX_MBIRQ0_IRQ0_OUT 0x20
#define PIIX_MBIRQ0_SHARE 0x40
#define PIIX_MBIRQ0_DISABLE 0x80
typedef void PCIBus;
typedef struct PCIDevice { uint8_t config[256]; } PCIDevice;
typedef struct PIIXState {
    PCIDevice dev;
    uint64_t pic_levels;
    bool mirq0_secondary_ide, mirq0_level;
    uint16_t isa_pin_levels;
    int isa_irqs_in[16], mirq0_irq0_out;
} PIIXState;
typedef struct BMDMAState {
    uint8_t status;
    const uint8_t *mirq0_control;
    int irq;
} BMDMAState;
#define BM_STATUS_INT 4
#define trace_bmdma_irq_output(...) ((void)0)
typedef struct {int mode,irq;} PCIINTxRoute;
#define PCI_INTX_ENABLED 1
#define PCI_INTX_DISABLED 0
#define PIIX_PCI_DEVICE(p) ((PIIXState *)(p))
static unsigned outputs, changes;
static int pirq_level[4];
static void qemu_set_irq(int irq, int level)
{
    assert(irq >= 0 && irq <= 16);
    if (level) outputs |= 1u << irq;
    else outputs &= ~(1u << irq);
    changes++;
}
static void *pci_get_bus(PCIDevice *dev) {return dev;}
static int pci_bus_get_irq_level(void *bus, int n)
{ (void)bus; return pirq_level[n]; }
static int ranges_overlap(unsigned a, unsigned n, unsigned b, unsigned m)
{ return a < b + m && b < a + n; }
static void pci_default_write_config(PCIDevice *dev, unsigned addr,
                                     unsigned val, int len)
{ for (int i=0;i<len;i++) dev->config[addr+i]=val>>(8*i); }
static void pci_bus_fire_intx_routing_notifier(void *bus) { (void)bus; }
""" + source[first:init] + source[rest:] + "\n" + pci[bm:pci.index("\n}", bm)+2] + r"""
int main(void)
{
    PIIXState s = {.mirq0_secondary_ide = true, .mirq0_irq0_out = 16};
    for (int i=0;i<16;i++) s.isa_irqs_in[i]=i;
    memset(s.dev.config+0x60,0x80,4);
    s.dev.config[0x70]=0x80;
    /* All MBIRQ byte values, raw ISA state and MIRQ state. */
    unsigned checks=0;
    for (unsigned reg=0;reg<256;reg++) {
        for (unsigned mirq=0;mirq<2;mirq++) {
            for (unsigned isa=0;isa<2;isa++) {
                unsigned dest=reg&15;
                unsigned allowed=!(reg&0xa0) && ((0xdef8u>>dest)&1);
                piix_write_config(&s.dev,0x70,0x80,1);
                piix_isa_pin(&s,dest,isa);
                piix_mirq0_pin(&s,0,mirq);
                piix_write_config(&s.dev,0x70,reg,1);
                assert(!!(outputs&(1u<<dest)) ==
                    (allowed ? (mirq || (isa && (reg&0x40))) : isa));
                if (dest==0)
                    assert(!!(outputs&(1u<<16)) == (isa && (reg&0x20)));
                piix_write_config(&s.dev,0x70,0x80,1);
                piix_isa_pin(&s,dest,0);
                piix_mirq0_pin(&s,0,0);
                assert(outputs==0);
                checks++;
            }
        }
    }
    /* Re-route a held request without deasserting independent PCI source. */
    piix_write_config(&s.dev,0x70,15,1);
    piix_mirq0_pin(&s,0,1);
    assert(outputs==(1u<<15));
    pirq_level[0]=1;
    piix_write_config(&s.dev,0x60,15,1);
    assert(outputs==(1u<<15));
    piix_write_config(&s.dev,0x70,11,1);
    assert(outputs==((1u<<15)|(1u<<11)));
    piix_mirq0_pin(&s,0,0);
    assert(outputs==(1u<<15));
    pirq_level[0]=0;
    piix_set_pci_irq(&s,0,0);
    assert(outputs==0);
    /* PIRQ selection masks a running ISA pin regardless of PIRQ level. */
    piix_isa_pin(&s,15,1);
    assert(outputs==0);
    piix_write_config(&s.dev,0x60,0x80,1);
    assert(outputs==(1u<<15));
    piix_isa_pin(&s,15,0);
    assert(outputs==0);

    /* BMDMA observes MIRQ0 unless the pin has become an IRQ0 output.
       Route disable does not suppress the busmaster's pin-level latch. */
    BMDMAState bm={.mirq0_control=&s.dev.config[0x70],.irq=16};
    for(unsigned reg=0;reg<256;reg++) {
        s.dev.config[0x70]=reg;
        bm.status=0;
        bmdma_irq(&bm,0,1);
        assert(!!(bm.status&4)==!(reg&0x20));
        bmdma_irq(&bm,0,0);
        checks++;
    }
    assert(checks==1280);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="piix3-mirq0-") as tmp:
    p=Path(tmp)
    (p/"test.c").write_text(program)
    subprocess.run([os.environ.get("CC","cc"),"-std=c11","-Wall","-Wextra",
                    "-Wno-unused-parameter","-Werror",str(p/"test.c"),
                    "-o",str(p/"test")],check=True)
    subprocess.run([str(p/"test")],check=True)
print("1280 PIIX3 MIRQ0 register and pin-level cases passed; held IRQ steering passed")
