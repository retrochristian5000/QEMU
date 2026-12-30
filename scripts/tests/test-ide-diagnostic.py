#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check legacy ATA diagnostic dispatch and both devices' signatures."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
core = (root / "hw/ide/core.c").read_text()
task = (root / "hw/ide/taskfile.c").read_text()
stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define ATA_DEV_HS 0xf
#define ATA_DEV_ALWAYS_ON 0xa0
#define ATA_DEV_SELECT 0x10
#define IDE_CD 1
#define IDE_CTRL_HOB 0x80
#define IDE_CTRL_DISABLE_IRQ 2
#define READY_STAT 0x40
#define SEEK_STAT 0x10
#define BUSY_STAT 0x80
#define DRQ_STAT 8
#define WIN_DIAGNOSE 0x90
typedef struct IDEBus IDEBus;
typedef struct {
    IDEBus *bus;
    void *blk;
    unsigned drive_kind, select, status, error;
    unsigned nsector, sector, lcyl, hcyl, feature;
    unsigned hob_nsector, hob_sector, hob_lcyl, hob_hcyl, hob_feature;
} IDEState;
struct IDEBus {
    IDEState ifs[2];
    unsigned cmd, unit, irq, assertions;
    bool srst;
};
static IDEState *ide_bus_active_if(IDEBus *bus)
{ return &bus->ifs[bus->unit]; }
static bool ide_bus_srst_active(IDEBus *bus) { return bus->srst; }
static void ide_bus_clear_irq(IDEBus *bus) { bus->irq = 0; }
static void ide_bus_set_irq(IDEBus *bus)
{
    bus->assertions++;
    bus->irq = !(bus->cmd & IDE_CTRL_DISABLE_IRQ);
}
#define trace_ide_ioport_write(...) ((void)0)
"""
body = core[core.index("static void ide_set_signature("):
            core.index("static bool ide_sect_range_ok(")]
body += core[core.index("static void ide_set_diagnostic_status("):
             core.index("/*** CF-ATA commands ***/")]
body += r"""
static void ide_bus_exec_cmd(IDEBus *bus, uint32_t cmd)
{
    IDEState *s = ide_bus_active_if(bus);
    assert(cmd == WIN_DIAGNOSE);
    if ((s != bus->ifs && !s->blk) ||
        (s->status & (BUSY_STAT | DRQ_STAT))) {
        return;
    }
    cmd_exec_dev_diagnostic(s, cmd);
}
"""
body += task[task.index("static void ide_clear_hob("):
             task.index("/* IOport [R]ead")]
checks = r"""
int main(void)
{
    for (unsigned a = 0; a < 3; a++) {
        for (unsigned b = 0; b < 3; b++) {
            for (unsigned selected = 0; selected < 2; selected++) {
                for (unsigned mask = 0; mask < 2; mask++) {
                    for (unsigned busy = 0; busy < 16; busy++) {
                        IDEBus bus = {.cmd = mask ? 2 : 0, .unit = selected};
                        for (unsigned i = 0; i < 2; i++) {
                            unsigned kind = i ? b : a;
                            bus.ifs[i] = (IDEState){
                                .bus = &bus, .blk = kind ? &bus : 0,
                                .drive_kind = kind == 2 ? IDE_CD : 0,
                                .select = 0xef | (selected << 4),
                                .status = ((busy & (1 << (2 * i))) ? BUSY_STAT : 0) |
                                          ((busy & (2 << (2 * i))) ? DRQ_STAT : 0),
                                .error = 4, .nsector = 0x55, .sector = 0x66,
                                .lcyl = 0x77, .hcyl = 0x88,
                            };
                        }
                        ide_ioport_write(&bus, 7, WIN_DIAGNOSE);
                        bool accepted = (a || b) &&
                            !((a && (busy & 3)) || (b && (busy & 12)));
                        assert(bus.unit == (accepted ? 0 : selected));
                        assert(bus.assertions == (accepted && a ? 1 : 0));
                        assert(bus.irq == (accepted && a && !mask));
                        for (unsigned i = 0; i < 2; i++) {
                            unsigned kind = i ? b : a;
                            IDEState *s = &bus.ifs[i];
                            assert(s->nsector == (accepted ? 1 : 0x55));
                            assert(s->sector == (accepted ? 1 : 0x66));
                            assert(s->lcyl == (accepted ?
                                              (kind == 2 ? 0x14 : kind ? 0 : 0xff)
                                              : 0x77));
                            assert(s->hcyl == (accepted ?
                                              (kind == 2 ? 0xeb : kind ? 0 : 0xff)
                                              : 0x88));
                            assert(s->error == (accepted ? 1 : 4));
                            if (accepted) {
                                assert(s->select == ATA_DEV_ALWAYS_ON);
                                assert(s->status == (kind == 2 ? 0 : 0x50));
                            }
                        }
                    }
                }
            }
        }
    }
}
"""
with tempfile.TemporaryDirectory(prefix="ide-diagnostic-") as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(stub + body + checks)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", str(c), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
print("576 IDE diagnostic cable, selection, mask and busy-state cases passed")
