#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise actual DEVICE RESET and channel SRST completion register logic."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
atapi = (root / "hw/ide/atapi.c").read_text()
core = (root / "hw/ide/core.c").read_text()
body = atapi[atapi.index("bool ide_atapi_cmd_device_reset("):
             atapi.index("/* Packet-device identification")]
body += core[core.index("static void ide_bus_perform_srst("):
             core.index("void ide_ctrl_write(")]
stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define ATA_DEV_SELECT 0x10
#define ATA_DEV_ALWAYS_ON 0xa0
typedef struct {
    uint8_t select, status, error, nsector, sector, lcyl, hcyl;
    unsigned transfers;
} IDEState;
typedef struct DMA DMA;
struct DMA {
    const struct { void (*reset_request)(DMA *); } *ops;
};
typedef struct {
    IDEState ifs[2];
    unsigned unit, error_status, irq, reset_calls;
    bool srst_pending;
    DMA *dma;
} IDEBus;
static void ide_reset_transfers(IDEState *s)
{
    s->transfers++;
    s->select = ATA_DEV_ALWAYS_ON;
    s->status = 0x50;
    s->error = 0;
    s->nsector = s->sector = 1;
    s->lcyl = 0x14;
    s->hcyl = 0xeb;
}
static void ide_perform_srst(IDEState *s)
{
    ide_reset_transfers(s);
    s->status = 0;
    s->error = 1;
}
static void ide_clear_retry(IDEState *s) { (void)s; }
static void ide_bus_clear_irq(IDEBus *bus) { bus->irq = 0; }
"""
checks = r"""
int main(void)
{
    for (unsigned select = 0; select < 256; select++) {
        for (unsigned busy = 0; busy < 4; busy++) {
            IDEState s = { .select=select, .status=(busy & 1 ? 8 : 0) | (busy & 2 ? 0x80 : 0), .error=0xff };
            assert(!ide_atapi_cmd_device_reset(&s, 8));
            assert(s.select == (ATA_DEV_ALWAYS_ON | (select & ATA_DEV_SELECT)));
            assert(s.status == 0 && s.error == 1 && s.transfers == 1);
            assert(s.nsector == 1 && s.sector == 1);
            assert(s.lcyl == 0x14 && s.hcyl == 0xeb);
        }
    }
    for (unsigned unit = 0; unit < 2; unit++) {
        for (unsigned pending = 0; pending < 2; pending++) {
            DMA dma = { .ops = &(typeof(*dma.ops)){0} };
            IDEBus bus = { .unit=unit, .srst_pending=pending, .dma=&dma,
                           .irq=1 };
            ide_bus_perform_srst(&bus);
            assert(bus.unit == (pending ? 0 : unit));
            assert(bus.ifs[0].transfers == pending);
            assert(bus.ifs[1].transfers == pending);
            assert(bus.irq == !pending && !bus.srst_pending);
        }
    }
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-atapi-reset-") as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(stub + body + checks)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", str(c), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
print("ATAPI reset signature: 1024 DEVICE RESET and 4 SRST cases passed")
