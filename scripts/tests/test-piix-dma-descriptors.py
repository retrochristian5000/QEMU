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
#define PCI_DEVICE(x) (&(x)->dev)
#define DO_UPCAST(type, member, ptr) ((type *)(ptr))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
typedef unsigned MemTxResult;
#define MEMTX_OK 0
#define MEMTX_ERROR 1
#define MEMTX_DECODE_ERROR 2
#define PCI_COMMAND 4
#define PCI_STATUS 6
#define PCI_COMMAND_MASTER 4
#define PCI_STATUS_REC_MASTER_ABORT 0x2000
#define PCI_STATUS_REC_TARGET_ABORT 0x1000
#define le32_to_cpu(v) (v)

typedef struct { uint8_t config[256]; } PCIDevice;
typedef struct {
    PCIDevice dev;
    int type;
    bool piix3_strict_header;
} PCIIDEState;
typedef struct { int dummy; } IDEDMA;
typedef struct {
    uint64_t size;
    unsigned count;
    uint32_t addr[8], len[8];
} SG;
typedef struct {
    SG sg;
    int nsector, io_buffer_size, io_buffer_index;
    uint8_t io_buffer[512];
} IDEState;
typedef struct {
    uint8_t retry_unit;
    IDEState ifs[2];
} IDEBus;
typedef struct {
    IDEDMA dma;
    IDEBus *bus;
    PCIIDEState *pci_dev;
    uint32_t addr, cur_addr, cur_prd_last, cur_prd_addr, cur_prd_len;
    uint8_t status;
} BMDMAState;

struct prd { uint32_t addr, size; };
static struct prd table[8];
static uint32_t table_base;
static unsigned reads, fault_at, payload_reads, payload_writes;

