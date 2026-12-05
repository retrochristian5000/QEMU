#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Host-only checks of the Cirrus virtual-clock display start latch."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "hw/display/cirrus_vga_timing.c").read_text()
start = source.index("void cirrus_gd5446_sync_display_start(")
end = source.index("/* Derive both the status port", start)
stub = r"""
#include <assert.h>
#include <stdint.h>
#define NANOSECONDS_PER_SECOND 1000000000ULL
#define QEMU_CLOCK_VIRTUAL 0
typedef struct {
    uint32_t character_hz;
    unsigned htotal, vtotal, vsync_start;
} CirrusDisplayTiming;
typedef struct {
    CirrusDisplayTiming display_timing;
    uint32_t active_display_start, pending_display_start;
    int64_t display_start_deadline;
} CirrusVGAState;
static int64_t now;
static int64_t qemu_clock_get_ns(int clock) { (void)clock; return now; }
static uint64_t muldiv64(uint64_t a, uint32_t b, uint32_t c)
{ return a * b / c; }
"""
checks = r"""
int main(void)
{
    CirrusVGAState s = {.display_timing = {1000000, 100, 100, 90}};
    now = 1000000;
    cirrus_gd5446_queue_display_start(&s, 0x10000);
    assert(s.active_display_start == 0 && s.display_start_deadline == 9000000);
    now = 8999999;
    cirrus_gd5446_sync_display_start(&s);
    assert(!s.active_display_start);
    now++;
    cirrus_gd5446_sync_display_start(&s);
    assert(s.active_display_start == 0x10000 && !s.display_start_deadline);
    cirrus_gd5446_queue_display_start(&s, 0x80000);
    assert(s.display_start_deadline == 19000000);
    now = 19000000;
    cirrus_gd5446_sync_display_start(&s);
    assert(s.active_display_start == 0x80000);
    now = 19123456;
    cirrus_gd5446_queue_display_start(&s, 0x10);
    assert(s.display_start_deadline == 29000000);
    cirrus_gd5446_queue_display_start(&s, 0x80000);
    assert(!s.display_start_deadline);
    s.display_timing.character_hz = 0;
    cirrus_gd5446_queue_display_start(&s, 0x20);
    assert(s.active_display_start == 0x20 && !s.display_start_deadline);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)
    (path / "test.c").write_text(stub + source[start:end] + checks)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("Cirrus display start latch checks passed")
