#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise QEMU's actual read-only MBR geometry inference."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / "hw/block/hd-geometry.c").read_text()
body = src[src.index("struct partition {"):
           src.index("static void guess_chs_for_size(")]
stub = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define BDRV_SECTOR_SIZE 512
#define QEMU_PACKED __attribute__((packed))
static uint32_t le32_to_cpu(uint32_t value)
{
    const uint8_t *p = (const uint8_t *)&value;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
typedef struct {
    uint8_t sector[512];
    uint64_t capacity;
    int read_error;
} BlockBackend;
static void blk_get_geometry(BlockBackend *blk, uint64_t *sectors)
{
    *sectors = blk->capacity;
}
static int blk_pread(BlockBackend *blk, int offset, int size, void *buf,
                     int flags)
{
    assert(offset == 0 && size == 512 && flags == 0);
    if (blk->read_error)
        return -1;
    memcpy(buf, blk->sector, size);
    return size;
}
#define trace_hd_geometry_lchs_guess(...) ((void)0)
"""
checks = r"""
static void entry(BlockBackend *blk, unsigned index, unsigned type,
                  unsigned cyl, unsigned head, unsigned sec,
                  uint32_t start, uint32_t count)
{
    uint8_t *p = blk->sector + 446 + index * 16;
    memset(p, 0, 16);
    p[4] = type;
    p[5] = head;
    p[6] = sec | ((cyl >> 2) & 0xc0);
    p[7] = cyl;
    for (unsigned i = 0; i < 4; i++) {
        p[8 + i] = start >> (i * 8);
        p[12 + i] = count >> (i * 8);
    }
}
static void check(BlockBackend *blk, int valid, int c, int h, int s)
{
    int cyl = -1, head = -1, sec = -1;
    uint8_t saved[512];
    memcpy(saved, blk->sector, sizeof(saved));
    assert(guess_disk_lchs(blk, &cyl, &head, &sec) == (valid ? 0 : -1));
    assert(cyl == c && head == h && sec == s);
    assert(memcmp(saved, blk->sector, sizeof(saved)) == 0);
}
int main(void)
{
    BlockBackend blk = {.capacity = 1024ULL * 16 * 63};
    blk.sector[510] = 0x55;
    blk.sector[511] = 0xaa;
    /* DOS partition ending on the actual cylinder boundary. */
    entry(&blk, 0, 0x06, 99, 15, 63, 63, 100 * 16 * 63 - 63);
    check(&blk, 1, 1024, 16, 63);
    /* Both high cylinder bits must participate in the check. */
    entry(&blk, 0, 0x06, 767, 15, 63, 63, 768 * 16 * 63 - 63);
    check(&blk, 1, 1024, 16, 63);
    /* One-sector disagreement and stale cylinder metadata. */
    entry(&blk, 0, 0x06, 99, 15, 63, 63, 100 * 16 * 63 - 64);
    check(&blk, 0, -1, -1, -1);
    entry(&blk, 0, 0x06, 98, 15, 63, 63, 100 * 16 * 63 - 63);
    check(&blk, 0, -1, -1, -1);
    /* A bad first entry must not mask a later usable one. */
    entry(&blk, 1, 0x06, 199, 15, 63, 100 * 16 * 63, 100 * 16 * 63);
    check(&blk, 1, 1024, 16, 63);
    memset(blk.sector + 462, 0, 16);
    entry(&blk, 0, 0xee, 99, 15, 63, 63, 100 * 16 * 63 - 63);
    check(&blk, 0, -1, -1, -1);
    entry(&blk, 0, 0x06, 99, 15, 0, 63, 100 * 16 * 63 - 63);
    check(&blk, 0, -1, -1, -1);
    entry(&blk, 0, 0x06, 1023, 15, 63, 63, 1024 * 16 * 63 - 62);
    check(&blk, 0, -1, -1, -1);
    /* Maximum encodable cylinder is valid if it really agrees. */
    blk.capacity = 1024ULL * 255 * 63;
    entry(&blk, 0, 0x0c, 1023, 254, 63, 63, blk.capacity - 63);
    check(&blk, 1, 1024, 255, 63);
    /* The same CHS bytes are placeholders on a 500 GB disk. */
    blk.capacity = 976562500ULL;
    entry(&blk, 0, 0x0c, 1023, 254, 63, 2048, blk.capacity - 2048);
    check(&blk, 0, -1, -1, -1);
    entry(&blk, 0, 0x0c, 1023, 255, 63, 2048, blk.capacity - 2048);
    check(&blk, 0, -1, -1, -1);
    /* End LBA exceeds 32 bits even though each field fits. */
    blk.capacity = 6000000000ULL;
    entry(&blk, 0, 0x0c, 1023, 254, 63, 0xffffffffU, 4096);
    check(&blk, 0, -1, -1, -1);
    blk.sector[511] = 0;
    check(&blk, 0, -1, -1, -1);
    blk.read_error = 1;
    check(&blk, 0, -1, -1, -1);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-mbr-geometry-") as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(stub + body + checks)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("MBR geometry inference: 14 cases passed")
