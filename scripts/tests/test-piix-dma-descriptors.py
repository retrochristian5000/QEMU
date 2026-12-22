#!/usr/bin/env python3
"""Exercise the real PCI IDE descriptor walker without building QEMU."""

import argparse
from pathlib import Path
import subprocess
import tempfile


def function(source, name):
    start = source.index(name + "(")
    start = source.rfind("\n", 0, start) + 1
    end = source.index("\n}", start) + 2
    return source[start:end]


parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path,
                    default=Path(__file__).resolve().parents[2] / "hw/ide/pci.c")
source = parser.parse_args().source.read_text()

preamble = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define BMDMA_PAGE_SIZE 4096
#define PIIX4_PRDT_BOUNDARY 65536
#define BDRV_SECTOR_SIZE 512
#define BM_STATUS_ERROR 2
#define TYPE_PIIX3_IDE 3
#define TYPE_PIIX4_IDE 4
#define OBJECT(x) (x)
#define PCI_DEVICE(x) (x)
#define DO_UPCAST(type, member, ptr) ((type *)(ptr))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MEMTX_OK 0
#define le32_to_cpu(v) (v)

typedef struct { int type; } PCIDevice;
typedef struct { int dummy; } IDEDMA;
typedef struct {
    uint64_t size;
    unsigned count;
    uint32_t addr[8], len[8];
} SG;
typedef struct {
    SG sg;
    int nsector, io_buffer_size;
} IDEState;
typedef struct {
    uint8_t retry_unit;
    IDEState ifs[2];
} IDEBus;
typedef struct {
    IDEDMA dma;
    IDEBus *bus;
    PCIDevice *pci_dev;
    uint32_t addr, cur_addr, cur_prd_last, cur_prd_addr, cur_prd_len;
    uint8_t status;
} BMDMAState;

struct prd { uint32_t addr, size; };
static struct prd table[8];
static uint32_t table_base;
static unsigned reads, fault_at;

static void *object_dynamic_cast(PCIDevice *d, int type)
{
    return d->type == type ? d : NULL;
}
static void pci_dma_sglist_init(SG *sg, PCIDevice *dev, int count)
{
    (void)dev;
    (void)count;
    memset(sg, 0, sizeof(*sg));
}
static int pci_dma_read(PCIDevice *dev, uint32_t addr, void *buf, size_t size)
{
    unsigned index = (addr - table_base) / sizeof(struct prd);
    (void)dev;
    assert(size == sizeof(struct prd));
    assert(index == reads++);
    if (index == fault_at || index >= 8) {
        return 1;
    }
    memcpy(buf, &table[index], size);
    return MEMTX_OK;
}
static void qemu_sglist_add(SG *sg, uint32_t addr, uint64_t len)
{
    assert(sg->count < 8);
    sg->addr[sg->count] = addr;
    sg->len[sg->count++] = len;
    sg->size += len;
}
static IDEState *bmdma_active_if(BMDMAState *bm)
{
    return &bm->bus->ifs[bm->bus->retry_unit];
}
"""

tests = r"""
#define EOT 0x80000000U

static void check(int type, uint32_t offset, uint32_t first,
                  uint32_t second, unsigned fault, int expected,
                  int more, unsigned expected_reads)
{
    PCIDevice dev = { type };
    IDEBus bus = { .retry_unit = 1 };
    IDEState *s = &bus.ifs[1];
    BMDMAState bm = { .bus = &bus, .pci_dev = &dev, .addr = offset,
                      .cur_addr = offset };
    int ret;
    table_base = offset;
    reads = 0;
    fault_at = fault;
    table[0] = (struct prd){ 0x10000, first };
    table[1] = (struct prd){ 0x20000, second };
    s->nsector = 1;
    ret = bmdma_prepare_buf(&bm.dma, 512);
    if (ret != expected || reads != expected_reads) {
        fprintf(stderr, "type=%d first=%#x second=%#x fault=%u: "
                "ret=%d reads=%u, expected %d/%u\n", type, first, second,
                fault, ret, reads, expected, expected_reads);
        assert(0);
    }
    assert(!!(bm.status & BM_STATUS_ERROR) == (expected < 0));
    if (ret >= 0) {
        assert(s->sg.size == (uint64_t)ret);
        assert((s->io_buffer_size > 512) == more);
        if (ret) {
            assert(s->sg.addr[0] == 0x10000);
            assert(s->sg.len[0] == (uint32_t)(first == 256 ? 256 : ret));
        }
        if (first == 256 && ret == 512) {
            assert(s->sg.count == 2 && s->sg.addr[1] == 0x20000 &&
                   s->sg.len[1] == 256);
        }
    }
    assert(bus.ifs[0].sg.size == 0);
}

int main(void)
{
    for (int type = 3; type <= 4; type++) {
        /* Drive satisfied before the next descriptor is fetched. */
        check(type, 0, 512, 512 | EOT, 1, 512, 1, 1);
        check(type, 0, 1024, 512 | EOT, 1, 512, 1, 1);
        check(type, 0, 512, 512 | EOT, 8, 512, 1, 1);
        /* Exact EOT, oversized EOT, and zero-length encoding (64 KiB). */
        check(type, 0, 512 | EOT, 0, 1, 512, 0, 1);
        check(type, 0, 1024 | EOT, 0, 1, 512, 1, 1);
        check(type, 0, EOT, 0, 1, 512, 1, 1);
        /* Do not skip a needed descriptor, or suppress a real fetch fault. */
        check(type, 0, 256, 256 | EOT, 8, 512, 0, 2);
        check(type, 0, 256, 512 | EOT, 8, 512, 1, 2);
        check(type, 0, 256, 256 | EOT, 1, -1, 0, 2);
        check(type, 0, 512 | EOT, 0, 0, -1, 0, 1);
        check(type, 0, 256 | EOT, 0, 1, 256, 0, 1);
        /* A required descriptor must not straddle the table boundary. */
        check(type, type == 3 ? 0xff8 : 0xfff8, 256, 256 | EOT,
              8, 256, 0, 1);
    }
    /* Preserve the existing generic PCI IDE descriptor scan. */
    check(0, 0, 512, 512 | EOT, 8, 512, 1, 2);
    check(0, 0, 512, 512 | EOT, 1, -1, 0, 2);
    puts("26 PIIX and generic PCI IDE DMA descriptor cases passed");
}
"""

with tempfile.TemporaryDirectory() as work:
    c = Path(work) / "test.c"
    exe = Path(work) / "test"
    c.write_text(preamble + "\n" + function(source, "bmdma_prdt_limit")
                 + "\n" + function(source, "bmdma_prepare_buf") + "\n" + tests)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