static void *object_dynamic_cast(PCIIDEState *d, int type)
{
    return d->type == type ? d : NULL;
}
static void pci_dma_sglist_init(SG *sg, PCIDevice *dev, int count)
{
    (void)dev;
    (void)count;
    memset(sg, 0, sizeof(*sg));
}
static MemTxResult pci_dma_read(PCIDevice *dev, uint32_t addr,
                               void *buf, size_t size)
{
    unsigned index = (addr - table_base) / sizeof(struct prd);
    (void)dev;
    if (size != sizeof(struct prd)) {
        memset(buf, 0x5a, size);
        payload_reads++;
        return MEMTX_OK;
    }
    assert(index == reads++);
    if (index == fault_at || index >= 8) {
        return MEMTX_DECODE_ERROR;
    }
    memcpy(buf, &table[index], size);
    return MEMTX_OK;
}
static MemTxResult pci_dma_write(PCIDevice *dev, uint32_t addr,
                                void *buf, size_t size)
{
    (void)dev; (void)addr; (void)buf; (void)size;
    payload_writes++;
    return MEMTX_OK;
}
static void qemu_sglist_add(SG *sg, uint32_t addr, uint64_t len)
{
    assert(sg->count < 8);
    sg->addr[sg->count] = addr;
    sg->len[sg->count++] = len;
    sg->size += len;
}
static uint16_t pci_get_word(const uint8_t *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}
static void pci_word_test_and_set_mask(uint8_t *p, uint16_t mask)
{
    p[0] |= mask & 0xff;
    p[1] |= mask >> 8;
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
    PCIIDEState dev = { .type = type,
                        .piix3_strict_header = type == TYPE_PIIX3_IDE };
    dev.dev.config[PCI_COMMAND] = PCI_COMMAND_MASTER;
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
    assert(pci_get_word(dev.dev.config + PCI_STATUS) ==
           (type == TYPE_PIIX3_IDE && expected < 0
            ? PCI_STATUS_REC_MASTER_ABORT : 0));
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

static void check_abort_reporting(void)
{
    for (int strict = 0; strict <= 1; strict++) {
        for (int master = 0; master <= 1; master++) {
            for (unsigned result = MEMTX_ERROR;
                 result <= (MEMTX_ERROR | MEMTX_DECODE_ERROR); result++) {
                PCIIDEState dev = { .piix3_strict_header = strict };
                BMDMAState bm = { .pci_dev = &dev };
                uint16_t expected = 0x80; /* Preserve existing status. */
                dev.dev.config[PCI_COMMAND] = master ? PCI_COMMAND_MASTER : 0;
                dev.dev.config[PCI_STATUS] = expected;
                if (strict && master) {
                    expected |= (result & MEMTX_DECODE_ERROR)
                                ? PCI_STATUS_REC_MASTER_ABORT
                                : PCI_STATUS_REC_TARGET_ABORT;
                }
                bmdma_report_abort(&bm, result);
                assert(pci_get_word(dev.dev.config + PCI_STATUS) == expected);
            }
        }
    }
}

static void check_region_limits(void)
{
    const unsigned lengths[] = {2, 512, 2048, 65536};
    for (unsigned offset = 0; offset < 65536; offset++) {
        for (unsigned i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
            PCIIDEState dev = { .type = TYPE_PIIX3_IDE };
            BMDMAState bm = { .pci_dev = &dev };
            bool valid = offset % 2 == 0 && offset + lengths[i] <= 65536;
            /* Test both low and top-of-32-bit-address-space regions. */
            assert(bmdma_prd_region_valid(&bm, offset, lengths[i]) == valid);
            assert(bmdma_prd_region_valid(&bm, 0xffff0000u | offset,
                                         lengths[i]) == valid);
            dev.type = TYPE_PIIX4_IDE;
            assert(bmdma_prd_region_valid(&bm, offset, lengths[i]));
        }
    }
    /* Exercise the actual SG and ATAPI buffered paths, each with both
     * sides of the boundary and no PCI abort for an invalid descriptor. */
    const uint32_t addresses[] = {0x1fe00, 0x1ff00, 0x10001, 0x10000};
    const uint32_t counts[] = {512, 512, 512, 0};
    for (unsigned i = 0; i < 4; i++) {
        for (unsigned mode = 0; mode < 3; mode++) {
            PCIIDEState dev = { .type = TYPE_PIIX3_IDE,
                                .piix3_strict_header = true };
            IDEBus bus = { .retry_unit = 1 };
            IDEState *s = &bus.ifs[1];
            BMDMAState bm = { .bus = &bus, .pci_dev = &dev };
            bool valid = i == 0 || i == 3;
            table_base = 0;
            reads = payload_reads = payload_writes = 0;
            fault_at = 8;
            table[0] = (struct prd){addresses[i], counts[i] | EOT};
            s->nsector = 1;
            s->io_buffer_size = 512;
            int ret = mode == 0 ? bmdma_prepare_buf(&bm.dma, 512) :
                      bmdma_rw_buf(&bm.dma, mode == 1);
            assert(ret == (valid ? (mode ? 1 : 512) : -1));
            assert(reads == 1);
            assert(payload_reads == (valid && mode == 2));
            assert(payload_writes == (valid && mode == 1));
            assert(!!(bm.status & BM_STATUS_ERROR) == !valid);
            assert(pci_get_word(dev.dev.config + PCI_STATUS) == 0);
            if (!valid) {
                assert(s->sg.size == 0 && s->io_buffer_index == 0);
            }
        }
    }
}

int main(void)
{
    check_abort_reporting();
    check_region_limits();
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
    puts("26 descriptor, 12 PCI abort and 786444 region checks passed");
}
"""

with tempfile.TemporaryDirectory() as work:
    c = Path(work) / "test.c"
    exe = Path(work) / "test"
    c.write_text(preamble + "\n" + function(source, "bmdma_prdt_limit")
                 + "\n" + function(source, "bmdma_prd_region_valid")
                 + "\n" + function(source, "bmdma_report_abort")
                 + "\n" + function(source, "bmdma_prepare_buf")
                 + "\n" + function(source, "bmdma_rw_buf") + "\n" + tests)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
