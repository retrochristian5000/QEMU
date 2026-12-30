#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise actual PortioList dispatch with independent byte handlers."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "system/ioport.c").read_text()
body = source[source.index("static const MemoryRegionPortio *find_portio"):
              source.index("static const MemoryRegionOps portio_ops")]
stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef uint64_t hwaddr;
typedef struct {
    uint32_t offset, len;
    unsigned size;
    uint32_t (*read)(void *, uint32_t);
    void (*write)(void *, uint32_t, uint32_t);
} MemoryRegionPortio;
typedef struct {
    struct { uint32_t addr; } mr;
    void *portio_opaque;
    MemoryRegionPortio *ports;
} MemoryRegionPortioList;
static unsigned count, seen[2], values[2];
static uint32_t read_low(void *opaque, uint32_t addr)
{
    assert(opaque && count < 2 && addr == 0x300);
    seen[count++] = 0;
    return 0xabcd0034;
}
static uint32_t read_high(void *opaque, uint32_t addr)
{
    assert(opaque && count < 2 && addr == 0x301);
    seen[count++] = 1;
    return 0x12345678;
}
static uint32_t read_word(void *opaque, uint32_t addr)
{
    assert(opaque && !count && addr == 0x300);
    seen[count++] = 2;
    return 0x1234;
}
static void write_low(void *opaque, uint32_t addr, uint32_t value)
{
    assert(opaque && count < 2 && addr == 0x300);
    values[count] = value;
    seen[count++] = 0;
}
static void write_high(void *opaque, uint32_t addr, uint32_t value)
{
    assert(opaque && count < 2 && addr == 0x301);
    values[count] = value;
    seen[count++] = 1;
}
static void write_word(void *opaque, uint32_t addr, uint32_t value)
{
    assert(opaque && !count && addr == 0x300);
    values[count] = value;
    seen[count++] = 2;
}
"""
checks = r"""
int main(void)
{
    for (unsigned read_mask = 0; read_mask < 8; read_mask++) {
        for (unsigned write_mask = 0; write_mask < 8; write_mask++) {
            MemoryRegionPortio ports[] = {
                {0, 1, 1, read_mask & 1 ? read_low : NULL,
                           write_mask & 1 ? write_low : NULL},
                {0, 1, 2, read_mask & 4 ? read_word : NULL,
                           write_mask & 4 ? write_word : NULL},
                {1, 1, 1, read_mask & 2 ? read_high : NULL,
                           write_mask & 2 ? write_high : NULL},
                {0}
            };
            MemoryRegionPortioList list = {
                .mr.addr = 0x300, .portio_opaque = ports, .ports = ports
            };
            count = 0;
            uint64_t expected = read_mask & 4 ? 0x1234 :
                ((read_mask & 2 ? 0x78 : 0xff) << 8) |
                 (read_mask & 1 ? 0x34 : 0xff);
            assert(portio_read(&list, 0, 2) == expected);
            unsigned n = 0;
            if (read_mask & 4) {
                assert(seen[n++] == 2);
            } else {
                if (read_mask & 1) {
                    assert(seen[n++] == 0);
                }
                if (read_mask & 2) {
                    assert(seen[n++] == 1);
                }
            }
            assert(count == n);
            count = n = 0;
            portio_write(&list, 0, 0x5678, 2);
            if (write_mask & 4) {
                assert(seen[n] == 2 && values[n] == 0x5678);
                n++;
            } else {
                if (write_mask & 1) {
                    assert(seen[n] == 0 && values[n] == 0x78);
                    n++;
                }
                if (write_mask & 2) {
                    assert(seen[n] == 1 && values[n] == 0x56);
                    n++;
                }
            }
            assert(count == n);
        }
    }
    return 0;
}
"""
cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
if not cc:
    raise SystemExit("native C compiler required")
with tempfile.TemporaryDirectory(prefix="portio-split-") as temp:
    path = Path(temp) / "test.c"
    binary = Path(temp) / "test"
    path.write_text(stub + body + checks)
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("Portio split: 64 read/write handler combinations passed")
