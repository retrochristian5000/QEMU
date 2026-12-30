#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test actual ATA IDENTIFY capacity encoding and resize notification."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[2] / "hw/ide/ata.c").read_text()
body = src[src.index("static uint16_t ide_identify_sector_word("):
           src.index("/*\n * Seagate Medalist manual")]
body += src[src.index("static void ide_cfata_identify_size("):
            src.index("void ide_cfata_identify(")]
body += src[src.index("static void ide_resize_cb("):
            src.index("const BlockDevOps ide_hd_block_ops")]
stub = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define IDE_ATA_GENERIC 0
#define IDE_ATA_2 1
#define IDE_ATA_4 2
#define IDE_CFATA 1
#define IDE_CD 2
typedef struct {
    int64_t nb_sectors;
    uint16_t identify_data[256];
    int identify_set, ata_revision, drive_kind;
    void *blk;
} IDEState;
static uint64_t backend_sectors;
static void blk_get_geometry(void *blk, uint64_t *out)
{
    assert(blk);
    *out = backend_sectors;
}
static void ide_put_le16(uint16_t *p, uint16_t value)
{
    uint8_t *bytes = (uint8_t *)p;
    bytes[0] = value;
    bytes[1] = value >> 8;
}
static uint16_t word(IDEState *s, unsigned n)
{
    const uint8_t *p = (const uint8_t *)&s->identify_data[n];
    return p[0] | ((uint16_t)p[1] << 8);
}
static uint64_t lba48(IDEState *s)
{
    return (uint64_t)word(s, 100) | ((uint64_t)word(s, 101) << 16)
        | ((uint64_t)word(s, 102) << 32) | ((uint64_t)word(s, 103) << 48);
}
static uint32_t lba28(IDEState *s)
{
    return (uint32_t)word(s, 60) | ((uint32_t)word(s, 61) << 16);
}
"""
checks = r"""
int main(void)
{
    assert(ide_identify_sector_word(0) == 0x4000);
    assert(ide_identify_sector_word(1) == 0x6001);
    assert(ide_identify_sector_word(2) == 0x6002);
    assert(ide_identify_sector_word(3) == 0x6003);
    const uint64_t caps[] = {0, 1, 131072, (1ULL << 28) - 1,
        1ULL << 28, 976562500ULL, 1953125000ULL, 5859375000ULL};
    for (unsigned i = 0; i < sizeof(caps)/sizeof(*caps); i++) {
        IDEState s = {.nb_sectors = 1, .blk = &s};
        backend_sectors = caps[i];
        /* No IDENTIFY issued yet: state updates, buffer stays uninitialized. */
        memset(s.identify_data, 0xa5, sizeof(s.identify_data));
        ide_resize_cb(&s);
        assert((uint64_t)s.nb_sectors == caps[i]);
        assert(word(&s, 60) == 0xa5a5 && word(&s, 100) == 0xa5a5);
        ide_identify_size(&s);
        assert(lba48(&s) == caps[i]);
        assert(lba28(&s) == MIN(caps[i], (1ULL << 28) - 1));
        s.identify_set = 1;
        backend_sectors = caps[i] / 2;
        ide_resize_cb(&s);
        assert(lba48(&s) == backend_sectors);
        assert(lba28(&s) == MIN(backend_sectors, (1ULL << 28) - 1));
    }
    for (int profile = IDE_ATA_2; profile <= IDE_ATA_4; profile++) {
        IDEState s = {.blk = &s, .ata_revision = profile};
        backend_sectors = 976562500ULL;
        ide_resize_cb(&s);
        assert(s.nb_sectors == (1ULL << 28) - 1);
    }
    IDEState cf = {.blk = &cf, .identify_set = 1, .drive_kind = IDE_CFATA};
    backend_sectors = 0x12345678;
    ide_resize_cb(&cf);
    assert(word(&cf, 7) == 0x1234 && word(&cf, 8) == 0x5678);
    assert(lba28(&cf) == backend_sectors && lba48(&cf) == 0);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-ide-identify-") as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(stub + body + checks)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("ATA IDENTIFY sector flags, capacity and resize checks passed")

# Exercise the exact strict ATAPI feature policy independently of the backend.
core = (Path(__file__).resolve().parents[2] / "hw/ide/core.c").read_text()
begin = core.index("static bool ide_atapi_strict_features(")
feature_body = core[begin:core.index("\n}", begin) + 2]
feature_stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef struct {
    uint8_t feature, nsector;
    bool reset_reverts;
} IDEState;
"""
feature_checks = r"""
int main(void)
{
    unsigned checks = 0;
    for (unsigned f = 0; f < 256; f++)
    for (unsigned n = 0; n < 256; n++)
    for (unsigned initial = 0; initial < 2; initial++) {
        IDEState s = {f, n, initial};
        bool accept = f == 0x66 || f == 0xcc ||
                      (f == 3 && (n <= 1 || (n >= 8 && n <= 12)));
        assert(ide_atapi_strict_features(&s) == accept);
        assert(s.reset_reverts == (f == 0x66 ? false :
                                   f == 0xcc ? true : !!initial));
        assert(s.feature == f && s.nsector == n);
        checks++;
    }
    printf("%u strict ATAPI feature/mode cases passed\n", checks);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-atapi-features-") as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(feature_stub + feature_body + feature_checks)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
