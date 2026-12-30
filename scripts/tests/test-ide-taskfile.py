#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise real ATA taskfile address validation and legacy CHS setup."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[2] / "hw/ide/core.c").read_text()
body = src[src.index("int64_t ide_get_sector("):
           src.index("static void ide_rw_error(")]
body += src[src.index("static void ide_cmd_lba48_transform("):
            src.index("static void ide_reset(")]
start = src.index("static bool cmd_specify(")
body += src[start:src.index("\n/*", start)]
stub = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#define ATA_DEV_LBA 0x40
#define ATA_DEV_LBA_MSB 0x0f
#define ATA_DEV_HS 0x0f
#define IDE_CD 1
typedef struct {
    uint8_t select, lba48, hcyl, lcyl, sector;
    uint8_t hob_hcyl, hob_lcyl, hob_sector, hob_nsector;
    uint32_t nsector;
    int heads, sectors, drive_kind;
    void *blk, *bus;
} IDEState;
static unsigned aborts, irqs;
static void ide_abort_command(IDEState *s) { (void)s; aborts++; }
static void ide_bus_set_irq(void *bus) { (void)bus; irqs++; }
"""
checks = r"""
static void chs(unsigned c, unsigned h, unsigned sec, int heads,
                int sectors, unsigned count, bool valid)
{
    IDEState s = {.hcyl = c >> 8, .lcyl = c, .sector = sec,
                  .select = h, .heads = heads, .sectors = sectors,
                  .nsector = count};
    assert(ide_taskfile_range_ok(&s) == valid);
    if (valid) {
        int64_t lba = ((int64_t)c * heads + h) * sectors + sec - 1;
        assert(ide_get_sector(&s) == lba);
        ide_set_sector(&s, lba);
        assert(ide_get_sector(&s) == lba);
    }
}
static void lba(uint64_t address, unsigned count, bool ext, bool valid)
{
    IDEState s = {.select = ATA_DEV_LBA, .lba48 = ext, .nsector = count};
    ide_set_sector(&s, address);
    assert((uint64_t)ide_get_sector(&s) == address);
    assert(ide_taskfile_range_ok(&s) == valid);
}
int main(void)
{
    chs(0, 0, 1, 16, 63, 1, true);
    chs(0, 0, 63, 16, 63, 2, true);
    chs(1, 0, 0, 16, 63, 1, false);
    chs(0, 0, 64, 16, 63, 1, false);
    chs(0, 8, 1, 8, 63, 1, false);
    chs(0, 0, 1, 0, 63, 1, false);
    chs(0, 0, 1, 16, 0, 1, false);
    chs(0, 0, 1, 17, 63, 1, false);
    chs(0, 0, 1, 16, 256, 1, false);
    chs(65535, 15, 63, 16, 63, 1, true);
    chs(65535, 15, 63, 16, 63, 2, false);
    chs(10, 7, 255, 8, 255, 1, true);
    lba(0, 1, false, true);
    lba((1ULL << 28) - 1, 1, false, true);
    lba((1ULL << 28) - 1, 2, false, false);
    lba(976562499ULL, 1, true, true);
    lba(0x100000000ULL, 1, true, true);
    lba((1ULL << 48) - 1, 1, true, true);
    lba((1ULL << 48) - 1, 2, true, false);
    IDEState s = {.heads = 16, .sectors = 63, .sector = 1};
    ide_cmd_lba48_transform(&s, 1);
    assert(s.nsector == 65536 && !ide_taskfile_range_ok(&s));
    s.select = ATA_DEV_LBA;
    assert(ide_taskfile_range_ok(&s));
    s.nsector = 0;
    ide_cmd_lba48_transform(&s, 0);
    assert(s.nsector == 256 && ide_taskfile_range_ok(&s));
    s.nsector = 0x34;
    s.hob_nsector = 0x12;
    ide_cmd_lba48_transform(&s, 1);
    assert(s.nsector == 0x1234);

    s = (IDEState){.blk = &s, .heads = 16, .sectors = 63,
                   .select = 7, .nsector = 0};
    assert(cmd_specify(&s, 0x91));
    assert(aborts == 1 && irqs == 0 && s.heads == 16 && s.sectors == 63);
    s.nsector = 256;
    assert(cmd_specify(&s, 0x91));
    assert(aborts == 2 && irqs == 0 && s.heads == 16 && s.sectors == 63);
    s.nsector = 32;
    assert(cmd_specify(&s, 0x91));
    assert(aborts == 2 && irqs == 1 && s.heads == 8 && s.sectors == 32);
    s.nsector = 255;
    assert(cmd_specify(&s, 0x91));
    assert(aborts == 2 && irqs == 2 && s.sectors == 255);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-ide-taskfile-") as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(stub + body + checks)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("ATA taskfile CHS/LBA validation and parameter initialization passed")
