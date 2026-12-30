#!/usr/bin/env python3
"""Check the real GD5446 revision-specific aperture mapping and byte lanes."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "hw/display/cirrus_vga.c").read_text()
start = source.index("    high_aperture = device_id")
end = source.index("    /* setup memory space */", start)
swap_start = source.index("static unsigned cirrus_swapped_lane")
swap_end = source.index("static const MemoryRegionOps cirrus_swapped_fb_ops",
                        swap_start)
init_start = source.index("    memory_region_init_io(&s->cirrus_linear_io")
init_end = source.index("    memory_region_set_flush_coalesced(&s->cirrus_linear_io)",
                        init_start)
fixture = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define MiB (1024u * 1024u)
#define CIRRUS_ID_CLGD5446 0xb8
#define CIRRUS_ID_CLGD5434 0xa8
#define CIRRUS_BUSTYPE_VLBFAST 5
#define CIRRUS_BUSTYPE_VLBSLOW 6
enum { CIRRUS_GD5446_REV_GENERIC, CIRRUS_GD5446_REV_A, CIRRUS_GD5446_REV_B };
typedef uint64_t hwaddr;
typedef struct MemoryRegion MemoryRegion;
struct MemoryRegion {
    hwaddr size;
    struct { hwaddr start; MemoryRegion *region; } child[8];
    unsigned count;
};
typedef struct {
    int gd5446_revision, device_id;
    struct { uint8_t sr[256]; unsigned vram_size_mb; MemoryRegion vram; } vga;
    MemoryRegion pci_bar, cirrus_linear_io, linear_vram_alias, cirrus_linear_bitblt_io;
    unsigned real_vram_size;
    uint8_t *cirrus_srcptr, *cirrus_srcptr_end;
    bool alternate, paused;
} CirrusVGAState;
typedef struct { MemoryRegion swapped_fb, swapped_blt; } PCICirrusVGAState;
#define OBJECT(x) (x)
static const int cirrus_swapped_fb_ops, cirrus_swapped_blt_ops;
static const int cirrus_gd5446_linear_ops, cirrus_linear_io_ops;
static uint8_t vram[4 * MiB];
static uint8_t fifo[16];
static unsigned fifo_count;
static uint64_t cirrus_linear_read(void *opaque, hwaddr addr, unsigned size)
{
    (void)opaque; (void)size;
    assert(addr < sizeof(vram));
    return vram[addr];
}
static void cirrus_linear_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    (void)opaque; (void)size;
    assert(addr < sizeof(vram));
    vram[addr] = val;
}
static bool cirrus_blt_host_paused(CirrusVGAState *s) { return s->paused; }
static bool cirrus_blt_alternate_source(CirrusVGAState *s) { return s->alternate; }
static void cirrus_blt_source_write(CirrusVGAState *s, uint64_t value,
                                    unsigned size, unsigned lane)
{
    (void)s;
    for (unsigned i = 0; i < size; ++i) {
        fifo[fifo_count++] = value >> (8 * (i ^ lane));
    }
}
static void memory_region_init(MemoryRegion *m, void *owner, const char *name,
                               hwaddr size)
{
    (void)owner; (void)name;
    m->size = size;
    m->count = 0;
}
static void memory_region_init_io(MemoryRegion *m, void *owner, const int *ops,
                                  void *opaque, const char *name, hwaddr size)
{
    (void)ops; (void)opaque;
    memory_region_init(m, owner, name, size);
}
static void memory_region_init_alias(MemoryRegion *m, void *owner,
                                     const char *name, MemoryRegion *alias,
                                     hwaddr offset, hwaddr size)
{
    (void)alias; (void)offset;
    memory_region_init(m, owner, name, size);
}
static void memory_region_add_subregion(MemoryRegion *m, hwaddr at,
                                        MemoryRegion *child)
{
    assert(at + child->size <= m->size);
    for (unsigned i = 0; i < m->count; ++i) {
        hwaddr p = m->child[i].start;
        assert(at + child->size <= p || p + m->child[i].region->size <= at);
    }
    m->child[m->count].start = at;
    m->child[m->count++].region = child;
}
static void memory_region_set_flush_coalesced(MemoryRegion *m) { (void)m; }
''' + source[swap_start:swap_end] + r'''
static void map_apertures(CirrusVGAState *s, PCICirrusVGAState *d)
{
    int bustype = 4;
    int device_id = s->device_id;
    bool high_aperture;
    void *owner = s, *dev = d;
    (void)owner;
    s->real_vram_size = 4 * MiB;
    s->cirrus_linear_bitblt_io.size = 4 * MiB;
''' + source[init_start:init_end] + source[start:end] + r'''
}
int main(void)
{
    for (unsigned mb = 4; mb <= 16; mb *= 2) {
        for (unsigned rev = CIRRUS_GD5446_REV_A;
             rev <= CIRRUS_GD5446_REV_B; ++rev) {
            CirrusVGAState s = {0};
            PCICirrusVGAState d = {0};
            s.device_id = CIRRUS_ID_CLGD5446;
            s.gd5446_revision = rev;
            s.vga.vram_size_mb = mb;
            map_apertures(&s, &d);
            bool b = rev == CIRRUS_GD5446_REV_B;
            assert(s.pci_bar.size == (b ? 32 : 16) * MiB);
            assert(s.cirrus_linear_io.size == 4 * MiB);
            assert(s.pci_bar.count == (b ? 4 : 2));
            assert(s.pci_bar.child[1].start == 4 * MiB);
            assert(s.pci_bar.child[1].region == &d.swapped_fb);
            assert(d.swapped_fb.size == 8 * MiB);
            assert(d.swapped_blt.size == (b ? 8 * MiB : 0));
        }
    }
    /* Every ordinary access at both word and dword views is byte-swapped. */
    CirrusVGAState s = {0};
    unsigned tested = 0;
    for (unsigned view = 0; view < 2; ++view) {
        unsigned mask = view ? 3 : 1;
        for (unsigned width = 1; width <= 4; width *= 2) {
            for (unsigned lane = 0; lane < 4; lane += width) {
                for (unsigned value = 0; value < 256; ++value) {
                    uint64_t pattern = 0x03020100u + value * 0x01010101u;
                    unsigned pos = sizeof(vram) - 4;
                    hwaddr addr = view * 4 * MiB + pos + lane;
                    cirrus_swapped_fb_write(&s, addr, pattern, width);
                    for (unsigned i = 0; i < width; ++i) {
                        assert(vram[(pos + lane + i) ^ mask] ==
                               (uint8_t)(pattern >> (8 * i)));
                    }
                    assert(cirrus_swapped_fb_read(&s, addr, width) ==
                           (pattern & (UINT64_MAX >> (64 - 8 * width))));
                    ++tested;
                }
            }
        }
    }
    s.cirrus_srcptr = fifo;
    s.cirrus_srcptr_end = fifo + sizeof(fifo);
    cirrus_swapped_fb_write(&s, 0, 0x44332211, 4);
    cirrus_swapped_fb_write(&s, 4 * MiB, 0x44332211, 4);
    assert(fifo_count == 8 && fifo[0] == 0x22 && fifo[1] == 0x11);
    assert(fifo[4] == 0x44 && fifo[7] == 0x11);
    s.alternate = true;
    cirrus_swapped_blt_write(&s, 0, 0x44332211, 4);
    assert(fifo_count == 12 && cirrus_swapped_blt_read(&s, 0, 4) == UINT64_MAX);
    printf("6 revision/VRAM mappings, %u swapped lane cases and host source passed\n", tested);
}
'''
with tempfile.TemporaryDirectory(prefix="cirrus-ppc-") as td:
    p = Path(td)
    (p / "fixture.c").write_text(fixture)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", str(p / "fixture.c"),
                    "-o", str(p / "fixture")], check=True)
    subprocess.run([str(p / "fixture")], check=True)
