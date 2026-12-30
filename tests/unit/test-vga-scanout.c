/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone test: also runnable without a QEMU build or GLib. */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include "hw/display/vga-scanout.h"

int main(void)
{
    unsigned row, mode, max_scan;
    uint32_t addr = 0;

    /* CGA-compatible word addressing: 80 guest bytes per scanline.
     * The VGA plane layout maps each pair of guest bytes to four bytes.
     */
    for (row = 0; row < 200; row++) {
        uint32_t expected = (row / 2) * 160 + (row & 1) * 0x4000;

        assert(vga_scanline_address(addr, 2, row) == expected);
        if (vga_scanline_advance(2, row)) {
            addr += 160;
        }
    }
    /* Word and byte address modes select different internal address bits. */
    assert(vga_scanline_address(0x1234, 2, 1) == 0x5234);
    assert(vga_scanline_address(0x1234, 0x42, 1) == 0x9234);
    assert(vga_scanline_address(0xc123, 0, 0) == 0x0123);
    assert(vga_scanline_address(0x0123, 0, 3) == 0xc123);

    /* Native VGA never substitutes either row bit. */
    for (row = 0; row < 2048; row++) {
        assert(vga_scanline_address(0xc123, 3, row) == 0xc123);
        assert(vga_scanline_address(0xc123, 0x43, row) == 0xc123);
        assert(vga_scanline_advance(3, row));
    }
    for (mode = 0; mode < 256; mode++) {
        for (max_scan = 0; max_scan < 256; max_scan++) {
            unsigned expected = (mode & 1) ?
                ((max_scan & 31) + 1) * (1 + (max_scan >> 7)) - 1 :
                max_scan >> 7;

            assert(vga_scanline_repeat(mode, max_scan) == expected);
        }
    }
    /* Last byte on a new dirty page; the former end-start query
     * omitted this pixel. Also cover a one-byte span and VRAM wrap. */
    assert(vga_scanline_first_span(4095, 2, 8192) == 2);
    assert(vga_scanline_first_span(4096, 1, 8192) == 1);
    assert(vga_scanline_first_span(8191, 1, 8192) == 1);
    assert(vga_scanline_first_span(8191, 2, 8192) == 1);

    for (uint32_t size = 1; size <= 256; size *= 2) {
        for (uint32_t start = 0; start < size; start++) {
            for (uint32_t bytes = 1; bytes <= size; bytes++) {
                uint32_t first = vga_scanline_first_span(start, bytes, size);
                uint32_t second = bytes - first;

                assert(first > 0 && start + first <= size);
                assert(second <= start);
                assert(!second || start + first == size);
                for (uint32_t i = 0; i < bytes; i++) {
                    uint32_t covered = i < first ? start + i : i - first;

                    assert(covered == (start + i) % size);
                }
            }
        }
    }
    /* Four 256-color panning positions, including legacy VRAM wrap. */
    for (uint32_t base = 0; base < 256 * 1024; base++) {
        for (unsigned hpel = 0; hpel < 16; hpel++) {
            uint32_t expected = (base + (hpel % 8) / 2) %
                                (256 * 1024);

            assert(vga_256_panned_address(base, hpel, 256 * 1024) ==
                   expected);
        }
    }
    assert(vga_256_panned_address(0x3fffc, 6, 0x40000) == 0x3ffff);
    assert(vga_256_panned_address(0x3ffff, 2, 0x40000) == 0);
    assert(vga_256_panned_address(0x40000, 4, 0x40000) == 2);

    return 0;
}
