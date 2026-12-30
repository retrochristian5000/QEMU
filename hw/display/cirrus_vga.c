/*
 * QEMU Cirrus CLGD 54xx VGA Emulator.
 *
 * Copyright (c) 2004 Fabrice Bellard
 * Copyright (c) 2004 Makoto Suzuki (suzu)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
/*
 * Reference: Finn Thogersons' VGADOC4b:
 *
 *  http://web.archive.org/web/20021019054927/http://home.worldonline.dk/finth/
 *
 * VGADOC4b.ZIP content available at:
 *
 *  https://pdos.csail.mit.edu/6.828/2005/readings/hardware/vgadoc
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "system/reset.h"
#include "qapi/error.h"
#include "trace.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "hw/display/i2c-ddc.h"
#include "migration/vmstate.h"
#include "ui/pixel_ops.h"
#include "vga_regs.h"
#include "cirrus_vga_internal.h"
#include "cirrus_vga_copy.h"
#include "cirrus_vga_overlay.h"
#include "cirrus_vga_vport.h"
#include "qom/object.h"
#include "ui/console.h"

/*
 * TODO:
 *    - destination write mask support not complete (bits 5..7)
 *    - optimize linear mappings
 *    - optimize bitblt functions
 */

//#define DEBUG_CIRRUS

/***************************************
 *
 *  definitions
 *
 ***************************************/

// sequencer 0x07
#define CIRRUS_SR7_BPP_VGA            0x00
#define CIRRUS_SR7_BPP_SVGA           0x01
#define CIRRUS_SR7_BPP_MASK           0x0e
#define CIRRUS_SR7_BPP_8              0x00
#define CIRRUS_SR7_BPP_16_DOUBLEVCLK  0x02
#define CIRRUS_SR7_BPP_24             0x04
#define CIRRUS_SR7_BPP_16             0x06
#define CIRRUS_SR7_BPP_32             0x08
#define CIRRUS_SR7_ISAADDR_MASK       0xe0

// sequencer 0x0f
#define CIRRUS_MEMSIZE_512k        0x08
#define CIRRUS_MEMSIZE_1M          0x10
#define CIRRUS_MEMSIZE_2M          0x18
#define CIRRUS_MEMFLAGS_BANKSWITCH 0x80 // bank switching is enabled.

// sequencer 0x12
#define CIRRUS_CURSOR_SHOW         0x01
#define CIRRUS_CURSOR_HIDDENPEL    0x02
#define CIRRUS_CURSOR_LARGE        0x04 // 64x64 if set, 32x32 if clear

// sequencer 0x17
#define CIRRUS_MMIO_ENABLE       0x04
#define CIRRUS_MMIO_USE_PCIADDR  0x40   // 0xb8000 if cleared.
#define CIRRUS_MEMSIZEEXT_DOUBLE 0x80

// control 0x0b
#define CIRRUS_BANKING_DUAL             0x01
#define CIRRUS_BANKING_GRANULARITY_16K  0x20    // set:16k, clear:4k

// control 0x30
#define CIRRUS_BLTMODE_BACKWARDS        0x01
#define CIRRUS_BLTMODE_MEMSYSDEST       0x02
#define CIRRUS_BLTMODE_MEMSYSSRC        0x04
#define CIRRUS_BLTMODE_TRANSPARENTCOMP  0x08
#define CIRRUS_BLTMODE_PATTERNCOPY      0x40
#define CIRRUS_BLTMODE_COLOREXPAND      0x80
#define CIRRUS_BLTMODE_PIXELWIDTHMASK   0x30
#define CIRRUS_BLTMODE_PIXELWIDTH8      0x00
#define CIRRUS_BLTMODE_PIXELWIDTH16     0x10
#define CIRRUS_BLTMODE_PIXELWIDTH24     0x20
#define CIRRUS_BLTMODE_PIXELWIDTH32     0x30

// control 0x31
#define CIRRUS_BLT_BUSY                 0x01
#define CIRRUS_BLT_START                0x02
#define CIRRUS_BLT_RESET                0x04
#define CIRRUS_BLT_FIFOUSED             0x10
#define CIRRUS_BLT_PAUSE                0x20
#define CIRRUS_BLT_SYSTEM_SOURCE        0x40
#define CIRRUS_BLT_AUTOSTART            0x80

// control 0x32
#define CIRRUS_ROP_0                    0x00
#define CIRRUS_ROP_SRC_AND_DST          0x05
#define CIRRUS_ROP_NOP                  0x06
#define CIRRUS_ROP_SRC_AND_NOTDST       0x09
#define CIRRUS_ROP_NOTDST               0x0b
#define CIRRUS_ROP_SRC                  0x0d
#define CIRRUS_ROP_1                    0x0e
#define CIRRUS_ROP_NOTSRC_AND_DST       0x50
#define CIRRUS_ROP_SRC_XOR_DST          0x59
#define CIRRUS_ROP_SRC_OR_DST           0x6d
#define CIRRUS_ROP_NOTSRC_OR_NOTDST     0x90
#define CIRRUS_ROP_SRC_NOTXOR_DST       0x95
#define CIRRUS_ROP_SRC_OR_NOTDST        0xad
#define CIRRUS_ROP_NOTSRC               0xd0
#define CIRRUS_ROP_NOTSRC_OR_DST        0xd6
#define CIRRUS_ROP_NOTSRC_AND_NOTDST    0xda

#define CIRRUS_ROP_NOP_INDEX 2
#define CIRRUS_ROP_SRC_INDEX 5

// control 0x33
#define CIRRUS_BLTMODEEXT_BGCLIP           0x08
#define CIRRUS_BLTMODEEXT_SOLIDFILL        0x04
#define CIRRUS_BLTMODEEXT_COLOREXPINV      0x02
#define CIRRUS_BLTMODEEXT_DWORDGRANULARITY 0x01

// memory-mapped IO
#define CIRRUS_MMIO_BLTBGCOLOR        0x00      // dword
#define CIRRUS_MMIO_BLTFGCOLOR        0x04      // dword
#define CIRRUS_MMIO_BLTWIDTH          0x08      // word
#define CIRRUS_MMIO_BLTHEIGHT         0x0a      // word
#define CIRRUS_MMIO_BLTDESTPITCH      0x0c      // word
#define CIRRUS_MMIO_BLTSRCPITCH       0x0e      // word
#define CIRRUS_MMIO_BLTDESTADDR       0x10      // dword
#define CIRRUS_MMIO_BLTSRCADDR        0x14      // dword
#define CIRRUS_MMIO_BLTWRITEMASK      0x17      // byte
#define CIRRUS_MMIO_BLTMODE           0x18      // byte
#define CIRRUS_MMIO_BLTROP            0x1a      // byte
#define CIRRUS_MMIO_BLTMODEEXT        0x1b      // byte
#define CIRRUS_MMIO_BLTTRANSPARENTCOLOR 0x1c    // word?
#define CIRRUS_MMIO_BLTTRANSPARENTCOLORMASK 0x20        // word?
#define CIRRUS_MMIO_LINEARDRAW_START_X 0x24     // word
#define CIRRUS_MMIO_LINEARDRAW_START_Y 0x26     // word
#define CIRRUS_MMIO_LINEARDRAW_END_X  0x28      // word
#define CIRRUS_MMIO_LINEARDRAW_END_Y  0x2a      // word
#define CIRRUS_MMIO_LINEARDRAW_LINESTYLE_INC 0x2c       // byte
#define CIRRUS_MMIO_LINEARDRAW_LINESTYLE_ROLLOVER 0x2d  // byte
#define CIRRUS_MMIO_LINEARDRAW_LINESTYLE_MASK 0x2e      // byte
#define CIRRUS_MMIO_LINEARDRAW_LINESTYLE_ACCUM 0x2f     // byte
#define CIRRUS_MMIO_BRESENHAM_K1      0x30      // word
#define CIRRUS_MMIO_BRESENHAM_K3      0x32      // word
#define CIRRUS_MMIO_BRESENHAM_ERROR   0x34      // word
#define CIRRUS_MMIO_BRESENHAM_DELTA_MAJOR 0x36  // word
#define CIRRUS_MMIO_BRESENHAM_DIRECTION 0x38    // byte
#define CIRRUS_MMIO_LINEDRAW_MODE     0x39      // byte
#define CIRRUS_MMIO_BLTSTATUS         0x40      // byte

#define CIRRUS_PNPMMIO_SIZE         0x1000

typedef void (*cirrus_fill_t)(struct CirrusVGAState *s,
                              uint32_t dstaddr, int dst_pitch,
                              int width, int height);

struct PCICirrusVGAState {
    PCIDevice dev;
    CirrusVGAState cirrus_vga;
    MemoryRegion legacy_io_lo;
    MemoryRegion legacy_io_hi;
    MemoryRegion swapped_fb;
    MemoryRegion swapped_blt;
    bool pci_legacy_decode;
    bool precise_timing;
    bool vga_ddc;
    uint32_t reset_subsystem_id;
    uint32_t board_subsystem_id;
};

#define TYPE_PCI_CIRRUS_VGA "cirrus-vga-generic"
#define TYPE_PCI_CIRRUS_VGA_EXPLICIT "cirrus-vga-generic-pci"
#define TYPE_PCI_CIRRUS_GD5430 "gd5430-pci"
#define TYPE_PCI_CIRRUS_GD5434 "gd5434-pci"
#define TYPE_PCI_CIRRUS_GD5446 "gd5446-pci"
#define TYPE_PCI_CIRRUS_GD5446A "gd5446a-pci"
#define TYPE_PCI_CIRRUS_GD5446B "gd5446b-pci"
OBJECT_DECLARE_SIMPLE_TYPE(PCICirrusVGAState, PCI_CIRRUS_VGA)

static uint8_t rop_to_index[256];

/***************************************
 *
 *  prototypes.
 *
 ***************************************/


static void cirrus_bitblt_reset(CirrusVGAState *s);
static void cirrus_bitblt_complete(CirrusVGAState *s);
static void cirrus_bitblt_execute(CirrusVGAState *s, const uint8_t *gr,
                                  uint8_t bg, uint8_t fg);
static void cirrus_update_memory_access(CirrusVGAState *s);

/* TRM 8.24: system-level power management inhibits host VRAM access
 * but preserves DRAM refresh and the programmed display registers. */
static bool cirrus_gd5446_host_memory_disabled(const CirrusVGAState *s)
{
    return s->device_id == CIRRUS_ID_CLGD5446 &&
           (s->vga.gr[0x0e] & 0x18);
}

static bool cirrus_overlay_enabled(const CirrusVGAState *s)
{
    return s->gd5446_revision == CIRRUS_GD5446_REV_B &&
           (s->vga.cr[0x3e] & 1);
}

static void cirrus_update_shadow(CirrusVGAState *s)
{
    s->vga.force_shadow = (s->vga.sr[0x12] & CIRRUS_CURSOR_SHOW) ||
                          cirrus_overlay_enabled(s);
}
static inline void invalidate_cursor1(CirrusVGAState *s);

static bool cirrus_has_mmio(const CirrusVGAState *s)
{
    switch (s->device_id) {
    case CIRRUS_ID_CLGD5430:
    case CIRRUS_ID_CLGD5434:
    case CIRRUS_ID_CLGD5436:
    case CIRRUS_ID_CLGD5446:
        return true;
    default:
        return false;
    }
}

/*
 * CL-GD542X TRM, sections 9.28-9.49: the early ISA chips do not
 * implement GR33. Keep the later accelerator extensions out of them.
 * Do not infer the GD5430/5434/5436 register set from the ISA bus type.
 */
static bool cirrus_has_blt_modeext(const CirrusVGAState *s)
{
    switch (s->device_id) {
    case CIRRUS_ID_CLGD5422:
    case CIRRUS_ID_CLGD5424:
    case CIRRUS_ID_CLGD5426:
    case CIRRUS_ID_CLGD5428:
        return false;
    default:
        return true;
    }
}

/* GD5446 TRM 5.3: height is an 11-bit scanline count minus one. */
static uint8_t cirrus_blt_height_hi_mask(const CirrusVGAState *s)
{
    return s->device_id == CIRRUS_ID_CLGD5446 ? 0x07 : 0x1f;
}

static uint8_t cirrus_blt_addr_hi_mask(const CirrusVGAState *s)
{
    switch (s->device_id) {
    case CIRRUS_ID_CLGD5434:
    case CIRRUS_ID_CLGD5436:
    case CIRRUS_ID_CLGD5446:
        return 0x3f;
    default:
        return 0x1f;
    }
}

/***************************************
 *
 *  raster operations
 *
 ***************************************/

static bool blit_region_is_unsafe(struct CirrusVGAState *s,
                                  int32_t pitch, int32_t addr)
{
    if (!pitch) {
        return true;
    }
    if (pitch < 0) {
        int64_t min = addr
            + ((int64_t)s->cirrus_blt_height - 1) * pitch
            - s->cirrus_blt_width;
        if (min < -1 || addr >= s->vga.vram_size) {
            return true;
        }
    } else {
        int64_t max = addr
            + ((int64_t)s->cirrus_blt_height-1) * pitch
            + s->cirrus_blt_width;
        if (max > s->vga.vram_size) {
            return true;
        }
    }
    return false;
}

/* Only the explicit silicon profiles promise double-buffered commands. */
static bool cirrus_blt_buffered_supported(const CirrusVGAState *s)
{
    return s->gd5446_revision == CIRRUS_GD5446_REV_A ||
           s->gd5446_revision == CIRRUS_GD5446_REV_B;
}

/* A guest can program the next command during a host transfer. */
static uint8_t cirrus_blt_working_gr(const CirrusVGAState *s, unsigned index)
{
    return cirrus_blt_buffered_supported(s) ?
           s->cirrus_blt_working[index] : s->vga.gr[index];
}

static bool blit_is_unsafe(struct CirrusVGAState *s, bool dst_only)
{
    /* should be the case, see cirrus_bitblt_start */
    assert(s->cirrus_blt_width > 0);
    assert(s->cirrus_blt_height > 0);

    if (s->cirrus_blt_width > CIRRUS_BLTBUFSIZE) {
        return true;
    }

    if (blit_region_is_unsafe(s, s->cirrus_blt_dstpitch,
                              s->cirrus_blt_dstaddr)) {
        return true;
    }
    if (dst_only) {
        return false;
    }
    if (s->cirrus_blt_mode & CIRRUS_BLTMODE_COLOREXPAND) {
        unsigned pixels = DIV_ROUND_UP(s->cirrus_blt_width,
                                       s->cirrus_blt_pixelwidth);
        unsigned row_bytes = DIV_ROUND_UP(pixels, 8);
        uint64_t limit = MIN(s->vga.vram_size,
                             (uint64_t)s->cirrus_addr_mask + 1);

        /*
         * GD5446 TRM 5.9 and 9.4: video-memory monochrome sources are
         * linear, with byte-aligned rows, regardless of GR26/27.
         * Packed-24 transparent expansion can skip a whole source byte
         * before its initial read, even when the row is fully clipped.
         */
        if (s->cirrus_blt_pixelwidth == 3 &&
            (s->cirrus_blt_mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) &&
            !(s->device_id == CIRRUS_ID_CLGD5446 &&
              (s->cirrus_blt_modeext & CIRRUS_BLTMODEEXT_BGCLIP))) {
            row_bytes = MAX(row_bytes, 1U +
                            (cirrus_blt_working_gr(s, 0x2f) & 0x1f) / 24);
        }
        return (uint64_t)s->cirrus_blt_srcaddr +
               (uint64_t)row_bytes * s->cirrus_blt_height > limit;
    }
    if (blit_region_is_unsafe(s, s->cirrus_blt_srcpitch,
                              s->cirrus_blt_srcaddr)) {
        return true;
    }

    return false;
}

static void cirrus_bitblt_rop_nop(CirrusVGAState *s,
                                  uint32_t dstaddr, uint32_t srcaddr,
                                  int dstpitch,int srcpitch,
                                  int bltwidth,int bltheight)
{
}

static void cirrus_bitblt_fill_nop(CirrusVGAState *s,
                                   uint32_t dstaddr,
                                   int dstpitch, int bltwidth,int bltheight)
{
}

static inline uint8_t cirrus_src(CirrusVGAState *s, uint32_t srcaddr)
{
    if (s->cirrus_srccounter) {
        /* cputovideo */
        return s->cirrus_bltbuf[srcaddr & (CIRRUS_BLTBUFSIZE - 1)];
    } else {
        /* videotovideo */
        return s->vga.vram_ptr[srcaddr & s->cirrus_addr_mask];
    }
}

static inline uint16_t cirrus_src16(CirrusVGAState *s, uint32_t srcaddr)
{
    uint16_t *src;

    if (s->cirrus_srccounter) {
        /* cputovideo */
        src = (void *)&s->cirrus_bltbuf[srcaddr & (CIRRUS_BLTBUFSIZE - 1) & ~1];
    } else {
        /* videotovideo */
        src = (void *)&s->vga.vram_ptr[srcaddr & s->cirrus_addr_mask & ~1];
    }
    return *src;
}

static inline uint32_t cirrus_src32(CirrusVGAState *s, uint32_t srcaddr)
{
    uint32_t *src;

    if (s->cirrus_srccounter) {
        /* cputovideo */
        src = (void *)&s->cirrus_bltbuf[srcaddr & (CIRRUS_BLTBUFSIZE - 1) & ~3];
    } else {
        /* videotovideo */
        src = (void *)&s->vga.vram_ptr[srcaddr & s->cirrus_addr_mask & ~3];
    }
    return *src;
}

#define ROP_NAME 0
#define ROP_FN(d, s) 0
#include "cirrus_vga_rop.h"

#define ROP_NAME src_and_dst
#define ROP_FN(d, s) (s) & (d)
#include "cirrus_vga_rop.h"

#define ROP_NAME src_and_notdst
#define ROP_FN(d, s) (s) & (~(d))
#include "cirrus_vga_rop.h"

#define ROP_NAME notdst
#define ROP_FN(d, s) ~(d)
#include "cirrus_vga_rop.h"

#define ROP_NAME src
#define ROP_FN(d, s) s
#include "cirrus_vga_rop.h"

#define ROP_NAME 1
#define ROP_FN(d, s) ~0
#include "cirrus_vga_rop.h"

#define ROP_NAME notsrc_and_dst
#define ROP_FN(d, s) (~(s)) & (d)
#include "cirrus_vga_rop.h"

#define ROP_NAME src_xor_dst
#define ROP_FN(d, s) (s) ^ (d)
#include "cirrus_vga_rop.h"

#define ROP_NAME src_or_dst
#define ROP_FN(d, s) (s) | (d)
#include "cirrus_vga_rop.h"

#define ROP_NAME notsrc_or_notdst
#define ROP_FN(d, s) (~(s)) | (~(d))
#include "cirrus_vga_rop.h"

#define ROP_NAME src_notxor_dst
#define ROP_FN(d, s) ~((s) ^ (d))
#include "cirrus_vga_rop.h"

#define ROP_NAME src_or_notdst
#define ROP_FN(d, s) (s) | (~(d))
#include "cirrus_vga_rop.h"

#define ROP_NAME notsrc
#define ROP_FN(d, s) (~(s))
#include "cirrus_vga_rop.h"

#define ROP_NAME notsrc_or_dst
#define ROP_FN(d, s) (~(s)) | (d)
#include "cirrus_vga_rop.h"

#define ROP_NAME notsrc_and_notdst
#define ROP_FN(d, s) (~(s)) & (~(d))
#include "cirrus_vga_rop.h"

static const cirrus_bitblt_rop_t cirrus_fwd_rop[16] = {
    cirrus_bitblt_rop_fwd_0,
    cirrus_bitblt_rop_fwd_src_and_dst,
    cirrus_bitblt_rop_nop,
    cirrus_bitblt_rop_fwd_src_and_notdst,
    cirrus_bitblt_rop_fwd_notdst,
    cirrus_bitblt_rop_fwd_src,
    cirrus_bitblt_rop_fwd_1,
    cirrus_bitblt_rop_fwd_notsrc_and_dst,
    cirrus_bitblt_rop_fwd_src_xor_dst,
    cirrus_bitblt_rop_fwd_src_or_dst,
    cirrus_bitblt_rop_fwd_notsrc_or_notdst,
    cirrus_bitblt_rop_fwd_src_notxor_dst,
    cirrus_bitblt_rop_fwd_src_or_notdst,
    cirrus_bitblt_rop_fwd_notsrc,
    cirrus_bitblt_rop_fwd_notsrc_or_dst,
    cirrus_bitblt_rop_fwd_notsrc_and_notdst,
};

static const cirrus_bitblt_rop_t cirrus_bkwd_rop[16] = {
    cirrus_bitblt_rop_bkwd_0,
    cirrus_bitblt_rop_bkwd_src_and_dst,
    cirrus_bitblt_rop_nop,
    cirrus_bitblt_rop_bkwd_src_and_notdst,
    cirrus_bitblt_rop_bkwd_notdst,
    cirrus_bitblt_rop_bkwd_src,
    cirrus_bitblt_rop_bkwd_1,
    cirrus_bitblt_rop_bkwd_notsrc_and_dst,
    cirrus_bitblt_rop_bkwd_src_xor_dst,
    cirrus_bitblt_rop_bkwd_src_or_dst,
    cirrus_bitblt_rop_bkwd_notsrc_or_notdst,
    cirrus_bitblt_rop_bkwd_src_notxor_dst,
    cirrus_bitblt_rop_bkwd_src_or_notdst,
    cirrus_bitblt_rop_bkwd_notsrc,
    cirrus_bitblt_rop_bkwd_notsrc_or_dst,
    cirrus_bitblt_rop_bkwd_notsrc_and_notdst,
};

#define TRANSP_ROP(name) {\
    name ## _8,\
    name ## _16,\
        }
#define TRANSP_NOP(func) {\
    func,\
    func,\
        }

static const cirrus_bitblt_rop_t cirrus_fwd_transp_rop[16][2] = {
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_0),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src_and_dst),
    TRANSP_NOP(cirrus_bitblt_rop_nop),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src_and_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_1),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_notsrc_and_dst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src_xor_dst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src_or_dst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_notsrc_or_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src_notxor_dst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_src_or_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_notsrc),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_notsrc_or_dst),
    TRANSP_ROP(cirrus_bitblt_rop_fwd_transp_notsrc_and_notdst),
};

static const cirrus_bitblt_rop_t cirrus_bkwd_transp_rop[16][2] = {
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_0),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src_and_dst),
    TRANSP_NOP(cirrus_bitblt_rop_nop),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src_and_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_1),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_notsrc_and_dst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src_xor_dst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src_or_dst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_notsrc_or_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src_notxor_dst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_src_or_notdst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_notsrc),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_notsrc_or_dst),
    TRANSP_ROP(cirrus_bitblt_rop_bkwd_transp_notsrc_and_notdst),
};

#define ROP2(name) {\
    name ## _8,\
    name ## _16,\
    name ## _24,\
    name ## _32,\
        }

#define ROP_NOP2(func) {\
    func,\
    func,\
    func,\
    func,\
        }

static const cirrus_bitblt_rop_t cirrus_patternfill[16][4] = {
    ROP2(cirrus_patternfill_0),
    ROP2(cirrus_patternfill_src_and_dst),
    ROP_NOP2(cirrus_bitblt_rop_nop),
    ROP2(cirrus_patternfill_src_and_notdst),
    ROP2(cirrus_patternfill_notdst),
    ROP2(cirrus_patternfill_src),
    ROP2(cirrus_patternfill_1),
    ROP2(cirrus_patternfill_notsrc_and_dst),
    ROP2(cirrus_patternfill_src_xor_dst),
    ROP2(cirrus_patternfill_src_or_dst),
    ROP2(cirrus_patternfill_notsrc_or_notdst),
    ROP2(cirrus_patternfill_src_notxor_dst),
    ROP2(cirrus_patternfill_src_or_notdst),
    ROP2(cirrus_patternfill_notsrc),
    ROP2(cirrus_patternfill_notsrc_or_dst),
    ROP2(cirrus_patternfill_notsrc_and_notdst),
};

static const cirrus_bitblt_rop_t cirrus_colorexpand_transp[16][4] = {
    ROP2(cirrus_colorexpand_transp_0),
    ROP2(cirrus_colorexpand_transp_src_and_dst),
    ROP_NOP2(cirrus_bitblt_rop_nop),
    ROP2(cirrus_colorexpand_transp_src_and_notdst),
    ROP2(cirrus_colorexpand_transp_notdst),
    ROP2(cirrus_colorexpand_transp_src),
    ROP2(cirrus_colorexpand_transp_1),
    ROP2(cirrus_colorexpand_transp_notsrc_and_dst),
    ROP2(cirrus_colorexpand_transp_src_xor_dst),
    ROP2(cirrus_colorexpand_transp_src_or_dst),
    ROP2(cirrus_colorexpand_transp_notsrc_or_notdst),
    ROP2(cirrus_colorexpand_transp_src_notxor_dst),
    ROP2(cirrus_colorexpand_transp_src_or_notdst),
    ROP2(cirrus_colorexpand_transp_notsrc),
    ROP2(cirrus_colorexpand_transp_notsrc_or_dst),
    ROP2(cirrus_colorexpand_transp_notsrc_and_notdst),
};

static const cirrus_bitblt_rop_t cirrus_colorexpand[16][4] = {
    ROP2(cirrus_colorexpand_0),
    ROP2(cirrus_colorexpand_src_and_dst),
    ROP_NOP2(cirrus_bitblt_rop_nop),
    ROP2(cirrus_colorexpand_src_and_notdst),
    ROP2(cirrus_colorexpand_notdst),
    ROP2(cirrus_colorexpand_src),
    ROP2(cirrus_colorexpand_1),
    ROP2(cirrus_colorexpand_notsrc_and_dst),
    ROP2(cirrus_colorexpand_src_xor_dst),
    ROP2(cirrus_colorexpand_src_or_dst),
    ROP2(cirrus_colorexpand_notsrc_or_notdst),
    ROP2(cirrus_colorexpand_src_notxor_dst),
    ROP2(cirrus_colorexpand_src_or_notdst),
    ROP2(cirrus_colorexpand_notsrc),
    ROP2(cirrus_colorexpand_notsrc_or_dst),
    ROP2(cirrus_colorexpand_notsrc_and_notdst),
};

static const cirrus_bitblt_rop_t cirrus_colorexpand_pattern_transp[16][4] = {
    ROP2(cirrus_colorexpand_pattern_transp_0),
    ROP2(cirrus_colorexpand_pattern_transp_src_and_dst),
    ROP_NOP2(cirrus_bitblt_rop_nop),
    ROP2(cirrus_colorexpand_pattern_transp_src_and_notdst),
    ROP2(cirrus_colorexpand_pattern_transp_notdst),
    ROP2(cirrus_colorexpand_pattern_transp_src),
    ROP2(cirrus_colorexpand_pattern_transp_1),
    ROP2(cirrus_colorexpand_pattern_transp_notsrc_and_dst),
    ROP2(cirrus_colorexpand_pattern_transp_src_xor_dst),
    ROP2(cirrus_colorexpand_pattern_transp_src_or_dst),
    ROP2(cirrus_colorexpand_pattern_transp_notsrc_or_notdst),
    ROP2(cirrus_colorexpand_pattern_transp_src_notxor_dst),
    ROP2(cirrus_colorexpand_pattern_transp_src_or_notdst),
    ROP2(cirrus_colorexpand_pattern_transp_notsrc),
    ROP2(cirrus_colorexpand_pattern_transp_notsrc_or_dst),
    ROP2(cirrus_colorexpand_pattern_transp_notsrc_and_notdst),
};

static const cirrus_bitblt_rop_t cirrus_colorexpand_pattern[16][4] = {
    ROP2(cirrus_colorexpand_pattern_0),
    ROP2(cirrus_colorexpand_pattern_src_and_dst),
    ROP_NOP2(cirrus_bitblt_rop_nop),
    ROP2(cirrus_colorexpand_pattern_src_and_notdst),
    ROP2(cirrus_colorexpand_pattern_notdst),
    ROP2(cirrus_colorexpand_pattern_src),
    ROP2(cirrus_colorexpand_pattern_1),
    ROP2(cirrus_colorexpand_pattern_notsrc_and_dst),
    ROP2(cirrus_colorexpand_pattern_src_xor_dst),
    ROP2(cirrus_colorexpand_pattern_src_or_dst),
    ROP2(cirrus_colorexpand_pattern_notsrc_or_notdst),
    ROP2(cirrus_colorexpand_pattern_src_notxor_dst),
    ROP2(cirrus_colorexpand_pattern_src_or_notdst),
    ROP2(cirrus_colorexpand_pattern_notsrc),
    ROP2(cirrus_colorexpand_pattern_notsrc_or_dst),
    ROP2(cirrus_colorexpand_pattern_notsrc_and_notdst),
};

static const cirrus_fill_t cirrus_fill[16][4] = {
    ROP2(cirrus_fill_0),
    ROP2(cirrus_fill_src_and_dst),
    ROP_NOP2(cirrus_bitblt_fill_nop),
    ROP2(cirrus_fill_src_and_notdst),
    ROP2(cirrus_fill_notdst),
    ROP2(cirrus_fill_src),
    ROP2(cirrus_fill_1),
    ROP2(cirrus_fill_notsrc_and_dst),
    ROP2(cirrus_fill_src_xor_dst),
    ROP2(cirrus_fill_src_or_dst),
    ROP2(cirrus_fill_notsrc_or_notdst),
    ROP2(cirrus_fill_src_notxor_dst),
    ROP2(cirrus_fill_src_or_notdst),
    ROP2(cirrus_fill_notsrc),
    ROP2(cirrus_fill_notsrc_or_dst),
    ROP2(cirrus_fill_notsrc_and_notdst),
};

static inline void cirrus_bitblt_fgcol(CirrusVGAState *s, const uint8_t *gr,
                                      uint8_t fg)
{
    unsigned int color;
    switch (s->cirrus_blt_pixelwidth) {
    case 1:
        s->cirrus_blt_fgcol = fg;
        break;
    case 2:
        color = fg | (gr[0x11] << 8);
        s->cirrus_blt_fgcol = le16_to_cpu(color);
        break;
    case 3:
        s->cirrus_blt_fgcol = fg |
            (gr[0x11] << 8) | (gr[0x13] << 16);
        break;
    default:
    case 4:
        color = fg | (gr[0x11] << 8) |
            (gr[0x13] << 16) | ((uint32_t)gr[0x15] << 24);
        s->cirrus_blt_fgcol = le32_to_cpu(color);
        break;
    }
}

static inline void cirrus_bitblt_bgcol(CirrusVGAState *s, const uint8_t *gr,
                                      uint8_t bg)
{
    unsigned int color;
    switch (s->cirrus_blt_pixelwidth) {
    case 1:
        s->cirrus_blt_bgcol = bg;
        break;
    case 2:
        color = bg | (gr[0x10] << 8);
        s->cirrus_blt_bgcol = le16_to_cpu(color);
        break;
    case 3:
        s->cirrus_blt_bgcol = bg |
            (gr[0x10] << 8) | (gr[0x12] << 16);
        break;
    default:
    case 4:
        color = bg | (gr[0x10] << 8) |
            (gr[0x12] << 16) | ((uint32_t)gr[0x14] << 24);
        s->cirrus_blt_bgcol = le32_to_cpu(color);
        break;
    }
}

static void cirrus_invalidate_region(CirrusVGAState * s, int off_begin,
                                     int off_pitch, int bytesperline,
                                     int lines)
{
    int y;
    int off_cur;
    int off_cur_end;

    /*
     * Packed rows cover one contiguous VRAM interval in either direction.
     * Batch dirty logging without including padding or changing wraparound
     * handling for other blits.
     */
    if (lines > 1 && bytesperline > 0 &&
        (off_pitch == bytesperline || off_pitch == -bytesperline)) {
        int64_t first = off_begin;
        uint64_t length = (uint64_t)bytesperline * lines;
        uint64_t start;
        uint64_t limit = (uint64_t)s->cirrus_addr_mask + 1;

        if (off_pitch < 0) {
            first -= (int64_t)(lines - 1) * bytesperline + bytesperline - 1;
        }
        start = (uint64_t)first & s->cirrus_addr_mask;
        if (length <= limit - start) {
            memory_region_set_dirty(&s->vga.vram, start, length);
            return;
        }
    }

    if (off_pitch < 0) {
        off_begin -= bytesperline - 1;
    }

    for (y = 0; y < lines; y++) {
        off_cur = off_begin & s->cirrus_addr_mask;
        off_cur_end = ((off_cur + bytesperline - 1) & s->cirrus_addr_mask) + 1;
        if (off_cur_end >= off_cur) {
            memory_region_set_dirty(&s->vga.vram, off_cur, off_cur_end - off_cur);
        } else {
            /* wraparound */
            memory_region_set_dirty(&s->vga.vram, off_cur,
                                    s->cirrus_addr_mask + 1 - off_cur);
            memory_region_set_dirty(&s->vga.vram, 0, off_cur_end);
        }
        off_begin += off_pitch;
    }
}

static int cirrus_bitblt_common_patterncopy(CirrusVGAState *s)
{
    uint32_t patternsize;
    uint32_t srcaddr = 0;
    bool videosrc = !s->cirrus_srccounter;

    if (videosrc) {
        if (s->device_id == CIRRUS_ID_CLGD5446) {
            /*
             * CL-GD5446 TRM (Nov 1996), section 9.4.8, table 9-14:
             * monochrome patterns occupy 8 bytes; packed 24-bit rows
             * have 8 bytes of padding. GR2C[2:0] selects the first row.
             * Align the VRAM base, not the latched row selector.
             */
            if (s->cirrus_blt_mode & CIRRUS_BLTMODE_COLOREXPAND) {
                patternsize = 8;
            } else {
                patternsize = 64 * (s->cirrus_blt_pixelwidth == 3 ?
                                    4 : s->cirrus_blt_pixelwidth);
            }
            srcaddr = s->cirrus_blt_srcaddr & ~(patternsize - 1);
        } else {
            switch (s->vga.get_bpp(&s->vga)) {
            case 8:
                patternsize = 64;
                break;
            case 15:
            case 16:
                patternsize = 128;
                break;
            case 24:
            case 32:
            default:
                patternsize = 256;
                break;
            }
            s->cirrus_blt_srcaddr &= ~(patternsize - 1);
            srcaddr = s->cirrus_blt_srcaddr;
        }
        if (srcaddr + patternsize > s->vga.vram_size) {
            return 0;
        }
    }

    if (blit_is_unsafe(s, true)) {
        return 0;
    }

    (*s->cirrus_rop) (s, s->cirrus_blt_dstaddr,
                      srcaddr,
                      s->cirrus_blt_dstpitch, 0,
                      s->cirrus_blt_width, s->cirrus_blt_height);
    cirrus_invalidate_region(s, s->cirrus_blt_dstaddr,
                             s->cirrus_blt_dstpitch, s->cirrus_blt_width,
                             s->cirrus_blt_height);
    return 1;
}

/* fill */

static int cirrus_bitblt_solidfill(CirrusVGAState *s, int blt_rop)
{
    cirrus_fill_t rop_func;

    if (blit_is_unsafe(s, true)) {
        return 0;
    }
    rop_func = cirrus_fill[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
    rop_func(s, s->cirrus_blt_dstaddr,
             s->cirrus_blt_dstpitch,
             s->cirrus_blt_width, s->cirrus_blt_height);
    cirrus_invalidate_region(s, s->cirrus_blt_dstaddr,
                             s->cirrus_blt_dstpitch, s->cirrus_blt_width,
                             s->cirrus_blt_height);
    cirrus_bitblt_complete(s);
    return 1;
}

/***************************************
 *
 *  bitblt (video-to-video)
 *
 ***************************************/

static int cirrus_bitblt_videotovideo_patterncopy(CirrusVGAState * s)
{
    return cirrus_bitblt_common_patterncopy(s);
}

static int cirrus_bitblt_videotovideo_copy(CirrusVGAState *s)
{
    bool copied = false;

    if (blit_is_unsafe(s, false)) {
        return 0;
    }

    if (!s->cirrus_srccounter &&
        (s->cirrus_rop == cirrus_bitblt_rop_fwd_src ||
         s->cirrus_rop == cirrus_bitblt_rop_bkwd_src)) {
        copied = cirrus_copy_rect(s->vga.vram_ptr, s->cirrus_addr_mask + 1,
                                  s->cirrus_blt_dstaddr,
                                  s->cirrus_blt_srcaddr,
                                  s->cirrus_blt_dstpitch,
                                  s->cirrus_blt_srcpitch,
                                  s->cirrus_blt_width,
                                  s->cirrus_blt_height,
                                  s->cirrus_rop == cirrus_bitblt_rop_bkwd_src);
    }
    if (!copied) {
        (*s->cirrus_rop)(s, s->cirrus_blt_dstaddr,
                         s->cirrus_blt_srcaddr,
                         s->cirrus_blt_dstpitch, s->cirrus_blt_srcpitch,
                         s->cirrus_blt_width, s->cirrus_blt_height);
    }

    /* Let VGA scanout coalesce updates for both shared and shadow surfaces. */
    cirrus_invalidate_region(s, s->cirrus_blt_dstaddr,
                             s->cirrus_blt_dstpitch, s->cirrus_blt_width,
                             s->cirrus_blt_height);
    return 1;
}

/***************************************
 *
 *  bitblt (cpu-to-video)
 *
 ***************************************/

static void cirrus_bitblt_cputovideo_next(CirrusVGAState * s)
{
    int copy_count;
    uint8_t *end_ptr;

    if (s->cirrus_srccounter > 0) {
        if (s->cirrus_blt_mode & CIRRUS_BLTMODE_PATTERNCOPY) {
            cirrus_bitblt_common_patterncopy(s);
        the_end:
            s->cirrus_srccounter = 0;
            cirrus_bitblt_complete(s);
        } else {
            /* at least one scan line */
            do {
                unsigned skip = s->cirrus_blt_host_skip;
                int width = s->cirrus_blt_width - (int)skip;

                /*
                 * TRM 5.8 and 9.4.5: the programmed width includes
                 * the clipped prefix. Consume the full aligned source
                 * row, but do not write the prefix to the destination.
                 */
                if (width > 0) {
                    (*s->cirrus_rop)(s, s->cirrus_blt_dstaddr + skip,
                                     skip, 0, 0, width, 1);
                    cirrus_invalidate_region(s, s->cirrus_blt_dstaddr + skip,
                                             0, width, 1);
                }
                s->cirrus_blt_dstaddr += s->cirrus_blt_dstpitch;
                s->cirrus_srccounter -= s->cirrus_blt_srcpitch;
                if (s->cirrus_srccounter <= 0)
                    goto the_end;
                /* more bytes than needed can be transferred because of
                   word alignment, so we keep them for the next line */
                /* XXX: keep alignment to speed up transfer */
                end_ptr = s->cirrus_bltbuf + s->cirrus_blt_srcpitch;
                copy_count = MIN(s->cirrus_srcptr_end - end_ptr, CIRRUS_BLTBUFSIZE);
                memmove(s->cirrus_bltbuf, end_ptr, copy_count);
                s->cirrus_srcptr = s->cirrus_bltbuf + copy_count;
                s->cirrus_srcptr_end = s->cirrus_bltbuf + s->cirrus_blt_srcpitch;
            } while (s->cirrus_srcptr >= s->cirrus_srcptr_end);
        }
    }
}

/***************************************
 *
 *  bitblt wrapper
 *
 ***************************************/

static void cirrus_bitblt_reset(CirrusVGAState * s)
{
    int need_update;

    s->vga.gr[0x31] &=
        ~(CIRRUS_BLT_START | CIRRUS_BLT_BUSY | CIRRUS_BLT_FIFOUSED);
    need_update = s->cirrus_srcptr != &s->cirrus_bltbuf[0]
        || s->cirrus_srcptr_end != &s->cirrus_bltbuf[0];
    s->cirrus_srcptr = &s->cirrus_bltbuf[0];
    s->cirrus_srcptr_end = &s->cirrus_bltbuf[0];
    s->cirrus_srccounter = 0;
    s->cirrus_blt_host_skip = 0;
    if (!need_update)
        return;
    cirrus_update_memory_access(s);
}

static int cirrus_bitblt_cputovideo(CirrusVGAState * s)
{
    int w;

    if (blit_is_unsafe(s, true)) {
        return 0;
    }

    s->cirrus_blt_mode &= ~CIRRUS_BLTMODE_MEMSYSSRC;
    s->cirrus_blt_host_skip = 0;
    /*
     * GR2F[6:5] applies to system-to-screen byte alignment (TRM 5.8).
     * In indexed color the transparent ROP consumes individual bytes,
     * so use the same aligned prefix as an ordinary copy. Keep the
     * existing 16-bit transparent path until word alignment is modeled.
     */
    if (s->device_id == CIRRUS_ID_CLGD5446 &&
        !(s->cirrus_blt_mode & (CIRRUS_BLTMODE_BACKWARDS |
                               CIRRUS_BLTMODE_PATTERNCOPY |
                               CIRRUS_BLTMODE_COLOREXPAND)) &&
        (!(s->cirrus_blt_mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) ||
         s->cirrus_blt_pixelwidth == 1)) {
        s->cirrus_blt_host_skip = (cirrus_blt_working_gr(s, 0x2f) >> 5) & 3;
    }
    s->cirrus_srcptr = &s->cirrus_bltbuf[0];
    s->cirrus_srcptr_end = &s->cirrus_bltbuf[0];

    if (s->cirrus_blt_mode & CIRRUS_BLTMODE_PATTERNCOPY) {
        if (s->cirrus_blt_mode & CIRRUS_BLTMODE_COLOREXPAND) {
            s->cirrus_blt_srcpitch = 8;
        } else {
            /* XXX: check for 24 bpp */
            s->cirrus_blt_srcpitch = 8 * 8 * s->cirrus_blt_pixelwidth;
        }
        s->cirrus_srccounter = s->cirrus_blt_srcpitch;
    } else {
        if (s->cirrus_blt_mode & CIRRUS_BLTMODE_COLOREXPAND) {
            if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
                s->cirrus_blt_width % s->cirrus_blt_pixelwidth) {
                return 0;
            }
            w = s->cirrus_blt_width / s->cirrus_blt_pixelwidth;
            if (s->cirrus_blt_modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY)
                /* GR33[0]: source rows are padded to a whole DWORD.
                 * The transfer buffer and pitch are measured in bytes. */
                s->cirrus_blt_srcpitch = ((w + 31) >> 5) * 4;
            else
                s->cirrus_blt_srcpitch = ((w + 7) >> 3);
        } else {
            /* always align input size to 32 bits */
            s->cirrus_blt_srcpitch = (s->cirrus_blt_width + 3) & ~3;
        }
        s->cirrus_srccounter = s->cirrus_blt_srcpitch * s->cirrus_blt_height;
    }

    /* the blit_is_unsafe call above should catch this */
    assert(s->cirrus_blt_srcpitch <= CIRRUS_BLTBUFSIZE);

    s->cirrus_srcptr = s->cirrus_bltbuf;
    s->cirrus_srcptr_end = s->cirrus_bltbuf + s->cirrus_blt_srcpitch;
    cirrus_update_memory_access(s);
    return 1;
}

static int cirrus_bitblt_videotocpu(CirrusVGAState * s)
{
    /* XXX */
    qemu_log_warn_once(LOG_UNIMP,
                       "cirrus: bitblt (video to cpu) is not implemented\n");
    return 0;
}

static int cirrus_bitblt_videotovideo(CirrusVGAState * s)
{
    int ret;

    if (s->cirrus_blt_mode & CIRRUS_BLTMODE_PATTERNCOPY) {
        ret = cirrus_bitblt_videotovideo_patterncopy(s);
    } else {
        ret = cirrus_bitblt_videotovideo_copy(s);
    }
    if (ret) {
        cirrus_bitblt_complete(s);
    }
    return ret;
}

static void cirrus_bitblt_execute(CirrusVGAState *s, const uint8_t *gr,
                                  uint8_t bg, uint8_t fg)
{
    uint8_t blt_rop;

    if (!s->enable_blitter || s->device_id == CIRRUS_ID_CLGD5422 ||
        s->device_id == CIRRUS_ID_CLGD5424) {
        goto bitblt_ignore;
    }

    s->vga.gr[0x31] |= CIRRUS_BLT_BUSY;
    if (cirrus_blt_buffered_supported(s)) {
        memcpy(s->cirrus_blt_working, gr, sizeof(s->cirrus_blt_working));
    }

    s->cirrus_blt_width = (gr[0x20] | (gr[0x21] << 8)) + 1;
    s->cirrus_blt_height = (gr[0x22] |
                           ((gr[0x23] &
                             cirrus_blt_height_hi_mask(s)) << 8)) + 1;
    s->cirrus_blt_dstpitch = (gr[0x24] | (gr[0x25] << 8));
    s->cirrus_blt_srcpitch = (gr[0x26] | (gr[0x27] << 8));
    s->cirrus_blt_dstaddr =
        (gr[0x28] | (gr[0x29] << 8) | (gr[0x2a] << 16));
    s->cirrus_blt_srcaddr =
        (gr[0x2c] | (gr[0x2d] << 8) | (gr[0x2e] << 16));
    s->cirrus_blt_mode = gr[0x30];
    s->cirrus_blt_modeext = cirrus_has_blt_modeext(s) ? gr[0x33] : 0;
    blt_rop = gr[0x32];

    s->cirrus_blt_dstaddr &= s->cirrus_addr_mask;
    s->cirrus_blt_srcaddr &= s->cirrus_addr_mask;

    trace_vga_cirrus_bitblt_start(blt_rop,
                                  s->cirrus_blt_mode,
                                  s->cirrus_blt_modeext,
                                  s->cirrus_blt_width,
                                  s->cirrus_blt_height,
                                  s->cirrus_blt_dstpitch,
                                  s->cirrus_blt_srcpitch,
                                  s->cirrus_blt_dstaddr,
                                  s->cirrus_blt_srcaddr,
                                  gr[0x2f]);

    switch (s->cirrus_blt_mode & CIRRUS_BLTMODE_PIXELWIDTHMASK) {
    case CIRRUS_BLTMODE_PIXELWIDTH8:
        s->cirrus_blt_pixelwidth = 1;
        break;
    case CIRRUS_BLTMODE_PIXELWIDTH16:
        s->cirrus_blt_pixelwidth = 2;
        break;
    case CIRRUS_BLTMODE_PIXELWIDTH24:
        s->cirrus_blt_pixelwidth = 3;
        break;
    case CIRRUS_BLTMODE_PIXELWIDTH32:
        s->cirrus_blt_pixelwidth = 4;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: bitblt - pixel width is unknown\n");
        goto bitblt_ignore;
    }
    s->cirrus_blt_mode &= ~CIRRUS_BLTMODE_PIXELWIDTHMASK;

    if ((s->
         cirrus_blt_mode & (CIRRUS_BLTMODE_MEMSYSSRC |
                            CIRRUS_BLTMODE_MEMSYSDEST))
        == (CIRRUS_BLTMODE_MEMSYSSRC | CIRRUS_BLTMODE_MEMSYSDEST)) {
        qemu_log_warn_once(LOG_UNIMP,
                           "cirrus: bitblt - memory-to-memory copy requested\n");
        goto bitblt_ignore;
    }

    if ((s->cirrus_blt_modeext & CIRRUS_BLTMODEEXT_SOLIDFILL) &&
        (s->cirrus_blt_mode & (CIRRUS_BLTMODE_MEMSYSDEST |
                               CIRRUS_BLTMODE_TRANSPARENTCOMP |
                               CIRRUS_BLTMODE_PATTERNCOPY |
                               CIRRUS_BLTMODE_COLOREXPAND)) ==
         (CIRRUS_BLTMODE_PATTERNCOPY | CIRRUS_BLTMODE_COLOREXPAND)) {
        cirrus_bitblt_fgcol(s, gr, fg);
        if (!cirrus_bitblt_solidfill(s, blt_rop)) {
            goto bitblt_ignore;
        }
    } else {
        if ((s->cirrus_blt_mode & (CIRRUS_BLTMODE_COLOREXPAND |
                                   CIRRUS_BLTMODE_PATTERNCOPY)) ==
            CIRRUS_BLTMODE_COLOREXPAND) {

            if (s->cirrus_blt_mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) {
                /* GD5446 TRM 5.12: inverted transparent expansion writes
                 * foreground, not background, for a zero source bit. */
                if ((s->cirrus_blt_modeext & CIRRUS_BLTMODEEXT_COLOREXPINV) &&
                    s->device_id != CIRRUS_ID_CLGD5446) {
                    cirrus_bitblt_bgcol(s, gr, bg);
                } else {
                    cirrus_bitblt_fgcol(s, gr, fg);
                }
                s->cirrus_rop = cirrus_colorexpand_transp[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
            } else {
                cirrus_bitblt_fgcol(s, gr, fg);
                cirrus_bitblt_bgcol(s, gr, bg);
                s->cirrus_rop = cirrus_colorexpand[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
            }
        } else if (s->cirrus_blt_mode & CIRRUS_BLTMODE_PATTERNCOPY) {
            if (s->cirrus_blt_mode & CIRRUS_BLTMODE_COLOREXPAND) {
                if (s->cirrus_blt_mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) {
                    /* GD5446 TRM 5.12: inverted transparent expansion writes
                     * foreground, not background, for a zero source bit. */
                    if ((s->cirrus_blt_modeext & CIRRUS_BLTMODEEXT_COLOREXPINV) &&
                        s->device_id != CIRRUS_ID_CLGD5446) {
                        cirrus_bitblt_bgcol(s, gr, bg);
                    } else {
                        cirrus_bitblt_fgcol(s, gr, fg);
                    }
                    s->cirrus_rop = cirrus_colorexpand_pattern_transp[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
                } else {
                    cirrus_bitblt_fgcol(s, gr, fg);
                    cirrus_bitblt_bgcol(s, gr, bg);
                    s->cirrus_rop = cirrus_colorexpand_pattern[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
                }
            } else {
                s->cirrus_rop = cirrus_patternfill[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
            }
        } else {
            if (s->cirrus_blt_mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) {
                if (s->cirrus_blt_pixelwidth > 2) {
                    qemu_log_mask(LOG_GUEST_ERROR,
                                  "cirrus: src transparent without colorexpand "
                                  "must be 8bpp or 16bpp\n");
                    goto bitblt_ignore;
                }
                if (s->cirrus_blt_mode & CIRRUS_BLTMODE_BACKWARDS) {
                    s->cirrus_blt_dstpitch = -s->cirrus_blt_dstpitch;
                    s->cirrus_blt_srcpitch = -s->cirrus_blt_srcpitch;
                    s->cirrus_rop = cirrus_bkwd_transp_rop[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
                } else {
                    s->cirrus_rop = cirrus_fwd_transp_rop[rop_to_index[blt_rop]][s->cirrus_blt_pixelwidth - 1];
                }
            } else {
                if (s->cirrus_blt_mode & CIRRUS_BLTMODE_BACKWARDS) {
                    s->cirrus_blt_dstpitch = -s->cirrus_blt_dstpitch;
                    s->cirrus_blt_srcpitch = -s->cirrus_blt_srcpitch;
                    s->cirrus_rop = cirrus_bkwd_rop[rop_to_index[blt_rop]];
                } else {
                    s->cirrus_rop = cirrus_fwd_rop[rop_to_index[blt_rop]];
                }
            }
        }
        // setup bitblt engine.
        if (s->cirrus_blt_mode & CIRRUS_BLTMODE_MEMSYSSRC) {
            if (!cirrus_bitblt_cputovideo(s))
                goto bitblt_ignore;
        } else if (s->cirrus_blt_mode & CIRRUS_BLTMODE_MEMSYSDEST) {
            if (!cirrus_bitblt_videotocpu(s))
                goto bitblt_ignore;
        } else {
            if (!cirrus_bitblt_videotovideo(s))
                goto bitblt_ignore;
        }
    }
    return;
  bitblt_ignore:;
    cirrus_bitblt_reset(s);
}

static void cirrus_bitblt_start(CirrusVGAState *s)
{
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        if (s->vga.gr[0x31] & CIRRUS_BLT_RESET) {
            return;
        }
        if (s->cirrus_srccounter) {
            /* GR2A autostart can submit one command while a blit is active. */
            if (cirrus_blt_buffered_supported(s) &&
                !(s->vga.gr[0x31] & CIRRUS_BLT_FIFOUSED)) {
                memcpy(s->cirrus_blt_buffered, s->vga.gr,
                       sizeof(s->cirrus_blt_buffered));
                s->cirrus_blt_buffered[0] = s->cirrus_shadow_gr0;
                s->cirrus_blt_buffered[1] = s->cirrus_shadow_gr1;
                s->vga.gr[0x31] |= CIRRUS_BLT_FIFOUSED;
            }
            return;
        }
    }
    cirrus_bitblt_execute(s, s->vga.gr, s->cirrus_shadow_gr0,
                          s->cirrus_shadow_gr1);
}

static void cirrus_bitblt_complete(CirrusVGAState *s)
{
    bool pending = cirrus_blt_buffered_supported(s) &&
                   (s->vga.gr[0x31] & CIRRUS_BLT_FIFOUSED);

    /*
     * Clearing the pending bit before execution also bounds synchronous
     * completion: the single queued command cannot recursively re-run.
     */
    cirrus_bitblt_reset(s);
    if (pending) {
        const uint8_t *gr = s->cirrus_blt_buffered;

        s->vga.gr[0x31] |= CIRRUS_BLT_START;
        cirrus_bitblt_execute(s, gr, gr[0], gr[1]);
    }
}

/*
 * TRM 5.10: a paused host transfer remains active internally, but
 * ordinary display-memory writes must bypass its source FIFO.
 */
static bool cirrus_blt_host_paused(const CirrusVGAState *s)
{
    return s->device_id == CIRRUS_ID_CLGD5446 &&
           (s->vga.gr[0x31] & CIRRUS_BLT_PAUSE) &&
           s->cirrus_srcptr != s->cirrus_srcptr_end;
}

static void cirrus_write_bitblt(CirrusVGAState * s, unsigned reg_value)
{
    unsigned old_value;

    old_value = s->vga.gr[0x31];
    /* Alpine TRM, 9.40: the GD5430 has no automatic start control. */
    if (s->device_id == CIRRUS_ID_CLGD5430) {
        reg_value &= ~CIRRUS_BLT_AUTOSTART;
    }
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        /*
         * GD5446 TRM 5.10: BUSY and buffered-register status are
         * read-only; bit 3 is reserved.
         */
        s->vga.gr[0x31] = (reg_value & 0xe4) |
                          (old_value & (CIRRUS_BLT_BUSY | CIRRUS_BLT_START));
        if (cirrus_blt_buffered_supported(s)) {
            s->vga.gr[0x31] |= old_value & CIRRUS_BLT_FIFOUSED;
        }
        if (reg_value & CIRRUS_BLT_RESET) {
            cirrus_bitblt_reset(s);
        } else if ((reg_value & CIRRUS_BLT_START) &&
                   !(old_value & (CIRRUS_BLT_BUSY | CIRRUS_BLT_START |
                                  CIRRUS_BLT_RESET))) {
            s->vga.gr[0x31] |= CIRRUS_BLT_START;
            cirrus_bitblt_start(s);
        }
        return;
    }
    s->vga.gr[0x31] = reg_value;

    if (((old_value & CIRRUS_BLT_RESET) != 0) &&
        ((reg_value & CIRRUS_BLT_RESET) == 0)) {
        cirrus_bitblt_reset(s);
    } else if (((old_value & CIRRUS_BLT_START) == 0) &&
               ((reg_value & CIRRUS_BLT_START) != 0)) {
        cirrus_bitblt_start(s);
    }
}


/***************************************
 *
 *  basic parameters
 *
 ***************************************/

static void cirrus_get_params(VGACommonState *s1,
                              VGADisplayParams *params)
{
    CirrusVGAState * s = container_of(s1, CirrusVGAState, vga);
    uint32_t line_offset;

    line_offset = s->vga.cr[0x13]
        | ((s->vga.cr[0x1b] & 0x10) << 4);
    line_offset <<= 3;
    params->line_offset = line_offset;

    if (s->latch_display_start) {
        cirrus_gd5446_sync_display_start(s);
        params->start_addr = s->active_display_start;
    } else {
        params->start_addr = cirrus_programmed_display_start(s);
    }

    params->line_compare = s->vga.cr[0x18] |
        ((s->vga.cr[0x07] & 0x10) << 4) |
        ((s->vga.cr[0x09] & 0x40) << 3);

    params->hpel = s->vga.ar[VGA_ATC_PEL];
    params->hpel_split = s->vga.ar[VGA_ATC_MODE] & 0x20;
}

static uint32_t cirrus_get_bpp16_depth(CirrusVGAState * s)
{
    uint32_t ret = 16;

    /* GD5446 TRM 8.37: bit 7 alone selects Sierra 5:5:5 mode. */
    if (s->device_id == CIRRUS_ID_CLGD5446 &&
        (s->cirrus_hidden_dac_data & 0xc0) == 0x80) {
        return 15;
    }

    switch (s->cirrus_hidden_dac_data & 0xf) {
    case 0:
        ret = 15;
        break;                  /* Sierra HiColor */
    case 1:
        ret = 16;
        break;                  /* XGA HiColor */
    default:
        qemu_log_warn_once(LOG_GUEST_ERROR,
                           "cirrus: invalid DAC value 0x%x in 16bpp\n",
                      (s->cirrus_hidden_dac_data & 0xf));
        ret = 15;               /* XXX */
        break;
    }
    return ret;
}

/* GD5446 TRM 9.3.2.2-3: these 8-bit formats bypass the CLUT and mask.
 * Build the scanout conversion table once per refresh, not per pixel.
 */
static bool cirrus_get_direct8_pixel(VGACommonState *vga, uint8_t pixel,
                                     uint32_t *rgb)
{
    CirrusVGAState *s = container_of(vga, CirrusVGAState, vga);
    unsigned r, g, b;

    if (s->device_id != CIRRUS_ID_CLGD5446 ||
        (vga->sr[7] & 0x0f) != 1) {
        return false;
    }

    switch (s->cirrus_hidden_dac_data & 0xcf) {
    case 0xc8:
        r = g = b = pixel;
        break;
    case 0xc9:
        r = ((pixel >> 5) & 7) * 255 / 7;
        g = ((pixel >> 2) & 7) * 255 / 7;
        b = (pixel & 3) * 255 / 3;
        break;
    default:
        return false;
    }
    *rgb = rgb_to_pixel32(r, g, b);
    return true;
}

/* GD5446 TRM 8.37, 9.3.2.6: HDR[4] enables per-pixel LUT selection. */
static bool cirrus_get_mixed_rgb555(VGACommonState *vga)
{
    CirrusVGAState *s = container_of(vga, CirrusVGAState, vga);
    uint8_t hdr = s->cirrus_hidden_dac_data;
    unsigned mode = vga->sr[7] & 0x0f;

    return s->device_id == CIRRUS_ID_CLGD5446 &&
           (mode == 3 || mode == 7) &&
           (hdr & 0x90) == 0x90 &&
           (!(hdr & 0x40) || !(hdr & 0x0f));
}

/* GD5446 TRM 8.24 and 8.37: static sync or HDR C6/C7 powers down
 * the integrated DAC. The console renders black without changing VRAM. */
static bool cirrus_gd5446_display_blank(VGACommonState *vga)
{
    CirrusVGAState *s = container_of(vga, CirrusVGAState, vga);

    /* TRM 4.16: full bandwidth stops display fetches, not sync or
     * DRAM refresh. Preserve the framebuffer for unblanking. */
    return (vga->sr[1] & 0x20) ||
           (vga->gr[0x0e] & 0x1e) ||
           (s->cirrus_hidden_dac_data & 0xce) == 0xc6;
}

/* GD5446 TRM 8.2: extended packed scanout does not use VGA planar shifts. */
static bool cirrus_get_packed_scanout(VGACommonState *vga)
{
    CirrusVGAState *s = container_of(vga, CirrusVGAState, vga);

    return s->device_id == CIRRUS_ID_CLGD5446 && (vga->sr[7] & 1);
}

static int cirrus_get_bpp(VGACommonState *s1)
{
    CirrusVGAState * s = container_of(s1, CirrusVGAState, vga);
    uint32_t ret = 8;

    if (cirrus_gd5446_double_clock_palette(s)) {
        return 8;
    }
    if ((s->vga.sr[0x07] & 0x01) != 0) {
        /* Cirrus SVGA */
        switch (s->vga.sr[0x07] & CIRRUS_SR7_BPP_MASK) {
        case CIRRUS_SR7_BPP_8:
            ret = 8;
            break;
        case CIRRUS_SR7_BPP_16_DOUBLEVCLK:
            ret = cirrus_get_bpp16_depth(s);
            break;
        case CIRRUS_SR7_BPP_24:
            ret = 24;
            break;
        case CIRRUS_SR7_BPP_16:
            ret = cirrus_get_bpp16_depth(s);
            break;
        case CIRRUS_SR7_BPP_32:
            ret = 32;
            break;
        default:
            qemu_log_warn_once(LOG_GUEST_ERROR,
                               "cirrus: unsupported pixel format SR7=0x%02x; "
                               "using 8bpp\n", s->vga.sr[0x07]);
            ret = 8;
            break;
        }
    } else {
        /* VGA */
        ret = 0;
    }

    return ret;
}

static void cirrus_get_resolution(VGACommonState *s, int *pwidth, int *pheight)
{
    int width, height;

    width = (s->cr[0x01] + 1) * 8;
    if (cirrus_gd5446_double_clock_palette(
            container_of(s, CirrusVGAState, vga))) {
        width *= 2;
    }
    height = s->cr[0x12] |
        ((s->cr[0x07] & 0x02) << 7) |
        ((s->cr[0x07] & 0x40) << 3);
    height = (height + 1);
    /* interlace support */
    if (s->cr[0x1a] & 0x01)
        height = height * 2;
    *pwidth = width;
    *pheight = height;
}

/***************************************
 *
 * bank memory
 *
 ***************************************/

static void cirrus_update_bank_ptr(CirrusVGAState * s, unsigned bank_index)
{
    unsigned offset;
    unsigned limit;

    if ((s->vga.gr[0x0b] & 0x01) != 0)  /* dual bank */
        offset = s->vga.gr[0x09 + bank_index];
    else                        /* single bank */
        offset = s->vga.gr[0x09];

    if ((s->vga.gr[0x0b] & 0x20) != 0)
        offset <<= 14;
    else
        offset <<= 12;

    if (s->real_vram_size <= offset)
        limit = 0;
    else
        limit = s->real_vram_size - offset;

    if (((s->vga.gr[0x0b] & 0x01) == 0) && (bank_index != 0)) {
        if (limit > 0x8000) {
            offset += 0x8000;
            limit -= 0x8000;
        } else {
            limit = 0;
        }
    }

    if (limit > 0) {
        s->cirrus_bank_base[bank_index] = offset;
        s->cirrus_bank_limit[bank_index] = limit;
    } else {
        s->cirrus_bank_base[bank_index] = 0;
        s->cirrus_bank_limit[bank_index] = 0;
    }
}

/***************************************
 *
 *  I/O access between 0x3c4-0x3c5
 *
 ***************************************/

static int cirrus_vga_read_sr(CirrusVGAState * s)
{
    switch (s->vga.sr_index) {
    case 0x00:                  // Standard VGA
    case 0x01:                  // Standard VGA
    case 0x02:                  // Standard VGA
    case 0x03:                  // Standard VGA
    case 0x04:                  // Standard VGA
        return s->vga.sr[s->vga.sr_index];
    case 0x06:                  // Unlock Cirrus extensions
        return s->vga.sr[s->vga.sr_index];
    case 0x10:
    case 0x30:
    case 0x50:
    case 0x70:                  // Graphics Cursor X
    case 0x90:
    case 0xb0:
    case 0xd0:
    case 0xf0:                  // Graphics Cursor X
        return s->vga.sr[0x10];
    case 0x11:
    case 0x31:
    case 0x51:
    case 0x71:                  // Graphics Cursor Y
    case 0x91:
    case 0xb1:
    case 0xd1:
    case 0xf1:                  // Graphics Cursor Y
        return s->vga.sr[0x11];
    case 0x08:                  // DDC2B / EEPROM Control
        if (s->ddc.bus && (s->vga.sr[8] & 0x40)) {
            return (s->vga.sr[8] & 0x43) |
                   (s->ddc.last_clock ? 4 : 0) |
                   ((s->ddc.last_data && s->ddc.device_out) ? 0x80 : 0);
        }
        return s->vga.sr[8];
    case 0x16:                  // Display FIFO threshold
        return s->vga.sr[0x16] &
               (s->device_id == CIRRUS_ID_CLGD5446 ? 0x0f : 0xff);
    case 0x05:                  // ???
    case 0x07:                  // Extended Sequencer Mode
    case 0x09:                  // Scratch Register 0
    case 0x0a:                  // Scratch Register 1
    case 0x0b:                  // VCLK 0
    case 0x0c:                  // VCLK 1
    case 0x0d:                  // VCLK 2
    case 0x0e:                  // VCLK 3
    case 0x0f:                  // DRAM Control
    case 0x12:                  // Graphics Cursor Attribute
    case 0x13:                  // Graphics Cursor Pattern Address
    case 0x14:                  // Scratch Register 2
    case 0x15:                  // Scratch Register 3
    case 0x17:                  // Configuration Readback and Extended Control
    case 0x18:                  // Signature Generator Control
    case 0x19:                  // Signal Generator Result
    case 0x1a:                  // Signal Generator Result
    case 0x1b:                  // VCLK 0 Denominator & Post
    case 0x1c:                  // VCLK 1 Denominator & Post
    case 0x1d:                  // VCLK 2 Denominator & Post
    case 0x1e:                  // VCLK 3 Denominator & Post
    case 0x1f:                  // BIOS Write Enable and MCLK select
#ifdef DEBUG_CIRRUS
        printf("cirrus: handled inport sr_index %02x\n", s->vga.sr_index);
#endif
        return s->vga.sr[s->vga.sr_index];
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: inport sr_index 0x%02x\n", s->vga.sr_index);
        return 0xff;
    }
}

/* TRM 8.3: open-collector DDC lines, with independent pin readback. */
static void cirrus_ddc_reset(CirrusVGAState *s)
{
    I2CBus *bus = s->ddc.bus;

    if (bus) {
        i2c_end_transfer(bus);
        memset(&s->ddc, 0, sizeof(s->ddc));
        bitbang_i2c_init(&s->ddc, bus);
        s->ddc.current_addr = -1;
    }
}

static void cirrus_ddc_write(CirrusVGAState *s, uint8_t val)
{
    if (!(val & 0x40)) {
        cirrus_ddc_reset(s);
        /* EEPROM mode has no attached configuration EEPROM. */
        s->vga.sr[8] = val & 0x3f;
        return;
    }

    /* Set SDA while SCL is low before raising SCL. */
    if (!(val & 1)) {
        bitbang_i2c_set(&s->ddc, BITBANG_I2C_SCL, 0);
    }
    bitbang_i2c_set(&s->ddc, BITBANG_I2C_SDA, !!(val & 2));
    if (val & 1) {
        bitbang_i2c_set(&s->ddc, BITBANG_I2C_SCL, 1);
    }
    s->vga.sr[8] = val & 0x43;
}

static void cirrus_vga_write_sr(CirrusVGAState * s, uint32_t val)
{
    switch (s->vga.sr_index) {
    case 0x00:                  // Standard VGA
    case 0x01:                  // Standard VGA
    case 0x02:                  // Standard VGA
    case 0x03:                  // Standard VGA
    case 0x04:                  // Standard VGA
        s->vga.sr[s->vga.sr_index] = val & sr_mask[s->vga.sr_index];
        if (s->vga.sr_index == 1)
            s->vga.update_retrace_info(&s->vga);
        if (s->strict_sr07_unchained &&
            s->vga.sr_index == VGA_SEQ_MEMORY_MODE) {
            cirrus_update_memory_access(s);
        }
        break;
    case 0x06:                  // Unlock Cirrus extensions
        val &= 0x17;
        if (val == 0x12) {
            s->vga.sr[s->vga.sr_index] = 0x12;
        } else {
            s->vga.sr[s->vga.sr_index] = 0x0f;
        }
        break;
    case 0x10:
    case 0x30:
    case 0x50:
    case 0x70:                  // Graphics Cursor X
    case 0x90:
    case 0xb0:
    case 0xd0:
    case 0xf0:                  // Graphics Cursor X
        s->vga.sr[0x10] = val;
        s->vga.hw_cursor_x = (val << 3) | (s->vga.sr_index >> 5);
        break;
    case 0x11:
    case 0x31:
    case 0x51:
    case 0x71:                  // Graphics Cursor Y
    case 0x91:
    case 0xb1:
    case 0xd1:
    case 0xf1:                  // Graphics Cursor Y
        s->vga.sr[0x11] = val;
        s->vga.hw_cursor_y = (val << 3) | (s->vga.sr_index >> 5);
        break;
    case 0x08:                  // DDC2B / EEPROM Control
        if (s->ddc.bus) {
            cirrus_ddc_write(s, val);
        } else {
            s->vga.sr[8] = val;
        }
        break;
    case 0x16:                  // Display FIFO threshold
        /* GD5446 TRM 8.12: bits 7:4 are reserved. */
        s->vga.sr[0x16] = val &
                         (s->device_id == CIRRUS_ID_CLGD5446 ? 0x0f : 0xff);
        break;
    case 0x0f:                  // DRAM Control
        /* TRM 8.6: SR0F[2] reads the MD57 reset strap (CF9). */
        if (s->device_id == CIRRUS_ID_CLGD5446) {
            val = (val & ~4) | (s->dram_standard_ras ? 4 : 0);
        }
        s->vga.sr[0x0f] = val;
        break;
    case 0x07:                  // Extended Sequencer Mode
    case 0x09:                  // Scratch Register 0
    case 0x0a:                  // Scratch Register 1
    case 0x0b:                  // VCLK 0
    case 0x0c:                  // VCLK 1
    case 0x0d:                  // VCLK 2
    case 0x0e:                  // VCLK 3
    case 0x13:                  // Graphics Cursor Pattern Address
    case 0x14:                  // Scratch Register 2
    case 0x15:                  // Scratch Register 3
    case 0x18:                  // Signature Generator Control
    case 0x19:                  // Signature Generator Result
    case 0x1a:                  // Signature Generator Result
    case 0x1b:                  // VCLK 0 Denominator & Post
    case 0x1c:                  // VCLK 1 Denominator & Post
    case 0x1d:                  // VCLK 2 Denominator & Post
    case 0x1e:                  // VCLK 3 Denominator & Post
    case 0x1f:                  // BIOS Write Enable and MCLK select
        if (s->vga.sr_index == 0x07 &&
            (s->vga.sr[0x07] & 1) && !(val & 1)) {
            /* Packed VRAM writes bypass the VGA font-plane update flag. */
            s->vga.plane_updated |= 1 << 2;
        }
        /* TRM 8.5/8.18: bit 7 is reserved in N and MCLK registers. */
        if (s->device_id == CIRRUS_ID_CLGD5446 &&
            ((s->vga.sr_index >= 0x0b && s->vga.sr_index <= 0x0e) ||
             s->vga.sr_index == 0x1f)) {
            val &= 0x7f;
        }
        s->vga.sr[s->vga.sr_index] = val;
        if (s->vga.sr_index == 0x07) {
            /* Bank aliases must reflect the newly written extended mode. */
            cirrus_update_memory_access(s);
        }
        if (s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info &&
            (s->vga.sr_index == 0x07 ||
             (s->vga.sr_index >= 0x0b && s->vga.sr_index <= 0x0e) ||
             (s->vga.sr_index >= 0x1b && s->vga.sr_index <= 0x1f))) {
            s->vga.update_retrace_info(&s->vga);
        }
#ifdef DEBUG_CIRRUS
        printf("cirrus: handled outport sr_index %02x, sr_value %02x\n",
               s->vga.sr_index, val);
#endif
        break;
    case 0x12:                  // Graphics Cursor Attribute
        /* TRM 8.9: bits 6:3 are reserved. */
        s->vga.sr[0x12] = s->device_id == CIRRUS_ID_CLGD5446 ?
                         val & 0x87 : val;
        cirrus_update_shadow(s);
#ifdef DEBUG_CIRRUS
        printf("cirrus: cursor ctl SR12=%02x (force shadow: %d)\n",
               val, s->vga.force_shadow);
#endif
        break;
    case 0x17:                  // Configuration Readback and Extended Control
        if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
            /* TRM 8.13: bit 3 enables PCI2C writes; bits 5:4, 0 reserved. */
            s->vga.sr[0x17] = val & 0xce;
        } else {
            s->vga.sr[0x17] = (s->vga.sr[0x17] & 0x38) | (val & 0xc7);
        }
        cirrus_update_memory_access(s);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: outport sr_index 0x%02x, sr_value 0x%02x\n",
                      s->vga.sr_index, val);
        break;
    }
}

/***************************************
 *
 *  I/O access at 0x3c6
 *
 ***************************************/

static int cirrus_read_hidden_dac(CirrusVGAState * s)
{
    if (++s->cirrus_hidden_dac_lockindex == 5) {
        s->cirrus_hidden_dac_lockindex = 0;
        return s->cirrus_hidden_dac_data;
    }
    return s->vga.dac_pixel_mask;
}

static void cirrus_write_hidden_dac(CirrusVGAState * s, int reg_value)
{
    bool hdr_write = s->cirrus_hidden_dac_lockindex == 4;

    if (hdr_write) {
        s->cirrus_hidden_dac_data = reg_value;
        if (s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info) {
            s->vga.update_retrace_info(&s->vga);
        }
#if defined(DEBUG_CIRRUS)
        printf("cirrus: outport hidden DAC, value %02x\n", reg_value);
#endif
    } else {
        /* CL-GD5446 TRM section 4.9: mask the DAC lookup address,
         * never the stored RGB components or the direct-color pixels. */
        s->vga.dac_pixel_mask = reg_value;
    }
    trace_vga_cirrus_dac_control(s->vga.dac_pixel_mask,
                                s->cirrus_hidden_dac_data,
                                s->vga.sr[7], hdr_write);
    s->cirrus_hidden_dac_lockindex = 0;
}

/***************************************
 *
 *  I/O access at 0x3c9
 *
 ***************************************/

/* TRM 8.9: only three extended LUT entries are documented. */
static bool cirrus_extended_palette_index_valid(const CirrusVGAState *s,
                                                unsigned index)
{
    return s->device_id != CIRRUS_ID_CLGD5446 ||
           index == 0 || index == 2 || index == 15;
}

static int cirrus_vga_read_palette(CirrusVGAState * s)
{
    int val;

    if ((s->vga.sr[0x12] & CIRRUS_CURSOR_HIDDENPEL)) {
        unsigned index = s->vga.dac_read_index & 0x0f;

        /* Undefined entries read as zero; retain normal RGB sequencing. */
        val = cirrus_extended_palette_index_valid(s, index) ?
            s->cirrus_hidden_palette[index * 3 + s->vga.dac_sub_index] : 0;
    } else {
        val = s->vga.palette[s->vga.dac_read_index * 3 + s->vga.dac_sub_index];
    }
    /* GD5446 TRM 2.2.12 and 9.11: both LUT banks store six-bit RGB. */
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        val &= 0x3f;
    }
    if (++s->vga.dac_sub_index == 3) {
        s->vga.dac_sub_index = 0;
        s->vga.dac_read_index++;
    }
    return val;
}

static void cirrus_vga_write_palette(CirrusVGAState * s, int reg_value)
{
    s->vga.dac_cache[s->vga.dac_sub_index] = reg_value;
    if (++s->vga.dac_sub_index == 3) {
        bool hidden = s->vga.sr[0x12] & CIRRUS_CURSOR_HIDDENPEL;

        if (s->device_id == CIRRUS_ID_CLGD5446) {
            /* Commit complete six-bit RGB entries in either LUT bank. */
            for (unsigned i = 0; i < 3; i++) {
                s->vga.dac_cache[i] &= 0x3f;
            }
        }
        trace_vga_cirrus_dac_palette(hidden ? s->vga.dac_write_index & 0xf :
                                             s->vga.dac_write_index,
                                    hidden, s->vga.dac_cache[0] & 0x3f,
                                    s->vga.dac_cache[1] & 0x3f,
                                    s->vga.dac_cache[2] & 0x3f);
        if (hidden) {
            unsigned index = s->vga.dac_write_index & 0x0f;
            uint8_t *rgb = &s->cirrus_hidden_palette[index * 3];

            if (cirrus_extended_palette_index_valid(s, index) &&
                memcmp(rgb, s->vga.dac_cache, 3) != 0) {
                memcpy(rgb, s->vga.dac_cache, 3);
                /* SR12: cursor colors are independent of the display LUT. */
                if (index == 0 || index == 0x0f) {
                    invalidate_cursor1(s);
                }
            }
        } else {
            uint8_t *rgb = &s->vga.palette[s->vga.dac_write_index * 3];

            memcpy(rgb, s->vga.dac_cache, 3);
        }
        s->vga.dac_sub_index = 0;
        s->vga.dac_write_index++;
    }
}

/***************************************
 *
 *  I/O access between 0x3ce-0x3cf
 *
 ***************************************/

static bool cirrus_gd5446_has_gr17(const CirrusVGAState *s)
{
    return s->gd5446_revision == CIRRUS_GD5446_REV_A ||
           s->gd5446_revision == CIRRUS_GD5446_REV_B;
}

/* TRM Appendix B5: CF6 reflects the population of the MD54 pull-down. */
static void cirrus_gd5446_reset_feature_connector(CirrusVGAState *s)
{
    if (cirrus_gd5446_has_gr17(s)) {
        /* GR17[3] is set by a 6.8 kOhm pull-down at hardware reset. */
        s->vga.gr[0x17] = s->md54_pulldown ?
                         CIRRUS_VPORT_GR17_FEATURE_INPUT : 0;
    }
}

static int cirrus_vga_read_gr(CirrusVGAState * s, unsigned reg_index)
{
    if (cirrus_gd5446_has_gr17(s) &&
        (reg_index == 0x16 || reg_index == 0x17)) {
        unsigned line = 0;

        /* No capture source: interrupt status stays clear. The display
         * line counter is independent of capture (TRM 8.25-8.26). */
        if (s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info) {
            line = cirrus_gd5446_display_line(s);
        }
        if (reg_index == 0x16) {
            return line & 0xff;
        }
        return (s->vga.gr[reg_index] & CIRRUS_VPORT_GR17_CONTROL_MASK) |
               (line >> 8);
    }
    if (reg_index == 0x23) {
        return s->vga.gr[reg_index] & cirrus_blt_height_hi_mask(s);
    }
    if (reg_index == 0x31 && cirrus_blt_host_paused(s)) {
        /* A successfully suspended operation reports BUSY clear. */
        return s->vga.gr[reg_index] & ~CIRRUS_BLT_BUSY;
    }
    if (reg_index == 0x33 && !cirrus_has_blt_modeext(s)) {
        return 0xff;
    }
    /* GD5430 has only two foreground/background color bytes. */
    if (s->device_id == CIRRUS_ID_CLGD5430 &&
        reg_index >= 0x12 && reg_index <= 0x15) {
        return 0xff;
    }
    switch (reg_index) {
    case 0x00: // Standard VGA, BGCOLOR 0x000000ff
        return s->cirrus_shadow_gr0;
    case 0x01: // Standard VGA, FGCOLOR 0x000000ff
        return s->cirrus_shadow_gr1;
    case 0x02:                  // Standard VGA
    case 0x03:                  // Standard VGA
    case 0x04:                  // Standard VGA
    case 0x06:                  // Standard VGA
    case 0x07:                  // Standard VGA
    case 0x08:                  // Standard VGA
        return s->vga.gr[s->vga.gr_index];
    case 0x05:                  // Standard VGA, Cirrus extended mode
    default:
        break;
    }

    if (reg_index < 0x3a) {
        return s->vga.gr[reg_index];
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: inport gr_index 0x%02x\n", reg_index);
        return 0xff;
    }
}

static void
cirrus_vga_write_gr(CirrusVGAState * s, unsigned reg_index, int reg_value)
{
    trace_vga_cirrus_write_gr(reg_index, reg_value);
    if (s->device_id == CIRRUS_ID_CLGD5446 && reg_index == 0x0e) {
        /* GRE[4]: system-level power-down; GRE[3]: static clocks.
         * GRE[2:1]: static sync / DAC power-down. Preserve status
         * polling during the first stage, before clocks are gated.
         * External DCLK division and GR33 protection are not modeled. */
        /* Preserve existing DCLK and GR33 control readback on non-B. */
        s->vga.gr[reg_index] = reg_value &
            (s->gd5446_revision == CIRRUS_GD5446_REV_B ? 0x1e : 0xff);
        cirrus_update_memory_access(s);
        return;
    }
    if (cirrus_gd5446_has_gr17(s) && reg_index == 0x16) {
        return; /* Read-only vertical line counter. */
    }
    if (cirrus_gd5446_has_gr17(s) && reg_index == 0x17) {
        s->vga.gr[reg_index] = reg_value & CIRRUS_VPORT_GR17_CONTROL_MASK;
        return;
    }
    if (s->device_id == CIRRUS_ID_CLGD5430) {
        if (reg_index >= 0x12 && reg_index <= 0x15) {
            return;
        }
        /* Solid-fill extension is documented for GD5436, not GD5430. */
        if (reg_index == 0x33) {
            reg_value &= ~CIRRUS_BLTMODEEXT_SOLIDFILL;
        }
    }
    switch (reg_index) {
    case 0x00:                  // Standard VGA, BGCOLOR 0x000000ff
        s->vga.gr[reg_index] = reg_value & gr_mask[reg_index];
        s->cirrus_shadow_gr0 = reg_value;
        break;
    case 0x01:                  // Standard VGA, FGCOLOR 0x000000ff
        s->vga.gr[reg_index] = reg_value & gr_mask[reg_index];
        s->cirrus_shadow_gr1 = reg_value;
        break;
    case 0x02:                  // Standard VGA
    case 0x03:                  // Standard VGA
    case 0x04:                  // Standard VGA
    case 0x06:                  // Standard VGA
    case 0x07:                  // Standard VGA
    case 0x08:                  // Standard VGA
        s->vga.gr[reg_index] = reg_value & gr_mask[reg_index];
        if (s->strict_sr07_unchained && reg_index == VGA_GFX_MISC) {
            cirrus_update_memory_access(s);
        }
        break;
    case 0x05:                  // Standard VGA, Cirrus extended mode
        s->vga.gr[reg_index] = reg_value & 0x7f;
        cirrus_update_memory_access(s);
        break;
    case 0x09:                  // bank offset #0
    case 0x0A:                  // bank offset #1
        s->vga.gr[reg_index] = reg_value;
        cirrus_update_bank_ptr(s, 0);
        cirrus_update_bank_ptr(s, 1);
        cirrus_update_memory_access(s);
        break;
    case 0x0B:
        s->vga.gr[reg_index] = reg_value;
        cirrus_update_bank_ptr(s, 0);
        cirrus_update_bank_ptr(s, 1);
        cirrus_update_memory_access(s);
        break;
    case 0x10:                  // BGCOLOR 0x0000ff00
    case 0x11:                  // FGCOLOR 0x0000ff00
    case 0x12:                  // BGCOLOR 0x00ff0000
    case 0x13:                  // FGCOLOR 0x00ff0000
    case 0x14:                  // BGCOLOR 0xff000000
    case 0x15:                  // FGCOLOR 0xff000000
    case 0x20:                  // BLT WIDTH 0x0000ff
    case 0x22:                  // BLT HEIGHT 0x0000ff
    case 0x24:                  // BLT DEST PITCH 0x0000ff
    case 0x26:                  // BLT SRC PITCH 0x0000ff
    case 0x28:                  // BLT DEST ADDR 0x0000ff
    case 0x29:                  // BLT DEST ADDR 0x00ff00
    case 0x2c:                  // BLT SRC ADDR 0x0000ff
    case 0x2d:                  // BLT SRC ADDR 0x00ff00
    case 0x2f:                  // BLT WRITEMASK
    case 0x30:                  // BLT MODE
    case 0x32:                  // RASTER OP
    case 0x34:                  // BLT TRANSPARENT COLOR 0x00ff
    case 0x35:                  // BLT TRANSPARENT COLOR 0xff00
    case 0x38:                  // BLT TRANSPARENT COLOR MASK 0x00ff
    case 0x39:                  // BLT TRANSPARENT COLOR MASK 0xff00
        s->vga.gr[reg_index] = reg_value;
        break;
    case 0x33:                  // BLT MODEEXT
        if (cirrus_has_blt_modeext(s)) {
            s->vga.gr[reg_index] = reg_value;
        }
        break;
    case 0x23:                  // BLT HEIGHT high
        s->vga.gr[reg_index] = reg_value & cirrus_blt_height_hi_mask(s);
        break;
    case 0x21:                  // BLT WIDTH 0x001f00
    case 0x25:                  // BLT DEST PITCH 0x001f00
    case 0x27:                  // BLT SRC PITCH 0x001f00
        s->vga.gr[reg_index] = reg_value & 0x1f;
        break;
    case 0x2a:                  // BLT DEST ADDR high
        s->vga.gr[reg_index] = reg_value & cirrus_blt_addr_hi_mask(s);
        /* if auto start mode, starts bit blt now */
        if (s->vga.gr[0x31] & CIRRUS_BLT_AUTOSTART) {
            cirrus_bitblt_start(s);
        }
        break;
    case 0x2e:                  // BLT SRC ADDR high
        s->vga.gr[reg_index] = reg_value & cirrus_blt_addr_hi_mask(s);
        break;
    case 0x31:                  // BLT STATUS/START
        cirrus_write_bitblt(s, reg_value);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: outport gr_index 0x%02x, gr_value 0x%02x\n",
                      reg_index, reg_value);
        break;
    }
}

/***************************************
 *
 *  I/O access between 0x3d4-0x3d5
 *
 ***************************************/

static int cirrus_vga_read_cr(CirrusVGAState * s, unsigned reg_index)
{
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        uint8_t mask = cirrus_vport_reg_mask(reg_index);

        if (!mask) {
            mask = cirrus_overlay_reg_mask(reg_index);
        }
        if (mask) {
            return s->vga.cr[reg_index] & mask;
        }
    }
    switch (reg_index) {
    case 0x00:                  // Standard VGA
    case 0x01:                  // Standard VGA
    case 0x02:                  // Standard VGA
    case 0x03:                  // Standard VGA
    case 0x04:                  // Standard VGA
    case 0x05:                  // Standard VGA
    case 0x06:                  // Standard VGA
    case 0x07:                  // Standard VGA
    case 0x08:                  // Standard VGA
    case 0x09:                  // Standard VGA
    case 0x0a:                  // Standard VGA
    case 0x0b:                  // Standard VGA
    case 0x0c:                  // Standard VGA
    case 0x0d:                  // Standard VGA
    case 0x0e:                  // Standard VGA
    case 0x0f:                  // Standard VGA
    case 0x10:                  // Standard VGA
    case 0x11:                  // Standard VGA
    case 0x12:                  // Standard VGA
    case 0x13:                  // Standard VGA
    case 0x14:                  // Standard VGA
    case 0x15:                  // Standard VGA
    case 0x16:                  // Standard VGA
    case 0x17:                  // Standard VGA
    case 0x18:                  // Standard VGA
        return s->vga.cr[s->vga.cr_index];
    case 0x22:                  // Graphics Data Latches Readback (R)
        /* TRM 4.46: GR4 selects a byte of the last planar read. */
        if (s->device_id == CIRRUS_ID_CLGD5446) {
            return (cpu_to_le32(s->vga.latch) >>
                    ((s->vga.gr[VGA_GFX_PLANE_READ] & 3) * 8)) & 0xff;
        }
        return s->vga.cr[reg_index];
    case 0x24:                  // Attribute Controller Toggle Readback (R)
        return (s->vga.ar_flip_flop << 7);
    case 0x19:                  // Interlace End
    case 0x1a:                  // Miscellaneous Control
    case 0x1b:                  // Extended Display Control
    case 0x1c:                  // Sync Adjust and Genlock
    case 0x1d:                  // Overlay Extended Control
    case 0x25:                  // Part Status
    case 0x27:                  // Part ID (R)
        return s->vga.cr[s->vga.cr_index];
    case 0x26:                  // Attribute Controller Index Readback (R)
        return s->vga.ar_index & 0x3f;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: inport cr_index 0x%02x\n", reg_index);
        return 0xff;
    }
}

static void cirrus_vga_write_cr(CirrusVGAState * s, int reg_value)
{
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        unsigned index = s->vga.cr_index;
        uint8_t mask = cirrus_vport_reg_mask(index);

        if (mask) {
            /* Capture is armed by CR51[3], but no VREF or input clock
             * arrives on this disconnected port. Do not write VRAM,
             * switch buffers, or synthesize a completion interrupt. */
            s->vga.cr[index] = reg_value & mask;
            return;
        }
        mask = cirrus_overlay_reg_mask(index);
        if (mask) {
            bool was_enabled = cirrus_overlay_enabled(s);
            uint8_t value = reg_value & mask;

            if (s->vga.cr[index] != value) {
                uint8_t changed = s->vga.cr[index] ^ value;

                s->vga.cr[index] = value;
                /* CR58[6:5] are capture-only; CR3F[5,1] are interrupt
                 * controls. Neither changes the current display window. */
                if ((index == 0x58 && !(changed & 0x0f)) ||
                    (index == 0x3f && !(changed & 0x11))) {
                    return;
                }
                cirrus_update_shadow(s);
                /* Restore previously covered pixels when the window moves,
                 * is disabled, or switches to an unsupported mode. */
                if (was_enabled || cirrus_overlay_enabled(s)) {
                    s->vga.graphic_mode = -1;
                }
            }
            return;
        }
    }
    switch (s->vga.cr_index) {
    case 0x00:                  // Standard VGA
    case 0x01:                  // Standard VGA
    case 0x02:                  // Standard VGA
    case 0x03:                  // Standard VGA
    case 0x04:                  // Standard VGA
    case 0x05:                  // Standard VGA
    case 0x06:                  // Standard VGA
    case 0x07:                  // Standard VGA
    case 0x08:                  // Standard VGA
    case 0x09:                  // Standard VGA
    case 0x0a:                  // Standard VGA
    case 0x0b:                  // Standard VGA
    case 0x0c:                  // Standard VGA
    case 0x0d:                  // Standard VGA
    case 0x0e:                  // Standard VGA
    case 0x0f:                  // Standard VGA
    case 0x10:                  // Standard VGA
    case 0x11:                  // Standard VGA
    case 0x12:                  // Standard VGA
    case 0x13:                  // Standard VGA
    case 0x14:                  // Standard VGA
    case 0x15:                  // Standard VGA
    case 0x16:                  // Standard VGA
    case 0x17:                  // Standard VGA
    case 0x18:                  // Standard VGA
        /* handle CR0-7 protection */
        if ((s->vga.cr[0x11] & 0x80) && s->vga.cr_index <= 7) {
            /* can always write bit 4 of CR7 */
            if (s->vga.cr_index == 7)
                s->vga.cr[7] = (s->vga.cr[7] & ~0x10) | (reg_value & 0x10);
            return;
        }
        s->vga.cr[s->vga.cr_index] = reg_value;
        if (s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info) {
            s->vga.update_retrace_info(&s->vga);
            break;
        }
        switch(s->vga.cr_index) {
        case 0x00:
        case 0x04:
        case 0x05:
        case 0x06:
        case 0x07:
        case 0x11:
        case 0x17:
            s->vga.update_retrace_info(&s->vga);
            break;
        }
        break;
    case 0x19:                  // Interlace End
    case 0x1a:                  // Miscellaneous Control
    case 0x1b:                  // Extended Display Control
    case 0x1c:                  // Sync Adjust and Genlock
    case 0x1d:                  // Overlay Extended Control
        s->vga.cr[s->vga.cr_index] = reg_value;
        if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
            s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info &&
            (s->vga.cr_index == 0x1a || s->vga.cr_index == 0x1b)) {
            s->vga.update_retrace_info(&s->vga);
        }
#ifdef DEBUG_CIRRUS
        printf("cirrus: handled outport cr_index %02x, cr_value %02x\n",
               s->vga.cr_index, reg_value);
#endif
        break;
    case 0x22:                  // Graphics Data Latches Readback (R)
    case 0x24:                  // Attribute Controller Toggle Readback (R)
    case 0x26:                  // Attribute Controller Index Readback (R)
    case 0x27:                  // Part ID (R)
        break;
    case 0x25:                  // Part Status
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: outport cr_index 0x%02x, cr_value 0x%02x\n",
                      s->vga.cr_index, reg_value);
        break;
    }
}

/***************************************
 *
 *  memory-mapped I/O (bitblt)
 *
 ***************************************/

static uint8_t cirrus_mmio_blt_read(CirrusVGAState * s, unsigned address)
{
    int value = 0xff;

    switch (address) {
    case (CIRRUS_MMIO_BLTBGCOLOR + 0):
        value = cirrus_vga_read_gr(s, 0x00);
        break;
    case (CIRRUS_MMIO_BLTBGCOLOR + 1):
        value = cirrus_vga_read_gr(s, 0x10);
        break;
    case (CIRRUS_MMIO_BLTBGCOLOR + 2):
        value = cirrus_vga_read_gr(s, 0x12);
        break;
    case (CIRRUS_MMIO_BLTBGCOLOR + 3):
        value = cirrus_vga_read_gr(s, 0x14);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 0):
        value = cirrus_vga_read_gr(s, 0x01);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 1):
        value = cirrus_vga_read_gr(s, 0x11);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 2):
        value = cirrus_vga_read_gr(s, 0x13);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 3):
        value = cirrus_vga_read_gr(s, 0x15);
        break;
    case (CIRRUS_MMIO_BLTWIDTH + 0):
        value = cirrus_vga_read_gr(s, 0x20);
        break;
    case (CIRRUS_MMIO_BLTWIDTH + 1):
        value = cirrus_vga_read_gr(s, 0x21);
        break;
    case (CIRRUS_MMIO_BLTHEIGHT + 0):
        value = cirrus_vga_read_gr(s, 0x22);
        break;
    case (CIRRUS_MMIO_BLTHEIGHT + 1):
        value = cirrus_vga_read_gr(s, 0x23);
        break;
    case (CIRRUS_MMIO_BLTDESTPITCH + 0):
        value = cirrus_vga_read_gr(s, 0x24);
        break;
    case (CIRRUS_MMIO_BLTDESTPITCH + 1):
        value = cirrus_vga_read_gr(s, 0x25);
        break;
    case (CIRRUS_MMIO_BLTSRCPITCH + 0):
        value = cirrus_vga_read_gr(s, 0x26);
        break;
    case (CIRRUS_MMIO_BLTSRCPITCH + 1):
        value = cirrus_vga_read_gr(s, 0x27);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 0):
        value = cirrus_vga_read_gr(s, 0x28);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 1):
        value = cirrus_vga_read_gr(s, 0x29);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 2):
        value = cirrus_vga_read_gr(s, 0x2a);
        break;
    case (CIRRUS_MMIO_BLTSRCADDR + 0):
        value = cirrus_vga_read_gr(s, 0x2c);
        break;
    case (CIRRUS_MMIO_BLTSRCADDR + 1):
        value = cirrus_vga_read_gr(s, 0x2d);
        break;
    case (CIRRUS_MMIO_BLTSRCADDR + 2):
        value = cirrus_vga_read_gr(s, 0x2e);
        break;
    case CIRRUS_MMIO_BLTWRITEMASK:
        value = cirrus_vga_read_gr(s, 0x2f);
        break;
    case CIRRUS_MMIO_BLTMODE:
        value = cirrus_vga_read_gr(s, 0x30);
        break;
    case CIRRUS_MMIO_BLTROP:
        value = cirrus_vga_read_gr(s, 0x32);
        break;
    case CIRRUS_MMIO_BLTMODEEXT:
        value = cirrus_vga_read_gr(s, 0x33);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLOR + 0):
        value = cirrus_vga_read_gr(s, 0x34);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLOR + 1):
        value = cirrus_vga_read_gr(s, 0x35);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLORMASK + 0):
        value = cirrus_vga_read_gr(s, 0x38);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLORMASK + 1):
        value = cirrus_vga_read_gr(s, 0x39);
        break;
    case CIRRUS_MMIO_BLTSTATUS:
        value = cirrus_vga_read_gr(s, 0x31);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: mmio read - address 0x%04x\n", address);
        break;
    }

    trace_vga_cirrus_write_blt(address, value);
    return (uint8_t) value;
}

static void cirrus_mmio_blt_write(CirrusVGAState * s, unsigned address,
                                  uint8_t value)
{
    trace_vga_cirrus_write_blt(address, value);
    switch (address) {
    case (CIRRUS_MMIO_BLTBGCOLOR + 0):
        cirrus_vga_write_gr(s, 0x00, value);
        break;
    case (CIRRUS_MMIO_BLTBGCOLOR + 1):
        cirrus_vga_write_gr(s, 0x10, value);
        break;
    case (CIRRUS_MMIO_BLTBGCOLOR + 2):
        cirrus_vga_write_gr(s, 0x12, value);
        break;
    case (CIRRUS_MMIO_BLTBGCOLOR + 3):
        cirrus_vga_write_gr(s, 0x14, value);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 0):
        cirrus_vga_write_gr(s, 0x01, value);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 1):
        cirrus_vga_write_gr(s, 0x11, value);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 2):
        cirrus_vga_write_gr(s, 0x13, value);
        break;
    case (CIRRUS_MMIO_BLTFGCOLOR + 3):
        cirrus_vga_write_gr(s, 0x15, value);
        break;
    case (CIRRUS_MMIO_BLTWIDTH + 0):
        cirrus_vga_write_gr(s, 0x20, value);
        break;
    case (CIRRUS_MMIO_BLTWIDTH + 1):
        cirrus_vga_write_gr(s, 0x21, value);
        break;
    case (CIRRUS_MMIO_BLTHEIGHT + 0):
        cirrus_vga_write_gr(s, 0x22, value);
        break;
    case (CIRRUS_MMIO_BLTHEIGHT + 1):
        cirrus_vga_write_gr(s, 0x23, value);
        break;
    case (CIRRUS_MMIO_BLTDESTPITCH + 0):
        cirrus_vga_write_gr(s, 0x24, value);
        break;
    case (CIRRUS_MMIO_BLTDESTPITCH + 1):
        cirrus_vga_write_gr(s, 0x25, value);
        break;
    case (CIRRUS_MMIO_BLTSRCPITCH + 0):
        cirrus_vga_write_gr(s, 0x26, value);
        break;
    case (CIRRUS_MMIO_BLTSRCPITCH + 1):
        cirrus_vga_write_gr(s, 0x27, value);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 0):
        cirrus_vga_write_gr(s, 0x28, value);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 1):
        cirrus_vga_write_gr(s, 0x29, value);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 2):
        cirrus_vga_write_gr(s, 0x2a, value);
        break;
    case (CIRRUS_MMIO_BLTDESTADDR + 3):
        /* ignored */
        break;
    case (CIRRUS_MMIO_BLTSRCADDR + 0):
        cirrus_vga_write_gr(s, 0x2c, value);
        break;
    case (CIRRUS_MMIO_BLTSRCADDR + 1):
        cirrus_vga_write_gr(s, 0x2d, value);
        break;
    case (CIRRUS_MMIO_BLTSRCADDR + 2):
        cirrus_vga_write_gr(s, 0x2e, value);
        break;
    case CIRRUS_MMIO_BLTWRITEMASK:
        cirrus_vga_write_gr(s, 0x2f, value);
        break;
    case CIRRUS_MMIO_BLTMODE:
        cirrus_vga_write_gr(s, 0x30, value);
        break;
    case CIRRUS_MMIO_BLTROP:
        cirrus_vga_write_gr(s, 0x32, value);
        break;
    case CIRRUS_MMIO_BLTMODEEXT:
        cirrus_vga_write_gr(s, 0x33, value);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLOR + 0):
        cirrus_vga_write_gr(s, 0x34, value);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLOR + 1):
        cirrus_vga_write_gr(s, 0x35, value);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLORMASK + 0):
        cirrus_vga_write_gr(s, 0x38, value);
        break;
    case (CIRRUS_MMIO_BLTTRANSPARENTCOLORMASK + 1):
        cirrus_vga_write_gr(s, 0x39, value);
        break;
    case CIRRUS_MMIO_BLTSTATUS:
        cirrus_vga_write_gr(s, 0x31, value);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: mmio write - addr 0x%04x val 0x%02x (ignored)\n",
                      address, value);
        break;
    }
}

/***************************************
 *
 *  write mode 4/5
 *
 ***************************************/

/* Color expansion writes can wrap at the physical VRAM boundary. */
static void cirrus_dirty_expansion(CirrusVGAState *s, unsigned offset,
                                   unsigned length)
{
    unsigned first = MIN(length, s->real_vram_size - offset);

    memory_region_set_dirty(&s->vga.vram, offset, first);
    if (first < length) {
        memory_region_set_dirty(&s->vga.vram, 0, length - first);
    }
}

static void cirrus_mem_writeb_mode4and5_8bpp(CirrusVGAState * s,
                                             unsigned mode,
                                             unsigned offset,
                                             uint32_t mem_value)
{
    int x;
    unsigned val = mem_value;
    uint8_t *dst;

    for (x = 0; x < 8; x++) {
        dst = s->vga.vram_ptr + ((offset + x) & s->cirrus_addr_mask);
        if (val & 0x80) {
            *dst = s->cirrus_shadow_gr1;
        } else if (mode == 5) {
            *dst = s->cirrus_shadow_gr0;
        }
        val <<= 1;
    }
    cirrus_dirty_expansion(s, offset & s->cirrus_addr_mask, 8);
}

static void cirrus_mem_writeb_mode4and5_16bpp(CirrusVGAState * s,
                                              unsigned mode,
                                              unsigned offset,
                                              uint32_t mem_value)
{
    int x;
    unsigned val = mem_value;
    uint8_t *dst;

    for (x = 0; x < 8; x++) {
        dst = s->vga.vram_ptr + ((offset + 2 * x) & s->cirrus_addr_mask & ~1);
        if (val & 0x80) {
            *dst = s->cirrus_shadow_gr1;
            *(dst + 1) = s->vga.gr[0x11];
        } else if (mode == 5) {
            *dst = s->cirrus_shadow_gr0;
            *(dst + 1) = s->vga.gr[0x10];
        }
        val <<= 1;
    }
    cirrus_dirty_expansion(s, offset & s->cirrus_addr_mask & ~1, 16);
}

/***************************************
 *
 *  memory access between 0xa0000-0xbffff
 *
 ***************************************/

static bool cirrus_legacy_eram_enabled(CirrusVGAState *s);

/* GD5446 TRM 8.2: extended display and CPU addressing are independent. */
static bool cirrus_sr07_unchained(const CirrusVGAState *s)
{
    return s->strict_sr07_unchained && (s->vga.sr[7] & 1) &&
           (s->vga.sr[VGA_SEQ_MEMORY_MODE] &
            (VGA_SR04_CHN_4M | VGA_SR04_SEQ_MODE)) == VGA_SR04_SEQ_MODE &&
           !(s->vga.gr[VGA_GFX_MISC] & VGA_GR06_CHAIN_ODD_EVEN);
}

/* Resolve banked A0000 accesses to a VGA plane-group index. */
static bool cirrus_sr07_planar_index(CirrusVGAState *s, hwaddr addr,
                                     hwaddr *index)
{
    unsigned bank = addr >> 15;
    unsigned offset = addr & 0x7fff;

    if (addr >= 0x10000 || offset >= s->cirrus_bank_limit[bank]) {
        return false;
    }
    *index = s->cirrus_bank_base[bank] + offset;
    return *index < s->real_vram_size / sizeof(uint32_t);
}

static uint64_t cirrus_vga_mem_read(void *opaque,
                                    hwaddr addr,
                                    uint32_t size)
{
    CirrusVGAState *s = opaque;
    unsigned bank_index;
    unsigned bank_offset;
    uint32_t val;

    if ((cirrus_gd5446_host_memory_disabled(s) ||
         !cirrus_legacy_eram_enabled(s)) &&
        (addr < 0x18000 || !(s->vga.sr[0x07] & 1))) {
        return 0xff;
    }
    if ((s->vga.sr[0x07] & 0x01) == 0) {
        return vga_mem_readb(&s->vga, addr);
    }

    if (addr < 0x10000 && cirrus_sr07_unchained(s)) {
        hwaddr index;

        if (!cirrus_sr07_planar_index(s, addr, &index)) {
            return 0xff;
        }
        return vga_mem_read_planar(&s->vga, index,
                                   s->vga.gr[VGA_GFX_PLANE_READ]);
    }

    if (addr < 0x10000) {
        /* XXX handle bitblt */
        /* video memory */
        bank_index = addr >> 15;
        bank_offset = addr & 0x7fff;
        if (bank_offset < s->cirrus_bank_limit[bank_index]) {
            bank_offset += s->cirrus_bank_base[bank_index];
            if ((s->vga.gr[0x0B] & 0x14) == 0x14) {
                bank_offset <<= 4;
            } else if (s->vga.gr[0x0B] & 0x02) {
                bank_offset <<= 3;
            }
            bank_offset &= s->cirrus_addr_mask;
            val = *(s->vga.vram_ptr + bank_offset);
        } else
            val = 0xff;
    } else if (addr >= 0x18000 &&
               addr < (s->gd5446_revision == CIRRUS_GD5446_REV_A ?
                       0x1c000 : 0x18100)) {
        /* Revision A aliases the 256-byte MMIO block through B8000-BBFFF. */
        val = 0xff;
        if (cirrus_has_mmio(s) &&
            (s->vga.sr[0x17] & 0x44) == 0x04) {
            val = cirrus_mmio_blt_read(s, addr & 0xff);
        }
    } else {
        val = 0xff;
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: mem_readb 0x" HWADDR_FMT_plx "\n", addr);
    }
    return val;
}

/*
 * TRM 9.4.5: byte-packed color expansion can span scanlines within a
 * DWORD. After the final source byte, discard the rest of that cycle;
 * do not reinterpret it as ordinary framebuffer data.
 */
static void cirrus_blt_source_write(CirrusVGAState *s, uint64_t value,
                                    unsigned size, unsigned lane)
{
    if (cirrus_gd5446_host_memory_disabled(s)) {
        return;
    }
    for (unsigned i = 0; i < size &&
         s->cirrus_srcptr != s->cirrus_srcptr_end; i++) {
        *s->cirrus_srcptr++ = (uint8_t)(value >> (8 * (i ^ lane)));
        if (s->cirrus_srcptr == s->cirrus_srcptr_end) {
            cirrus_bitblt_cputovideo_next(s);
        }
    }
}

/* TRM 5.10: GR31[6] selects different host source paths on A and B. */
static bool cirrus_blt_alternate_source(const CirrusVGAState *s)
{
    if (!(s->vga.gr[0x31] & CIRRUS_BLT_SYSTEM_SOURCE)) {
        return false;
    }
    return s->gd5446_revision == CIRRUS_GD5446_REV_B ||
           (s->gd5446_revision == CIRRUS_GD5446_REV_A &&
            (s->cirrus_blt_mode & CIRRUS_BLTMODE_COLOREXPAND));
}

static void cirrus_vga_mem_write(void *opaque,
                                 hwaddr addr,
                                 uint64_t mem_value,
                                 uint32_t size)
{
    CirrusVGAState *s = opaque;
    unsigned bank_index;
    unsigned bank_offset;
    unsigned mode;

    if ((cirrus_gd5446_host_memory_disabled(s) ||
         !cirrus_legacy_eram_enabled(s)) &&
        (addr < 0x18000 || !(s->vga.sr[0x07] & 1))) {
        return;
    }
    if ((s->vga.sr[0x07] & 0x01) == 0) {
        vga_mem_writeb(&s->vga, addr, mem_value);
        return;
    }

    if (s->gd5446_revision == CIRRUS_GD5446_REV_A &&
        cirrus_blt_alternate_source(s) && addr >= 0x1c000 &&
        addr < 0x20000) {
        /* Revision A alternate host color expansion window: BC000-BFFFF. */
        if (!cirrus_blt_host_paused(s) &&
            s->cirrus_srcptr != s->cirrus_srcptr_end) {
            *s->cirrus_srcptr++ = (uint8_t)mem_value;
            if (s->cirrus_srcptr >= s->cirrus_srcptr_end) {
                cirrus_bitblt_cputovideo_next(s);
            }
        }
        return;
    }

    if (addr < 0x10000 && cirrus_sr07_unchained(s)) {
        hwaddr index;

        if (cirrus_sr07_planar_index(s, addr, &index)) {
            vga_mem_write_planar(&s->vga, index, mem_value,
                                 s->vga.sr[VGA_SEQ_PLANE_WRITE]);
        }
        return;
    }

    if (addr < 0x10000) {
        if (s->cirrus_srcptr != s->cirrus_srcptr_end &&
            !cirrus_blt_host_paused(s) && !cirrus_blt_alternate_source(s)) {
            /* bitblt */
            *s->cirrus_srcptr++ = (uint8_t) mem_value;
            if (s->cirrus_srcptr >= s->cirrus_srcptr_end) {
                cirrus_bitblt_cputovideo_next(s);
            }
        } else {
            /* video memory */
            bank_index = addr >> 15;
            bank_offset = addr & 0x7fff;
            if (bank_offset < s->cirrus_bank_limit[bank_index]) {
                bank_offset += s->cirrus_bank_base[bank_index];
                if ((s->vga.gr[0x0B] & 0x14) == 0x14) {
                    bank_offset <<= 4;
                } else if (s->vga.gr[0x0B] & 0x02) {
                    bank_offset <<= 3;
                }
                bank_offset &= s->cirrus_addr_mask;
                mode = s->vga.gr[0x05] & 0x7;
                if (mode < 4 || mode > 5 || ((s->vga.gr[0x0B] & 0x4) == 0)) {
                    *(s->vga.vram_ptr + bank_offset) = mem_value;
                    memory_region_set_dirty(&s->vga.vram, bank_offset, 1);
                } else {
                    if ((s->vga.gr[0x0B] & 0x14) != 0x14) {
                        cirrus_mem_writeb_mode4and5_8bpp(s, mode,
                                                         bank_offset,
                                                         mem_value);
                    } else {
                        cirrus_mem_writeb_mode4and5_16bpp(s, mode,
                                                          bank_offset,
                                                          mem_value);
                    }
                }
            }
        }
    } else if (addr >= 0x18000 &&
               addr < (s->gd5446_revision == CIRRUS_GD5446_REV_A ?
                       0x1c000 : 0x18100)) {
        /* memory-mapped I/O */
        if (cirrus_has_mmio(s) &&
            (s->vga.sr[0x17] & 0x44) == 0x04) {
            cirrus_mmio_blt_write(s, addr & 0xff, mem_value);
        }
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cirrus: mem_writeb 0x" HWADDR_FMT_plx " "
                      "value 0x%02" PRIx64 "\n", addr, mem_value);
    }
}

static uint64_t cirrus_gd5446_mem_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    uint64_t value = 0;

    for (unsigned i = 0; i < size; i++) {
        value |= (cirrus_vga_mem_read(opaque, addr + i, 1) & 0xff) << (8 * i);
    }
    return value;
}

static void cirrus_gd5446_mem_write(void *opaque, hwaddr addr,
                                    uint64_t value, unsigned size)
{
    CirrusVGAState *s = opaque;

    if (cirrus_legacy_eram_enabled(s) && addr < 0x10000 &&
        (s->vga.sr[7] & 1) && !cirrus_sr07_unchained(s) &&
        s->cirrus_srcptr != s->cirrus_srcptr_end &&
        !cirrus_blt_host_paused(s) && !cirrus_blt_alternate_source(s)) {
        cirrus_blt_source_write(s, value, size, 0);
        return;
    }
    for (unsigned i = 0; i < size; i++) {
        cirrus_vga_mem_write(s, addr + i, (uint8_t)(value >> (8 * i)), 1);
    }
}

static const MemoryRegionOps cirrus_gd5446_mem_ops = {
    .read = cirrus_gd5446_mem_read,
    .write = cirrus_gd5446_mem_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps cirrus_vga_mem_ops = {
    .read = cirrus_vga_mem_read,
    .write = cirrus_vga_mem_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

/***************************************
 *
 *  hardware cursor
 *
 ***************************************/

static inline void invalidate_cursor1(CirrusVGAState *s)
{
    if (s->last_hw_cursor_size) {
        vga_invalidate_scanlines(&s->vga,
                                 s->last_hw_cursor_y + s->last_hw_cursor_y_start,
                                 s->last_hw_cursor_y + s->last_hw_cursor_y_end);
    }
}

static inline void cirrus_cursor_compute_yrange(CirrusVGAState *s)
{
    const uint8_t *src;
    uint32_t content;
    int y, y_min, y_max;

    src = s->vga.vram_ptr + s->real_vram_size - 16 * KiB;
    if (s->vga.sr[0x12] & CIRRUS_CURSOR_LARGE) {
        src += (s->vga.sr[0x13] & 0x3c) * 256;
        y_min = 64;
        y_max = -1;
        for(y = 0; y < 64; y++) {
            content = ((uint32_t *)src)[0] |
                ((uint32_t *)src)[1] |
                ((uint32_t *)src)[2] |
                ((uint32_t *)src)[3];
            if (content) {
                if (y < y_min)
                    y_min = y;
                if (y > y_max)
                    y_max = y;
            }
            src += 16;
        }
    } else {
        src += (s->vga.sr[0x13] & 0x3f) * 256;
        y_min = 32;
        y_max = -1;
        for(y = 0; y < 32; y++) {
            content = ((uint32_t *)src)[0] |
                ((uint32_t *)(src + 128))[0];
            if (content) {
                if (y < y_min)
                    y_min = y;
                if (y > y_max)
                    y_max = y;
            }
            src += 4;
        }
    }
    if (y_min > y_max) {
        s->last_hw_cursor_y_start = 0;
        s->last_hw_cursor_y_end = 0;
    } else {
        s->last_hw_cursor_y_start = y_min;
        s->last_hw_cursor_y_end = y_max + 1;
    }
}

/* NOTE: we do not currently handle the cursor bitmap change, so we
   update the cursor only if it moves. */
static void cirrus_cursor_invalidate(VGACommonState *s1)
{
    CirrusVGAState *s = container_of(s1, CirrusVGAState, vga);
    int size;
    CirrusOverlay window;

    /*
     * Video source can be outside the primary dirty snapshot. Refresh
     * only covered scanlines; the overlay never modifies guest VRAM.
     */
    if (cirrus_overlay_enabled(s) &&
        ((s1->gr[VGA_GFX_MODE] >> 5) & 3) >= 2 &&
        cirrus_overlay_decode(s1->cr, s1->last_depth, &window) &&
        window.x < s1->last_scr_width) {
        vga_invalidate_scanlines(s1, window.top, window.bottom + 1);
    }

    if (!(s->vga.sr[0x12] & CIRRUS_CURSOR_SHOW)) {
        size = 0;
    } else {
        if (s->vga.sr[0x12] & CIRRUS_CURSOR_LARGE)
            size = 64;
        else
            size = 32;
    }
    /* invalidate last cursor and new cursor if any change */
    if (s->last_hw_cursor_size != size ||
        s->last_hw_cursor_x != s->vga.hw_cursor_x ||
        s->last_hw_cursor_y != s->vga.hw_cursor_y) {

        invalidate_cursor1(s);

        s->last_hw_cursor_size = size;
        s->last_hw_cursor_x = s->vga.hw_cursor_x;
        s->last_hw_cursor_y = s->vga.hw_cursor_y;
        /* compute the real cursor min and max y */
        cirrus_cursor_compute_yrange(s);
        invalidate_cursor1(s);
    }
}

static void vga_draw_cursor_line(uint8_t *d1,
                                 const uint8_t *src1,
                                 int poffset, int w,
                                 unsigned int color0,
                                 unsigned int color1,
                                 unsigned int color_xor)
{
    const uint8_t *plane0, *plane1;
    int x, b0, b1;
    uint8_t *d;

    d = d1;
    plane0 = src1;
    plane1 = src1 + poffset;
    for (x = 0; x < w; x++) {
        b0 = (plane0[x >> 3] >> (7 - (x & 7))) & 1;
        b1 = (plane1[x >> 3] >> (7 - (x & 7))) & 1;
        switch (b0 | (b1 << 1)) {
        case 0:
            break;
        case 1:
            ((uint32_t *)d)[0] ^= color_xor;
            break;
        case 2:
            ((uint32_t *)d)[0] = color0;
            break;
        case 3:
            ((uint32_t *)d)[0] = color1;
            break;
        }
        d += 4;
    }
}

static void cirrus_cursor_draw_line(VGACommonState *s1, uint8_t *d1, int scr_y)
{
    CirrusVGAState *s = container_of(s1, CirrusVGAState, vga);
    int w, h, x1, x2, poffset;
    unsigned int color0, color1;
    const uint8_t *palette, *src;
    uint32_t content;
    CirrusOverlay window;

    if (cirrus_overlay_enabled(s) &&
        ((s1->gr[VGA_GFX_MODE] >> 5) & 3) >= 2 &&
        cirrus_overlay_decode(s1->cr, s1->last_depth, &window)) {
        cirrus_overlay_draw(&window, s1->vram_ptr, s->real_vram_size,
                            (uint32_t *)d1, s1->last_scr_width, scr_y);
    }

    if (!(s->vga.sr[0x12] & CIRRUS_CURSOR_SHOW))
        return;
    /* fast test to see if the cursor intersects with the scan line */
    if (s->vga.sr[0x12] & CIRRUS_CURSOR_LARGE) {
        h = 64;
    } else {
        h = 32;
    }
    if (scr_y < s->vga.hw_cursor_y ||
        scr_y >= (s->vga.hw_cursor_y + h)) {
        return;
    }

    src = s->vga.vram_ptr + s->real_vram_size - 16 * KiB;
    if (s->vga.sr[0x12] & CIRRUS_CURSOR_LARGE) {
        src += (s->vga.sr[0x13] & 0x3c) * 256;
        src += (scr_y - s->vga.hw_cursor_y) * 16;
        poffset = 8;
        content = ((uint32_t *)src)[0] |
            ((uint32_t *)src)[1] |
            ((uint32_t *)src)[2] |
            ((uint32_t *)src)[3];
    } else {
        src += (s->vga.sr[0x13] & 0x3f) * 256;
        src += (scr_y - s->vga.hw_cursor_y) * 4;


        poffset = 128;
        content = ((uint32_t *)src)[0] |
            ((uint32_t *)(src + 128))[0];
    }
    /* if nothing to draw, no need to continue */
    if (!content)
        return;
    w = h;

    x1 = s->vga.hw_cursor_x;
    if (x1 >= s->vga.last_scr_width)
        return;
    x2 = s->vga.hw_cursor_x + w;
    if (x2 > s->vga.last_scr_width)
        x2 = s->vga.last_scr_width;
    w = x2 - x1;
    palette = s->cirrus_hidden_palette;
    color0 = rgb_to_pixel32(c6_to_8(palette[0x0 * 3]),
                            c6_to_8(palette[0x0 * 3 + 1]),
                            c6_to_8(palette[0x0 * 3 + 2]));
    color1 = rgb_to_pixel32(c6_to_8(palette[0xf * 3]),
                            c6_to_8(palette[0xf * 3 + 1]),
                            c6_to_8(palette[0xf * 3 + 2]));
    d1 += x1 * 4;
    vga_draw_cursor_line(d1, src, poffset, w, color0, color1, 0xffffff);
}

/***************************************
 *
 *  LFB memory access
 *
 ***************************************/

static uint64_t cirrus_linear_read(void *opaque, hwaddr addr,
                                   unsigned size)
{
    CirrusVGAState *s = opaque;
    uint32_t ret;

    addr &= s->cirrus_addr_mask;

    if ((cirrus_has_mmio(s) &&
         (s->vga.sr[0x17] & 0x44) == 0x44) &&
        ((addr & s->linear_mmio_mask) == s->linear_mmio_mask)) {
        /* memory-mapped I/O */
        ret = cirrus_mmio_blt_read(s, addr & 0xff);
    } else if (cirrus_gd5446_host_memory_disabled(s)) {
        ret = 0xff;
    } else {
        /* video memory */
        if ((s->vga.gr[0x0B] & 0x14) == 0x14) {
            addr <<= 4;
        } else if (s->vga.gr[0x0B] & 0x02) {
            addr <<= 3;
        }
        addr &= s->cirrus_addr_mask;
        ret = *(s->vga.vram_ptr + addr);
    }

    return ret;
}

static void cirrus_linear_write(void *opaque, hwaddr addr,
                                uint64_t val, unsigned size)
{
    CirrusVGAState *s = opaque;
    unsigned mode;

    addr &= s->cirrus_addr_mask;

    if ((cirrus_has_mmio(s) &&
         (s->vga.sr[0x17] & 0x44) == 0x44) &&
        ((addr & s->linear_mmio_mask) ==  s->linear_mmio_mask)) {
        /* memory-mapped I/O */
        cirrus_mmio_blt_write(s, addr & 0xff, val);
    } else if (cirrus_gd5446_host_memory_disabled(s)) {
        return;
    } else if (s->cirrus_srcptr != s->cirrus_srcptr_end &&
               !cirrus_blt_host_paused(s) && !cirrus_blt_alternate_source(s)) {
        /* bitblt */
        *s->cirrus_srcptr++ = (uint8_t) val;
        if (s->cirrus_srcptr >= s->cirrus_srcptr_end) {
            cirrus_bitblt_cputovideo_next(s);
        }
    } else {
        /* video memory */
        if ((s->vga.gr[0x0B] & 0x14) == 0x14) {
            addr <<= 4;
        } else if (s->vga.gr[0x0B] & 0x02) {
            addr <<= 3;
        }
        addr &= s->cirrus_addr_mask;

        mode = s->vga.gr[0x05] & 0x7;
        if (mode < 4 || mode > 5 || ((s->vga.gr[0x0B] & 0x4) == 0)) {
            *(s->vga.vram_ptr + addr) = (uint8_t) val;
            memory_region_set_dirty(&s->vga.vram, addr, 1);
        } else {
            if ((s->vga.gr[0x0B] & 0x14) != 0x14) {
                cirrus_mem_writeb_mode4and5_8bpp(s, mode, addr, val);
            } else {
                cirrus_mem_writeb_mode4and5_16bpp(s, mode, addr, val);
            }
        }
    }
}

/***************************************
 *
 *  system to screen memory access
 *
 ***************************************/


static uint64_t cirrus_linear_bitblt_read(void *opaque,
                                          hwaddr addr,
                                          unsigned size)
{
    CirrusVGAState *s = opaque;

    /* XXX handle bitblt */
    (void)s;
    qemu_log_mask(LOG_UNIMP,
                  "cirrus: linear bitblt is not implemented\n");

    return 0xff;
}

static void cirrus_linear_bitblt_write(void *opaque,
                                       hwaddr addr,
                                       uint64_t val,
                                       unsigned size)
{
    CirrusVGAState *s = opaque;

    if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
        (!cirrus_blt_alternate_source(s) || cirrus_blt_host_paused(s))) {
        return;
    }
    if (s->cirrus_srcptr != s->cirrus_srcptr_end) {
        /* bitblt */
        *s->cirrus_srcptr++ = (uint8_t) val;
        if (s->cirrus_srcptr >= s->cirrus_srcptr_end) {
            cirrus_bitblt_cputovideo_next(s);
        }
    }
}

static void cirrus_gd5446b_source_write(void *opaque, hwaddr addr,
                                        uint64_t value, unsigned size)
{
    CirrusVGAState *s = opaque;

    if (cirrus_blt_alternate_source(s) && !cirrus_blt_host_paused(s)) {
        cirrus_blt_source_write(s, value, size, 0);
    }
}

static uint64_t cirrus_gd5446b_source_read(void *opaque, hwaddr addr,
                                           unsigned size)
{
    /* Preserve the previous all-ones readback at every access width. */
    cirrus_linear_bitblt_read(opaque, addr, size);
    return UINT64_MAX;
}

static const MemoryRegionOps cirrus_gd5446b_source_ops = {
    .read = cirrus_gd5446b_source_read,
    .write = cirrus_gd5446b_source_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps cirrus_linear_bitblt_io_ops = {
    .read = cirrus_linear_bitblt_read,
    .write = cirrus_linear_bitblt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

/*
 * TRM 9.2.7.3, table 9-6: two additional 4 MiB views exchange
 * bytes within each 16-bit word or each 32-bit DWORD, respectively.
 * The address within a view still names the same physical VRAM.
 */
static unsigned cirrus_swapped_lane(hwaddr addr)
{
    return addr < 4 * MiB ? 1 : 3;
}

static uint64_t cirrus_swapped_fb_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    uint64_t value = 0;
    unsigned lane = cirrus_swapped_lane(addr);

    for (unsigned i = 0; i < size; i++) {
        hwaddr offset = ((addr + i) & (4 * MiB - 1)) ^ lane;

        value |= cirrus_linear_read(opaque, offset, 1) << (8 * i);
    }
    return value;
}

/* The host BitBLT source port consumes DWORDs in swapped byte order. */
static void cirrus_swapped_source_write(CirrusVGAState *s, hwaddr addr,
                                        uint64_t value, unsigned size)
{
    unsigned lane = cirrus_swapped_lane(addr);

    if (size != 4 || (addr & 3)) {
        return;
    }

    cirrus_blt_source_write(s, value, size, lane);
}

static void cirrus_swapped_fb_write(void *opaque, hwaddr addr,
                                    uint64_t value, unsigned size)
{
    CirrusVGAState *s = opaque;
    unsigned lane = cirrus_swapped_lane(addr);
    hwaddr offset = addr & (4 * MiB - 1);

    /* Preserve the legacy MMIO window at the end of each FB view. */
    bool mmio = (s->vga.sr[0x17] & 0x44) == 0x44 &&
                offset >= 4 * MiB - 256;

    if (!mmio && s->cirrus_srcptr != s->cirrus_srcptr_end &&
        !cirrus_blt_host_paused(s) && !cirrus_blt_alternate_source(s)) {
        cirrus_swapped_source_write(s, addr, value, size);
        return;
    }

    for (unsigned i = 0; i < size; i++) {
        cirrus_linear_write(s, (offset + i) ^ lane,
                            (uint8_t)(value >> (8 * i)), 1);
    }
}

static void cirrus_swapped_blt_write(void *opaque, hwaddr addr,
                                     uint64_t value, unsigned size)
{
    CirrusVGAState *s = opaque;

    if (cirrus_blt_alternate_source(s) && !cirrus_blt_host_paused(s)) {
        cirrus_swapped_source_write(s, addr, value, size);
    }
}

static uint64_t cirrus_swapped_blt_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    return UINT64_MAX;
}

static const MemoryRegionOps cirrus_swapped_fb_ops = {
    .read = cirrus_swapped_fb_read,
    .write = cirrus_swapped_fb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps cirrus_swapped_blt_ops = {
    .read = cirrus_swapped_blt_read,
    .write = cirrus_swapped_blt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* CL-GD5446 TRM 4.5: MISC[1] enables display-memory response. */
static bool cirrus_legacy_eram_enabled(CirrusVGAState *s)
{
    return !s->strict_legacy_eram ||
           (s->vga.msr & VGA_MIS_ENB_MEM_ACCESS);
}

/*
 * Gate the child regions, not the PCI VGA container: PCI command decoding
 * independently controls that container. Keep the special MMIO/host-source
 * handlers reachable when their extended windows are configured.
 */
static void cirrus_update_legacy_eram(CirrusVGAState *s)
{
    if (s->strict_legacy_eram) {
        memory_region_set_enabled(&s->low_mem,
                                  cirrus_legacy_eram_enabled(s) ||
                                  (s->vga.sr[0x07] & 1));
    }
}

static void map_linear_vram_bank(CirrusVGAState *s, unsigned bank)
{
    MemoryRegion *mr = &s->cirrus_bank[bank];
    /* The RAM alias bypasses bank-limit checks in the byte handlers.
     * Use it only if the entire 32 KiB window is backed by installed VRAM. */
    bool enabled = cirrus_legacy_eram_enabled(s) &&
        s->cirrus_bank_limit[bank] >= 0x8000
        && s->cirrus_srcptr == s->cirrus_srcptr_end
        && (s->vga.sr[0x07] & 0x01)
        && !cirrus_sr07_unchained(s)
        && !((s->vga.gr[0x0B] & 0x14) == 0x14)
        && !(s->vga.gr[0x0B] & 0x02);

    memory_region_set_enabled(mr, enabled);
    memory_region_set_alias_offset(mr, s->cirrus_bank_base[bank]);
}

static void map_linear_vram(CirrusVGAState *s)
{
    /* The fast path must expose only physically decoded VRAM. */
    if (s->bustype == CIRRUS_BUSTYPE_PCI && !s->linear_vram) {
        s->linear_vram = true;
        memory_region_add_subregion_overlap(&s->pci_bar, 0,
                                            &s->linear_vram_alias, 1);
    }
    map_linear_vram_bank(s, 0);
    map_linear_vram_bank(s, 1);
}

static void unmap_linear_vram(CirrusVGAState *s)
{
    if (s->bustype == CIRRUS_BUSTYPE_PCI && s->linear_vram) {
        s->linear_vram = false;
        memory_region_del_subregion(&s->pci_bar, &s->linear_vram_alias);
    }
    memory_region_set_enabled(&s->cirrus_bank[0], false);
    memory_region_set_enabled(&s->cirrus_bank[1], false);
}

/* Compute the memory access functions */
static void cirrus_update_memory_access(CirrusVGAState *s)
{
    unsigned mode;

    memory_region_transaction_begin();
    cirrus_update_legacy_eram(s);
    /* Direct RAM aliases bypass the byte handlers; remove them while
     * GRE[4] disables host VRAM access. MMIO stays available. */
    if (cirrus_gd5446_host_memory_disabled(s)) {
        unmap_linear_vram(s);
        memory_region_transaction_commit();
        return;
    }
    /* VLB cards decode the board-strapped high aperture only when
     * SR07[7:4] is nonzero. PCI uses BARs instead and is unaffected. */
    if (s->bustype == CIRRUS_BUSTYPE_VLBFAST ||
        s->bustype == CIRRUS_BUSTYPE_VLBSLOW) {
        memory_region_set_enabled(&s->cirrus_linear_io,
                                  (s->vga.sr[0x07] & 0xf0) != 0);
    }
    if (cirrus_has_mmio(s) &&
         (s->vga.sr[0x17] & 0x44) == 0x44) {
        goto generic_io;
    } else if (s->cirrus_srcptr != s->cirrus_srcptr_end) {
        goto generic_io;
    } else {
        if ((s->vga.gr[0x0B] & 0x14) == 0x14) {
            goto generic_io;
        } else if (s->vga.gr[0x0B] & 0x02) {
            goto generic_io;
        }

        mode = s->vga.gr[0x05] & 0x7;
        if (mode < 4 || mode > 5 || ((s->vga.gr[0x0B] & 0x4) == 0)) {
            map_linear_vram(s);
        } else {
        generic_io:
            unmap_linear_vram(s);
        }
    }
    memory_region_transaction_commit();
}


/* I/O ports */

static uint64_t cirrus_vga_ioport_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    CirrusVGAState *c = opaque;
    VGACommonState *s = &c->vga;
    int val, index;

    addr += 0x3b0;

    /* TRM 8.24: palette I/O is invalid with the clocks gated. */
    if (c->device_id == CIRRUS_ID_CLGD5446 &&
        (s->gr[0x0e] & 8) && addr >= 0x3c6 && addr <= 0x3c9) {
        return 0xff;
    }
    if (vga_ioport_invalid(s, addr)) {
        val = 0xff;
    } else {
        /* Other DAC accesses interrupt the GD5446 HDR read sequence. */
        if (c->device_id == CIRRUS_ID_CLGD5446 &&
            addr >= 0x3c7 && addr <= 0x3c9) {
            c->cirrus_hidden_dac_lockindex = 0;
        }
        switch (addr) {
        case 0x3c0:
            if (s->ar_flip_flop == 0) {
                val = s->ar_index;
            } else {
                val = 0;
            }
            break;
        case 0x3c1:
            index = s->ar_index & 0x1f;
            if (index < 21)
                val = s->ar[index];
            else
                val = 0;
            break;
        case 0x3c2:
            val = s->st00;
            break;
        case 0x3c4:
            val = s->sr_index;
            /* GD5446 TRM 8.7-8.8: read stored cursor bits, not alias. */
            if (c->device_id == CIRRUS_ID_CLGD5446) {
                switch (s->sr_index & 0x1f) {
                case 0x10:
                    val = 0x10 | ((s->hw_cursor_x & 7) << 5);
                    break;
                case 0x11:
                    val = 0x11 | ((s->hw_cursor_y & 7) << 5);
                    break;
                }
            }
            break;
        case 0x3c5:
            val = cirrus_vga_read_sr(c);
            break;
            break;
        case 0x3c6:
            val = cirrus_read_hidden_dac(c);
            break;
        case 0x3c7:
            val = s->dac_state;
            break;
        case 0x3c8:
            val = s->dac_write_index;
            c->cirrus_hidden_dac_lockindex = 0;
            break;
        case 0x3c9:
            val = cirrus_vga_read_palette(c);
            break;
        case 0x3ca:
            val = c->device_id == CIRRUS_ID_CLGD5446 ? s->fcr & 8 : s->fcr;
            break;
        case 0x3cc:
            val = s->msr;
            break;
        case 0x3ce:
            val = s->gr_index;
            break;
        case 0x3cf:
            val = cirrus_vga_read_gr(c, s->gr_index);
            break;
        case 0x3b4:
        case 0x3d4:
            val = s->cr_index;
            break;
        case 0x3b5:
        case 0x3d5:
            val = cirrus_vga_read_cr(c, s->cr_index);
            break;
        case 0x3ba:
        case 0x3da:
            /* just toggle to fool polling */
            val = s->st01 = s->retrace(s);
            s->ar_flip_flop = 0;
            break;
        default:
            val = 0x00;
            break;
        }
    }
    trace_vga_cirrus_read_io(addr, val);
    return val;
}

static void cirrus_vga_ioport_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    CirrusVGAState *c = opaque;
    VGACommonState *s = &c->vga;
    int index;

    addr += 0x3b0;

    if (c->device_id == CIRRUS_ID_CLGD5446 &&
        (s->gr[0x0e] & 8) && addr >= 0x3c6 && addr <= 0x3c9) {
        return;
    }
    /* check port range access depending on color/monochrome mode */
    if (vga_ioport_invalid(s, addr)) {
        return;
    }
    trace_vga_cirrus_write_io(addr, val);

    if (c->device_id == CIRRUS_ID_CLGD5446 &&
        addr >= 0x3c7 && addr <= 0x3c9) {
        c->cirrus_hidden_dac_lockindex = 0;
    }

    switch (addr) {
    case 0x3c0:
        if (s->ar_flip_flop == 0) {
            val &= 0x3f;
            s->ar_index = val;
        } else {
            index = s->ar_index & 0x1f;
            switch (index) {
            case 0x00 ... 0x0f:
                s->ar[index] = val & 0x3f;
                break;
            case VGA_ATC_MODE:
                if ((s->ar[index] ^ val) &
                    (VGA_ATC_MODE_LINE_GRAPHICS | VGA_ATC_MODE_BLINK)) {
                    s->full_update_gfx = 1;
                }
                s->ar[index] = val & ~0x10;
                break;
            case 0x11:
                s->ar[index] = val;
                break;
            case 0x12:
                /* VGA AR12 changes palette selection, not VRAM.
                 * Every Cirrus model must redraw existing planar pixels. */
                if ((s->ar[index] ^ val) & 0x0f) {
                    s->graphic_mode = -1;
                }
                s->ar[index] = val & ~0xc0;
                break;
            case 0x13:
                s->ar[index] = val & ~0xf0;
                break;
            case 0x14:
                s->ar[index] = val & ~0xf0;
                break;
            default:
                break;
            }
        }
        s->ar_flip_flop ^= 1;
        break;
    case 0x3c2:
        s->msr = val & ~0x10;
        if (c->strict_legacy_eram) {
            cirrus_update_memory_access(c);
        }
        s->update_retrace_info(s);
        break;
    case 0x3c4:
        s->sr_index = val;
        break;
    case 0x3c5:
        cirrus_vga_write_sr(c, val);
        break;
    case 0x3c6:
        cirrus_write_hidden_dac(c, val);
        break;
    case 0x3c7:
        s->dac_read_index = val;
        s->dac_sub_index = 0;
        s->dac_state = 3;
        break;
    case 0x3c8:
        s->dac_write_index = val;
        s->dac_sub_index = 0;
        s->dac_state = 0;
        break;
    case 0x3c9:
        cirrus_vga_write_palette(c, val);
        break;
    case 0x3ce:
        s->gr_index = val;
        break;
    case 0x3cf:
        cirrus_vga_write_gr(c, s->gr_index, val);
        break;
    case 0x3b4:
    case 0x3d4:
        s->cr_index = val;
        break;
    case 0x3b5:
    case 0x3d5:
        if (c->latch_display_start) {
            uint32_t old = cirrus_programmed_display_start(c);

            cirrus_gd5446_sync_display_start(c);
            cirrus_vga_write_cr(c, val);
            if (old != cirrus_programmed_display_start(c)) {
                cirrus_gd5446_queue_display_start(
                    c, cirrus_programmed_display_start(c));
            }
        } else {
            cirrus_vga_write_cr(c, val);
        }
        break;
    case 0x3ba:
    case 0x3da:
        /* GD5446 TRM 4.6: bit 3 controls the external VSYNC pin. */
        s->fcr = val & (c->device_id == CIRRUS_ID_CLGD5446 ? 8 : 0x10);
        break;
    }
}

/***************************************
 *
 *  memory-mapped I/O access
 *
 ***************************************/

/* GD5446 TRM 7.6, 9.2.1.3 and 9.2.3: BAR1 claims 4 KiB,
 * but only the first 32 bytes and the second 256-byte block
 * contain VGA and BitBLT registers, respectively. */
static bool cirrus_gd5446b_mmio_accepts(void *opaque, hwaddr addr,
                                       unsigned size, bool is_write,
                                       MemTxAttrs attrs)
{
    if (addr < 0x20) {
        return (size == 1 || size == 2) && size <= 0x20 - addr;
    }
    if (addr >= 0x100 && addr < 0x200) {
        return (size == 1 || size == 2 || size == 4) &&
               size <= 0x200 - addr;
    }
    /* Reserved space: no register side effects. */
    return size <= 4 && (addr >= 0x200 || size <= 0x100 - addr);
}

static uint64_t cirrus_mmio_read(void *opaque, hwaddr addr,
                                 unsigned size)
{
    CirrusVGAState *s = opaque;

    if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
        ((addr >= 0x20 && addr < 0x100) || addr >= 0x200)) {
        return 0xff;
    }
    if (addr >= 0x100) {
        return cirrus_mmio_blt_read(s, addr - 0x100);
    } else {
        return cirrus_vga_ioport_read(s, addr + 0x10, size);
    }
}

static void cirrus_mmio_write(void *opaque, hwaddr addr,
                              uint64_t val, unsigned size)
{
    CirrusVGAState *s = opaque;

    if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
        ((addr >= 0x20 && addr < 0x100) || addr >= 0x200)) {
        return;
    }
    if (addr >= 0x100) {
        cirrus_mmio_blt_write(s, addr - 0x100, val);
    } else {
        cirrus_vga_ioport_write(s, addr + 0x10, val, size);
    }
}

static const MemoryRegionOps cirrus_mmio_io_ops = {
    .read = cirrus_mmio_read,
    .write = cirrus_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static const MemoryRegionOps cirrus_gd5446b_mmio_ops = {
    .read = cirrus_mmio_read,
    .write = cirrus_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = true,
        .accepts = cirrus_gd5446b_mmio_accepts,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

/* load/save state */

/* Older migration streams have no pixel mask and used all eight bits. */
static int cirrus_pre_load(void *opaque)
{
    CirrusVGAState *s = opaque;

    s->vga.dac_pixel_mask = 0xff;
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        /* Legacy streams omit the extended palette. */
        memset(s->cirrus_hidden_palette, 0, sizeof(s->cirrus_hidden_palette));
    }
    s->display_start_deadline = 0;
    cirrus_ddc_reset(s);
    return 0;
}

static bool cirrus_pixel_mask_needed(void *opaque)
{
    CirrusVGAState *s = opaque;

    return s->vga.dac_pixel_mask != 0xff;
}

static const VMStateDescription vmstate_cirrus_pixel_mask = {
    .name = "cirrus_vga/pixel_mask",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cirrus_pixel_mask_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(vga.dac_pixel_mask, CirrusVGAState),
        VMSTATE_END_OF_LIST()
    }
};

static bool cirrus_extended_palette_needed(void *opaque)
{
    CirrusVGAState *s = opaque;

    if (s->device_id != CIRRUS_ID_CLGD5446) {
        return false;
    }
    for (unsigned i = 0; i < sizeof(s->cirrus_hidden_palette); i++) {
        if (s->cirrus_hidden_palette[i]) {
            return true;
        }
    }
    return false;
}

static int cirrus_extended_palette_post_load(void *opaque, int version_id)
{
    CirrusVGAState *s = opaque;

    if (s->device_id != CIRRUS_ID_CLGD5446) {
        return -EINVAL;
    }
    for (unsigned i = 0; i < sizeof(s->cirrus_hidden_palette); i++) {
        if (cirrus_extended_palette_index_valid(s, i / 3)) {
            s->cirrus_hidden_palette[i] &= 0x3f;
        } else {
            s->cirrus_hidden_palette[i] = 0;
        }
    }
    return 0;
}

static const VMStateDescription vmstate_cirrus_extended_palette = {
    .name = "cirrus_vga/extended_palette",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cirrus_extended_palette_needed,
    .post_load = cirrus_extended_palette_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_BUFFER(cirrus_hidden_palette, CirrusVGAState),
        VMSTATE_END_OF_LIST()
    }
};

static bool cirrus_ddc_needed(void *opaque)
{
    CirrusVGAState *s = opaque;

    return s->ddc.bus != NULL;
}

static int cirrus_ddc_pre_save(void *opaque)
{
    CirrusVGAState *s = opaque;

    s->ddc_saved_state = s->ddc.state;
    return 0;
}

static int cirrus_ddc_post_load(void *opaque, int version_id)
{
    CirrusVGAState *s = opaque;

    if (!s->ddc.bus || s->ddc_saved_state > SENT_NACK ||
        (unsigned)s->ddc.last_data > 1 ||
        (unsigned)s->ddc.last_clock > 1 ||
        (unsigned)s->ddc.device_out > 1 ||
        s->ddc.current_addr < -1 || s->ddc.current_addr > 255) {
        return -EINVAL;
    }
    s->ddc.state = s->ddc_saved_state;
    return 0;
}

static const VMStateDescription vmstate_cirrus_ddc = {
    .name = "cirrus_vga/ddc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cirrus_ddc_needed,
    .pre_save = cirrus_ddc_pre_save,
    .post_load = cirrus_ddc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(ddc_saved_state, CirrusVGAState),
        VMSTATE_INT32(ddc.last_data, CirrusVGAState),
        VMSTATE_INT32(ddc.last_clock, CirrusVGAState),
        VMSTATE_INT32(ddc.device_out, CirrusVGAState),
        VMSTATE_INT32(ddc.current_addr, CirrusVGAState),
        VMSTATE_UINT8(ddc.buffer, CirrusVGAState),
        VMSTATE_END_OF_LIST()
    }
};

static bool cirrus_display_start_needed(void *opaque)
{
    CirrusVGAState *s = opaque;

    return s->latch_display_start && s->display_start_deadline;
}

static int cirrus_display_start_post_load(void *opaque, int version_id)
{
    CirrusVGAState *s = opaque;

    if (!s->latch_display_start || s->display_start_deadline <= 0 ||
        s->active_display_start > 0xfffff ||
        s->pending_display_start != cirrus_programmed_display_start(s)) {
        return -EINVAL;
    }
    return 0;
}

static const VMStateDescription vmstate_cirrus_display_start = {
    .name = "cirrus_vga/display_start",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cirrus_display_start_needed,
    .post_load = cirrus_display_start_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(active_display_start, CirrusVGAState),
        VMSTATE_UINT32(pending_display_start, CirrusVGAState),
        VMSTATE_INT64(display_start_deadline, CirrusVGAState),
        VMSTATE_END_OF_LIST()
    }
};

static int cirrus_post_load(void *opaque, int version_id)
{
    CirrusVGAState *s = opaque;

    /* Reject malformed DAC component positions before indexing the LUT. */
    if (s->vga.dac_sub_index >= 3) {
        return -EINVAL;
    }

    /* Older streams can contain the former out-of-range reset counter. */
    if (s->device_id == CIRRUS_ID_CLGD5446 &&
        s->cirrus_hidden_dac_lockindex > 4) {
        s->cirrus_hidden_dac_lockindex = 0;
    }

    if (cirrus_blt_buffered_supported(s)) {
        s->vga.gr[0x31] &= ~CIRRUS_BLT_FIFOUSED;
    }
    s->vga.gr[0x00] = s->cirrus_shadow_gr0 & 0x0f;
    s->vga.gr[0x01] = s->cirrus_shadow_gr1 & 0x0f;
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        s->vga.sr[0x16] &= 0x0f;
        s->vga.sr[0x12] &= 0x87;
        for (unsigned i = 0x0b; i <= 0x0e; i++) {
            s->vga.sr[i] &= 0x7f;
        }
        s->vga.sr[0x1f] &= 0x7f;
        /* Older streams could contain a guest-written CF9 value. */
        s->vga.sr[0x0f] = (s->vga.sr[0x0f] & ~4) |
                          (s->dram_standard_ras ? 4 : 0);
    }

    cirrus_update_bank_ptr(s, 0);
    cirrus_update_bank_ptr(s, 1);
    cirrus_update_memory_access(s);
    if (s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info) {
        int64_t deadline = s->display_start_deadline;

        s->display_start_deadline = 0;
        s->vga.update_retrace_info(&s->vga);
        s->display_start_deadline = deadline;
        cirrus_gd5446_sync_display_start(s);
    }
    if (!s->display_start_deadline) {
        s->active_display_start = cirrus_programmed_display_start(s);
    }
    /* Derive compositor state from migrated registers. */
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        cirrus_update_shadow(s);
    }
    /* force refresh */
    s->vga.graphic_mode = -1;

    return 0;
}

static int cirrus_pre_save(void *opaque)
{
    CirrusVGAState *s = opaque;

    /* The legacy VMState does not carry the active source FIFO. */
    if (cirrus_blt_buffered_supported(s) &&
        (s->vga.gr[0x31] & CIRRUS_BLT_FIFOUSED)) {
        error_report("cirrus: cannot save a buffered BitBLT command");
        return -EBUSY;
    }
    return 0;
}

const VMStateDescription vmstate_cirrus_vga = {
    .name = "cirrus_vga",
    .version_id = 2,
    .minimum_version_id = 1,
    .pre_save = cirrus_pre_save,
    .pre_load = cirrus_pre_load,
    .post_load = cirrus_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(vga.latch, CirrusVGAState),
        VMSTATE_UINT8(vga.sr_index, CirrusVGAState),
        VMSTATE_BUFFER(vga.sr, CirrusVGAState),
        VMSTATE_UINT8(vga.gr_index, CirrusVGAState),
        VMSTATE_UINT8(cirrus_shadow_gr0, CirrusVGAState),
        VMSTATE_UINT8(cirrus_shadow_gr1, CirrusVGAState),
        VMSTATE_BUFFER_START_MIDDLE(vga.gr, CirrusVGAState, 2),
        VMSTATE_UINT8(vga.ar_index, CirrusVGAState),
        VMSTATE_BUFFER(vga.ar, CirrusVGAState),
        VMSTATE_INT32(vga.ar_flip_flop, CirrusVGAState),
        VMSTATE_UINT8(vga.cr_index, CirrusVGAState),
        VMSTATE_BUFFER(vga.cr, CirrusVGAState),
        VMSTATE_UINT8(vga.msr, CirrusVGAState),
        VMSTATE_UINT8(vga.fcr, CirrusVGAState),
        VMSTATE_UINT8(vga.st00, CirrusVGAState),
        VMSTATE_UINT8(vga.st01, CirrusVGAState),
        VMSTATE_UINT8(vga.dac_state, CirrusVGAState),
        VMSTATE_UINT8(vga.dac_sub_index, CirrusVGAState),
        VMSTATE_UINT8(vga.dac_read_index, CirrusVGAState),
        VMSTATE_UINT8(vga.dac_write_index, CirrusVGAState),
        VMSTATE_BUFFER(vga.dac_cache, CirrusVGAState),
        VMSTATE_BUFFER(vga.palette, CirrusVGAState),
        VMSTATE_INT32(vga.bank_offset, CirrusVGAState),
        VMSTATE_UINT8(cirrus_hidden_dac_lockindex, CirrusVGAState),
        VMSTATE_UINT8(cirrus_hidden_dac_data, CirrusVGAState),
        VMSTATE_UINT32(vga.hw_cursor_x, CirrusVGAState),
        VMSTATE_UINT32(vga.hw_cursor_y, CirrusVGAState),
        /* XXX: we do not save the bitblt state - we assume we do not save
           the state when the blitter is active */
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_cirrus_pixel_mask,
        &vmstate_cirrus_extended_palette,
        &vmstate_cirrus_ddc,
        &vmstate_cirrus_display_start,
        NULL
    }
};

static const VMStateDescription vmstate_pci_cirrus_vga = {
    .name = "cirrus_vga",
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_PCI_DEVICE(dev, PCICirrusVGAState),
        VMSTATE_STRUCT(cirrus_vga, PCICirrusVGAState, 0,
                       vmstate_cirrus_vga, CirrusVGAState),
        VMSTATE_END_OF_LIST()
    }
};

/***************************************
 *
 *  initialize
 *
 ***************************************/

static void cirrus_reset(void *opaque)
{
    CirrusVGAState *s = opaque;

    /* Cancel a partially supplied host-to-video operation on machine reset. */
    s->cirrus_srcptr = s->cirrus_bltbuf;
    s->cirrus_srcptr_end = s->cirrus_bltbuf;
    s->cirrus_srccounter = 0;
    s->cirrus_blt_host_skip = 0;
    vga_common_reset(&s->vga);
    cirrus_gd5446_reset_feature_connector(s);
    s->active_display_start = 0;
    s->pending_display_start = 0;
    s->display_start_deadline = 0;
    /* Reset derived state with the registers that define it. In particular,
     * entering packed-pixel mode before writing GR9/GRB must select bank 0,
     * not a stale bank from before reset. */
    s->cirrus_shadow_gr0 = s->vga.gr[0];
    s->cirrus_shadow_gr1 = s->vga.gr[1];
    cirrus_update_bank_ptr(s, 0);
    cirrus_update_bank_ptr(s, 1);
    cirrus_ddc_reset(s);
    /* Reset cursor state alongside the sequencer registers. */
    s->vga.hw_cursor_x = 0;
    s->vga.hw_cursor_y = 0;
    s->last_hw_cursor_size = 0;
    s->last_hw_cursor_x = 0;
    s->last_hw_cursor_y = 0;
    s->last_hw_cursor_y_start = 0;
    s->last_hw_cursor_y_end = 0;
    cirrus_update_shadow(s);
    unmap_linear_vram(s);
    s->vga.sr[0x06] = 0x0f;
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        /* 4MB 64 bit memory config, always PCI */
        /* Board defaults: 60.9 MHz FPM or 80.5 MHz EDO (TRM B3). */
        s->vga.sr[0x1f] = s->dram_standard_ras ? 0x22 : 0x2d;
        /* EDO requires extended RAS timing (TRM Appendix B3). */
        s->vga.gr[0x18] = s->dram_standard_ras ? 0x0b : 0x0f;
        s->vga.sr[0x0f] = 0x98 | (s->dram_standard_ras ? 4 : 0);
        if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
            PCICirrusVGAState *d = container_of(s, PCICirrusVGAState,
                                               cirrus_vga);

            s->vga.sr[0x17] = 0;
            pci_set_long(d->dev.config + PCI_SUBSYSTEM_VENDOR_ID,
                         d->reset_subsystem_id);
        } else {
            s->vga.sr[0x17] = 0x20;
        }
        s->vga.sr[0x15] = 0x04; /* memory size, 3=2MB, 4=4MB */
    } else {
        s->vga.sr[0x1F] = 0x22;         // MemClock
        /* Report installed memory, rather than the chip's maximum. */
        s->vga.sr[0x0F] = (s->device_id == CIRRUS_ID_CLGD5422 ||
                          s->device_id == CIRRUS_ID_CLGD5424 ||
                          ((s->device_id == CIRRUS_ID_CLGD5426 ||
                            s->device_id == CIRRUS_ID_CLGD5428) &&
                           s->real_vram_size == MiB)) ?
                         CIRRUS_MEMSIZE_1M : CIRRUS_MEMSIZE_2M;
        s->vga.sr[0x17] = s->bustype;
        if (s->device_id == CIRRUS_ID_CLGD5430) {
            /* Keep the existing BIOS scratch-register size convention. */
            s->vga.sr[0x0f] = s->real_vram_size == MiB ?
                             CIRRUS_MEMSIZE_1M : CIRRUS_MEMSIZE_2M;
            s->vga.sr[0x15] = s->real_vram_size == MiB ? 2 : 3;
        } else if (s->device_id == CIRRUS_ID_CLGD5434) {
            /* SR0F bandwidth and bank-switching bits; driver memory probe. */
            s->vga.sr[0x0f] = s->real_vram_size == MiB ?
                             CIRRUS_MEMSIZE_1M : CIRRUS_MEMSIZE_2M;
            if (s->real_vram_size == 4 * MiB) {
                s->vga.sr[0x0f] |= CIRRUS_MEMSIZEEXT_DOUBLE;
            }
            s->vga.sr[0x15] = s->real_vram_size == MiB ? 2 :
                              s->real_vram_size == 2 * MiB ? 3 : 4;
        }
    }
    s->vga.cr[0x27] = s->device_id;
    cirrus_update_legacy_eram(s);
    if (s->bustype == CIRRUS_BUSTYPE_VLBFAST ||
        s->bustype == CIRRUS_BUSTYPE_VLBSLOW) {
        memory_region_set_enabled(&s->cirrus_linear_io,
                                  (s->vga.sr[0x07] & 0xf0) != 0);
    }

    /* GD5446 TRM 8.37: the first four reads after reset access the mask. */
    s->cirrus_hidden_dac_lockindex =
        s->device_id == CIRRUS_ID_CLGD5446 ? 0 : 5;
    s->cirrus_hidden_dac_data = 0;
    if (s->vga.update_retrace_info == cirrus_gd5446_update_retrace_info) {
        /* GD5446 TRM 8.5: power-on values of the four PLL register pairs. */
        static const uint8_t numerator[] = { 0x66, 0x5b, 0x45, 0x7e };
        static const uint8_t denominator[] = { 0x3b, 0x2f, 0x30, 0x33 };

        memcpy(&s->vga.sr[0x0b], numerator, sizeof(numerator));
        memcpy(&s->vga.sr[0x1b], denominator, sizeof(denominator));
        s->vga.update_retrace_info(&s->vga);
    }
}

static uint64_t cirrus_gd5446_linear_read(void *opaque, hwaddr addr,
                                          unsigned size)
{
    uint64_t value = 0;

    for (unsigned i = 0; i < size; i++) {
        value |= (cirrus_linear_read(opaque, addr + i, 1) & 0xff) << (8 * i);
    }
    return value;
}

static void cirrus_gd5446_linear_write(void *opaque, hwaddr addr,
                                       uint64_t value, unsigned size)
{
    CirrusVGAState *s = opaque;
    bool mmio = (s->vga.sr[0x17] & 0x44) == 0x44 &&
                ((addr & s->linear_mmio_mask) == s->linear_mmio_mask);

    if (!mmio && s->cirrus_srcptr != s->cirrus_srcptr_end &&
        !cirrus_blt_host_paused(s) && !cirrus_blt_alternate_source(s)) {
        cirrus_blt_source_write(s, value, size, 0);
        return;
    }
    for (unsigned i = 0; i < size; i++) {
        cirrus_linear_write(s, addr + i, (uint8_t)(value >> (8 * i)), 1);
    }
}

static const MemoryRegionOps cirrus_gd5446_linear_ops = {
    .read = cirrus_gd5446_linear_read,
    .write = cirrus_gd5446_linear_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps cirrus_linear_io_ops = {
    .read = cirrus_linear_read,
    .write = cirrus_linear_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static const MemoryRegionOps cirrus_vga_io_ops = {
    .read = cirrus_vga_ioport_read,
    .write = cirrus_vga_ioport_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

void cirrus_init_common(CirrusVGAState *s, Object *owner,
                        int device_id, int bustype,
                        MemoryRegion *system_memory, MemoryRegion *system_io)
{
    int i;
    static int inited;

    if (!inited) {
        inited = 1;
        for(i = 0;i < 256; i++)
            rop_to_index[i] = CIRRUS_ROP_NOP_INDEX; /* nop rop */
        rop_to_index[CIRRUS_ROP_0] = 0;
        rop_to_index[CIRRUS_ROP_SRC_AND_DST] = 1;
        rop_to_index[CIRRUS_ROP_NOP] = 2;
        rop_to_index[CIRRUS_ROP_SRC_AND_NOTDST] = 3;
        rop_to_index[CIRRUS_ROP_NOTDST] = 4;
        rop_to_index[CIRRUS_ROP_SRC] = 5;
        rop_to_index[CIRRUS_ROP_1] = 6;
        rop_to_index[CIRRUS_ROP_NOTSRC_AND_DST] = 7;
        rop_to_index[CIRRUS_ROP_SRC_XOR_DST] = 8;
        rop_to_index[CIRRUS_ROP_SRC_OR_DST] = 9;
        rop_to_index[CIRRUS_ROP_NOTSRC_OR_NOTDST] = 10;
        rop_to_index[CIRRUS_ROP_SRC_NOTXOR_DST] = 11;
        rop_to_index[CIRRUS_ROP_SRC_OR_NOTDST] = 12;
        rop_to_index[CIRRUS_ROP_NOTSRC] = 13;
        rop_to_index[CIRRUS_ROP_NOTSRC_OR_DST] = 14;
        rop_to_index[CIRRUS_ROP_NOTSRC_AND_NOTDST] = 15;
    }

    /*
     * Chip identity and bus type are per-device state.  Do not hide them
     * behind the process-wide ROP table initialization above.
     */
    s->device_id = device_id;
    s->bustype = bustype;

    /* Register ioport 0x3b0 - 0x3df */
    memory_region_init_io(&s->cirrus_vga_io, owner, &cirrus_vga_io_ops, s,
                          "cirrus-io", 0x30);
    memory_region_set_flush_coalesced(&s->cirrus_vga_io);
    if (system_io) {
        memory_region_add_subregion(system_io, 0x3b0, &s->cirrus_vga_io);
    }

    memory_region_init(&s->low_mem_container, owner,
                       "cirrus-lowmem-container",
                       0x20000);

    memory_region_init_io(&s->low_mem, owner,
                          s->device_id == CIRRUS_ID_CLGD5446 ?
                          &cirrus_gd5446_mem_ops : &cirrus_vga_mem_ops, s,
                          "cirrus-low-memory", 0x20000);
    memory_region_add_subregion(&s->low_mem_container, 0, &s->low_mem);
    for (i = 0; i < 2; ++i) {
        static const char *names[] = { "vga.bank0", "vga.bank1" };
        MemoryRegion *bank = &s->cirrus_bank[i];
        memory_region_init_alias(bank, owner, names[i], &s->vga.vram,
                                 0, 0x8000);
        memory_region_set_enabled(bank, false);
        memory_region_add_subregion_overlap(&s->low_mem_container, i * 0x8000,
                                            bank, 1);
    }
    if (system_memory) {
        memory_region_add_subregion_overlap(system_memory, 0x000a0000,
                                            &s->low_mem_container, 1);
    }
    /*
     * A legacy MMIO write to GR2A (autostart) or GR31 can switch the
     * framebuffer from RAM to the host-source FIFO. It must execute
     * before the guest writes source data, not at the next status poll.
     * Rev A mirrors the register page through the entire 16 KiB window.
     */
    if (s->gd5446_revision == CIRRUS_GD5446_REV_A) {
        memory_region_add_coalescing(&s->low_mem, 0, 0x18000);
        memory_region_add_coalescing(&s->low_mem, 0x1c000,
                                     memory_region_size(&s->low_mem) - 0x1c000);
    } else {
        hwaddr start = 0x18000 + CIRRUS_MMIO_BLTDESTADDR + 2;
        hwaddr status = 0x18000 + CIRRUS_MMIO_BLTSTATUS;

        memory_region_add_coalescing(&s->low_mem, 0, start);
        memory_region_add_coalescing(&s->low_mem, start + 1,
                                     status - start - 1);
        memory_region_add_coalescing(&s->low_mem, status + 1,
                                     memory_region_size(&s->low_mem) -
                                     status - 1);
    }

    /* I/O handler for LFB */
    /* On the VLB interface A[21:2] selects a 4 MiB window. GD5430
     * physical VRAM is at most 2 MiB; the linear handler wraps accesses. */
    memory_region_init_io(&s->cirrus_linear_io, owner,
                          s->device_id == CIRRUS_ID_CLGD5446 ?
                          &cirrus_gd5446_linear_ops : &cirrus_linear_io_ops, s,
                          "cirrus-linear-io",
                          (bustype == CIRRUS_BUSTYPE_VLBFAST ||
                           bustype == CIRRUS_BUSTYPE_VLBSLOW ||
                           s->device_id == CIRRUS_ID_CLGD5434 ||
                           s->gd5446_revision == CIRRUS_GD5446_REV_A ||
                           s->gd5446_revision == CIRRUS_GD5446_REV_B) ?
                          4 * MiB : s->vga.vram_size_mb * MiB);
    memory_region_set_flush_coalesced(&s->cirrus_linear_io);

    /* I/O handler for LFB */
    memory_region_init_io(&s->cirrus_linear_bitblt_io, owner,
                          s->gd5446_revision == CIRRUS_GD5446_REV_B ?
                          &cirrus_gd5446b_source_ops :
                          &cirrus_linear_bitblt_io_ops, s,
                          "cirrus-bitblt-mmio",
                          0x400000);
    memory_region_set_flush_coalesced(&s->cirrus_linear_bitblt_io);

    /* I/O handler for memory-mapped I/O */
    memory_region_init_io(&s->cirrus_mmio_io, owner,
                          s->gd5446_revision == CIRRUS_GD5446_REV_B ?
                          &cirrus_gd5446b_mmio_ops : &cirrus_mmio_io_ops, s,
                          "cirrus-mmio", CIRRUS_PNPMMIO_SIZE);
    memory_region_set_flush_coalesced(&s->cirrus_mmio_io);

    /* GD5422 has 1 MiB; preserve the PCI GD5446 4 MiB limit. */
    s->real_vram_size = (s->device_id == CIRRUS_ID_CLGD5446) ?
                        4 * MiB : s->vga.vram_size_mb * MiB;

    /* XXX: s->vga.vram_size must be a power of two */
    s->cirrus_addr_mask = s->real_vram_size - 1;
    s->linear_mmio_mask = s->real_vram_size - 256;

    s->vga.get_bpp = cirrus_get_bpp;
    s->vga.get_packed_scanout = cirrus_get_packed_scanout;
    s->vga.get_mixed_rgb555 = cirrus_get_mixed_rgb555;
    if (s->device_id == CIRRUS_ID_CLGD5446) {
        s->vga.get_display_blank = cirrus_gd5446_display_blank;
    }
    s->vga.get_direct8_pixel = cirrus_get_direct8_pixel;
    s->vga.get_params = cirrus_get_params;
    s->vga.get_resolution = cirrus_get_resolution;
    s->vga.cursor_invalidate = cirrus_cursor_invalidate;
    s->vga.cursor_draw_line = cirrus_cursor_draw_line;

    s->vga.big_endian_fb = false;

    qemu_register_reset(cirrus_reset, s);
}

/***************************************
 *
 *  PCI bus support
 *
 ***************************************/

static void pci_cirrus_vga_realize(PCIDevice *dev, Error **errp)
{
    PCICirrusVGAState *d = PCI_CIRRUS_VGA(dev);
    CirrusVGAState *s = &d->cirrus_vga;
    PCIDeviceClass *pc = PCI_DEVICE_GET_CLASS(dev);
    int16_t device_id = pc->device_id;
    bool high_aperture;

    if (object_dynamic_cast(OBJECT(dev), TYPE_PCI_CIRRUS_GD5446A)) {
        s->gd5446_revision = CIRRUS_GD5446_REV_A;
    } else if (object_dynamic_cast(OBJECT(dev), TYPE_PCI_CIRRUS_GD5446B)) {
        s->gd5446_revision = CIRRUS_GD5446_REV_B;
    }

    /*
     * Follow real hardware, cirrus card emulated has 4 MB video memory.
     * Also accept 8 MB/16 MB for backward compatibility.
     */
    if (device_id == CIRRUS_ID_CLGD5434) {
        if (s->vga.vram_size_mb != 1 && s->vga.vram_size_mb != 2 &&
            s->vga.vram_size_mb != 4) {
            error_setg(errp, "GD5434 PCI supports vgamem_mb=1, 2 or 4");
            return;
        }
        if (d->precise_timing) {
            error_setg(errp, "GD5446 precise timing is not supported on GD5434");
            return;
        }
    } else if (device_id == CIRRUS_ID_CLGD5430) {
        if (s->vga.vram_size_mb != 1 && s->vga.vram_size_mb != 2) {
            error_setg(errp, "GD5430 PCI supports vgamem_mb=1 or 2 "
                       "(512 KiB is not yet implemented)");
            return;
        }
        if (d->precise_timing) {
            error_setg(errp, "GD5446 precise timing is not supported on GD5430");
            return;
        }
    } else if (s->vga.vram_size_mb != 4 && s->vga.vram_size_mb != 8 &&
               s->vga.vram_size_mb != 16) {
        error_setg(errp, "Invalid cirrus_vga ram size '%u'",
                   s->vga.vram_size_mb);
        return;
    }
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
        d->board_subsystem_id != UINT32_MAX &&
        d->board_subsystem_id > 0x00ffffff) {
        error_setg(errp, "GD5446B board-subsystem-id must fit in 24 bits "
                   "(GPIO disabled)");
        return;
    }
    if (s->strict_sr07_unchained && device_id != CIRRUS_ID_CLGD5446) {
        error_setg(errp, "strict-sr07-unchained requires a GD5446 profile");
        return;
    }
    if (s->strict_legacy_eram && device_id != CIRRUS_ID_CLGD5446) {
        error_setg(errp, "strict-legacy-eram requires a GD5446 profile");
        return;
    }
    /*
     * Explicit GD5446 revisions: compatibility backing allocations are
     * not physical DRAM. Scanout must wrap at the same boundary as CPU
     * and BitBLT access.
     */
    if (s->gd5446_revision == CIRRUS_GD5446_REV_A ||
        s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        s->vga.vbe_size = 4 * MiB;
    }
    if (s->md54_pulldown && !cirrus_gd5446_has_gr17(s)) {
        error_setg(errp, "md54-pulldown requires gd5446a-pci or gd5446b-pci");
        return;
    }
    if (s->dram_standard_ras && device_id != CIRRUS_ID_CLGD5446) {
        error_setg(errp, "dram-standard-ras requires a GD5446 profile");
        return;
    }
    if (d->vga_ddc && device_id != CIRRUS_ID_CLGD5446) {
        error_setg(errp, "vga-ddc requires a GD5446 profile");
        return;
    }
    /* setup VGA */
    if (!vga_common_init(&s->vga, OBJECT(dev), errp)) {
        return;
    }
    if (s->latch_display_start && !d->precise_timing) {
        error_setg(errp, "latch-display-start requires GD5446 precise timing");
        return;
    }
    if (d->precise_timing) {
        s->vga.retrace = cirrus_gd5446_retrace;
        s->vga.update_retrace_info = cirrus_gd5446_update_retrace_info;
    }
    /* With PCI-controlled decoding, initialize the common VGA engine
     * without installing its unconditional legacy mappings. */
    cirrus_init_common(s, OBJECT(dev), device_id, CIRRUS_BUSTYPE_PCI,
                       d->pci_legacy_decode ? NULL : pci_address_space(dev),
                       d->pci_legacy_decode ? NULL : pci_address_space_io(dev));
    if (d->pci_legacy_decode) {
        memory_region_init_alias(&d->legacy_io_lo, OBJECT(dev),
                                 "cirrus-pci-legacy-io-lo", &s->cirrus_vga_io,
                                 0, QEMU_PCI_VGA_IO_LO_SIZE);
        memory_region_init_alias(&d->legacy_io_hi, OBJECT(dev),
                                 "cirrus-pci-legacy-io-hi", &s->cirrus_vga_io,
                                 QEMU_PCI_VGA_IO_HI_BASE - QEMU_PCI_VGA_IO_LO_BASE,
                                 QEMU_PCI_VGA_IO_HI_SIZE);
        pci_register_vga(dev, &s->low_mem_container,
                         &d->legacy_io_lo, &d->legacy_io_hi);
    }
    s->vga.con = qemu_graphic_console_create(DEVICE(dev), 0, s->vga.hw_ops, &s->vga);
    /* TRM 8.3: DDC2B is available on both GD5446 revisions. */
    if (d->vga_ddc) {
        I2CBus *bus = i2c_init_bus(DEVICE(dev), "cirrus-ddc");
        I2CDDCState *ddc = I2CDDC(qdev_new(TYPE_I2CDDC));

        bitbang_i2c_init(&s->ddc, bus);
        s->ddc.current_addr = -1;
        ddc->edid_info.prefx = 800;
        ddc->edid_info.prefy = 600;
        ddc->edid_info.maxx = 1280;
        ddc->edid_info.maxy = 1024;
        ddc->edid_info.refresh_rate = 60000;
        i2c_ddc_set_input(ddc, QEMU_EDID_INPUT_VGA);
        i2c_slave_set_address(I2C_SLAVE(ddc), 0x50);
        qdev_realize_and_unref(DEVICE(ddc), BUS(bus), &error_abort);
    }

    /*
     * GD5446 TRM 7.4-7.8: revision A claims 16 MiB, revision B 32 MiB.
     * Select the CF3=1 revision A board configuration (no relocation/GPIO).
     * Revision B uses the existing MMIO BAR, with optional GPIO disabled.
     * Preserve the historical layout for the compatibility profile.
     */
    high_aperture = device_id == CIRRUS_ID_CLGD5446 &&
                    s->gd5446_revision != CIRRUS_GD5446_REV_A;

    memory_region_init(&s->pci_bar, OBJECT(dev), "cirrus-pci-bar0",
                       high_aperture ? 32 * MiB : 16 * MiB);

    memory_region_add_subregion(&s->pci_bar, 0, &s->cirrus_linear_io);
    memory_region_init_alias(&s->linear_vram_alias, OBJECT(dev),
                             "cirrus-linear-vram", &s->vga.vram, 0,
                             s->real_vram_size);
    /*
     * TRM 2.4 and 9.2.7.3: both revisions implement native, word-swapped
     * and DWORD-swapped framebuffer views. Only revision B has the
     * additional 16 MiB alternate host-source window.
     */
    if (s->gd5446_revision == CIRRUS_GD5446_REV_A ||
        s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        memory_region_init_io(&d->swapped_fb, OBJECT(dev),
                              &cirrus_swapped_fb_ops, s,
                              "cirrus-swapped-fb", 8 * MiB);
        memory_region_set_flush_coalesced(&d->swapped_fb);
        memory_region_add_subregion(&s->pci_bar, 4 * MiB, &d->swapped_fb);
    }
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        memory_region_init_io(&d->swapped_blt, OBJECT(dev),
                              &cirrus_swapped_blt_ops, s,
                              "cirrus-swapped-blt", 8 * MiB);
        memory_region_set_flush_coalesced(&d->swapped_blt);
        memory_region_add_subregion(&s->pci_bar, 20 * MiB, &d->swapped_blt);
    }
    /* The YUV planar-assist aperture is still unimplemented. */
    if (high_aperture) {
        memory_region_add_subregion(&s->pci_bar, 16 * MiB,
                                    &s->cirrus_linear_bitblt_io);
    }

    /* setup memory space */
    /* memory #0 LFB */
    /* memory #1 memory-mapped I/O */
    /* XXX: s->vga.vram_size must be a power of two */
    /* TRM 7.4: PCI10[24:1] is reserved on revision B, including bit 3. */
    pci_register_bar(&d->dev, 0,
                     (s->gd5446_revision == CIRRUS_GD5446_REV_B ||
                      device_id == CIRRUS_ID_CLGD5434) ? 0 :
                     PCI_BASE_ADDRESS_MEM_PREFETCH, &s->pci_bar);
    if (high_aperture) {
        pci_register_bar(&d->dev, 1, 0, &s->cirrus_mmio_io);
    }
    if (s->gd5446_revision == CIRRUS_GD5446_REV_A) {
        /* PCI2C is reserved on revision A, not a board identifier. */
        pci_set_word(dev->config + PCI_SUBSYSTEM_VENDOR_ID, 0);
        pci_set_word(dev->config + PCI_SUBSYSTEM_ID, 0);
    } else if (s->gd5446_revision == CIRRUS_GD5446_REV_B) {
        /* TRM 7.8: ROM bytes 7FFCh-7FFEh supply the low 24 bits.
         * GPIO is disabled, so the upper byte is zero. An explicit board
         * value represents those ROM bytes; otherwise retain compatibility. */
        d->reset_subsystem_id = d->board_subsystem_id != UINT32_MAX ?
            d->board_subsystem_id :
            pci_get_long(dev->config + PCI_SUBSYSTEM_VENDOR_ID) & 0x00ffffff;
        pci_set_long(dev->config + PCI_SUBSYSTEM_VENDOR_ID,
                     d->reset_subsystem_id);
        pci_set_word(dev->config + PCI_STATUS, PCI_STATUS_DEVSEL_MEDIUM);
    }
}

static const Property pci_vga_cirrus_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", struct PCICirrusVGAState,
                       cirrus_vga.vga.vram_size_mb, 4),
    DEFINE_PROP_BOOL("blitter", struct PCICirrusVGAState,
                     cirrus_vga.enable_blitter, true),
    /* Preserve legacy machine/firmware behavior until boot and migration
     * coverage establishes that PCI-controlled decoding is safe by default. */
    DEFINE_PROP_BOOL("pci-legacy-decode", PCICirrusVGAState,
                     pci_legacy_decode, false),
    /* Optional MISC[1] decoding; independent of PCI command routing. */
    DEFINE_PROP_BOOL("strict-legacy-eram", PCICirrusVGAState,
                     cirrus_vga.strict_legacy_eram, false),
    /* Opt in to extended unchained accesses through the legacy aperture. */
    DEFINE_PROP_BOOL("strict-sr07-unchained", PCICirrusVGAState,
                     cirrus_vga.strict_sr07_unchained, false),
    DEFINE_PROP_BOOL("precise-timing", PCICirrusVGAState,
                     precise_timing, false),
    DEFINE_PROP_BOOL("vga-ddc", PCICirrusVGAState, vga_ddc, false),
    /* Default to the existing extended-RAS/EDO board configuration. */
    DEFINE_PROP_BOOL("dram-standard-ras", PCICirrusVGAState,
                     cirrus_vga.dram_standard_ras, false),
    /* Populate the documented 6.8 kOhm MD54/CF6 pull-down resistor. */
    DEFINE_PROP_BOOL("md54-pulldown", PCICirrusVGAState,
                     cirrus_vga.md54_pulldown, false),
    DEFINE_PROP_BOOL("latch-display-start", PCICirrusVGAState,
                     cirrus_vga.latch_display_start, false),
};

static void cirrus_vga_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = pci_cirrus_vga_realize;
    k->romfile = VGABIOS_CIRRUS_FILENAME;
    k->vendor_id = PCI_VENDOR_ID_CIRRUS;
    k->device_id = CIRRUS_ID_CLGD5446;
    k->class_id = PCI_CLASS_DISPLAY_VGA;
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    dc->desc = "Generic Cirrus Logic VGA (PCI default)";
    dc->vmsd = &vmstate_pci_cirrus_vga;
    device_class_set_props(dc, pci_vga_cirrus_properties);
    dc->hotpluggable = false;
}

static const TypeInfo cirrus_vga_info = {
    .name          = TYPE_PCI_CIRRUS_VGA,
    .parent        = TYPE_PCI_DEVICE,
    .instance_size = sizeof(PCICirrusVGAState),
    .class_init    = cirrus_vga_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void cirrus_vga_explicit_pci_class_init(ObjectClass *klass,
                                               const void *data)
{
    DEVICE_CLASS(klass)->desc = "Generic Cirrus Logic PCI VGA";
}

/* Explicit PCI variant; shares the legacy default PCI implementation. */
static const TypeInfo cirrus_vga_explicit_pci_info = {
    .name = TYPE_PCI_CIRRUS_VGA_EXPLICIT,
    .parent = TYPE_PCI_CIRRUS_VGA,
    .class_init = cirrus_vga_explicit_pci_class_init,
};

static void cirrus_gd5430_pci_init(Object *obj)
{
    PCICirrusVGAState *d = PCI_CIRRUS_VGA(obj);

    d->cirrus_vga.vga.vram_size_mb = 2;
    /* Alpine TRM 4-18: PCI command controls legacy I/O and memory. */
    d->pci_legacy_decode = true;
}

static void cirrus_gd5430_pci_class_init(ObjectClass *klass, const void *data)
{
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->device_id = CIRRUS_ID_CLGD5430;
    /* Inherit SeaVGABIOS; the PCI loader patches the default ROM ID. */
    DEVICE_CLASS(klass)->desc = "Cirrus Logic CL-GD5430 PCI VGA";
}

static const TypeInfo cirrus_gd5430_pci_info = {
    .name = TYPE_PCI_CIRRUS_GD5430,
    .parent = TYPE_PCI_CIRRUS_VGA,
    .instance_init = cirrus_gd5430_pci_init,
    .class_init = cirrus_gd5430_pci_class_init,
};

static void cirrus_gd5434_pci_init(Object *obj)
{
    PCICirrusVGAState *d = PCI_CIRRUS_VGA(obj);

    d->cirrus_vga.vga.vram_size_mb = 2;
    d->pci_legacy_decode = true;
}

static void cirrus_gd5434_pci_class_init(ObjectClass *klass, const void *data)
{
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->device_id = CIRRUS_ID_CLGD5434;
    DEVICE_CLASS(klass)->desc = "Cirrus Logic CL-GD5434 PCI VGA (experimental)";
}

static const TypeInfo cirrus_gd5434_pci_info = {
    .name = TYPE_PCI_CIRRUS_GD5434,
    .parent = TYPE_PCI_CIRRUS_VGA,
    .instance_init = cirrus_gd5434_pci_init,
    .class_init = cirrus_gd5434_pci_class_init,
};

/*
 * Named hardware profiles use the GD5446 clock and retrace model by
 * default. QOM initializes class property defaults before instance_init;
 * machine compatibility properties and user overrides are applied later.
 * Revisions A and B inherit this policy, unlike the generic and GD5430
 * sibling types.
 */
static void cirrus_gd5446_pci_init(Object *obj)
{
    PCICirrusVGAState *d = PCI_CIRRUS_VGA(obj);

    d->precise_timing = true;
    d->vga_ddc = true;
}

static void cirrus_gd5446_pci_class_init(ObjectClass *klass, const void *data)
{
    DEVICE_CLASS(klass)->desc = "Cirrus Logic CL-GD5446 PCI VGA";
}

static const TypeInfo cirrus_gd5446_pci_info = {
    .name = TYPE_PCI_CIRRUS_GD5446,
    .parent = TYPE_PCI_CIRRUS_VGA,
    .instance_init = cirrus_gd5446_pci_init,
    .class_init = cirrus_gd5446_pci_class_init,
};

static void cirrus_gd5446a_pci_class_init(ObjectClass *klass, const void *data)
{
    DEVICE_CLASS(klass)->desc = "Cirrus Logic CL-GD5446 Revision A PCI VGA";
}

static const TypeInfo cirrus_gd5446a_pci_info = {
    .name = TYPE_PCI_CIRRUS_GD5446A,
    .parent = TYPE_PCI_CIRRUS_GD5446,
    .class_init = cirrus_gd5446a_pci_class_init,
};

static void cirrus_gd5446b_write_config(PCIDevice *dev, uint32_t addr,
                                       uint32_t val, int len)
{
    PCICirrusVGAState *d = PCI_CIRRUS_VGA(dev);

    pci_default_write_config(dev, addr, val, len);
    /* TRM 7.8: PCI2C is read-only unless SR17[3] is set. */
    if (d->cirrus_vga.vga.sr[0x17] & 8) {
        for (int i = 0; i < len; i++) {
            if (addr + i >= PCI_SUBSYSTEM_VENDOR_ID &&
                addr + i < PCI_SUBSYSTEM_VENDOR_ID + 4) {
                dev->config[addr + i] = val >> (i * 8);
            }
        }
    }
}

static const Property cirrus_gd5446b_properties[] = {
    DEFINE_PROP_UINT32("board-subsystem-id", PCICirrusVGAState,
                       board_subsystem_id, UINT32_MAX),
};

static void cirrus_gd5446b_pci_class_init(ObjectClass *klass, const void *data)
{
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);

    k->config_write = cirrus_gd5446b_write_config;
    dc->desc = "Cirrus Logic CL-GD5446 Revision B PCI VGA";
    device_class_set_props(dc, cirrus_gd5446b_properties);
}

static const TypeInfo cirrus_gd5446b_pci_info = {
    .name = TYPE_PCI_CIRRUS_GD5446B,
    .parent = TYPE_PCI_CIRRUS_GD5446,
    .class_init = cirrus_gd5446b_pci_class_init,
};

static void cirrus_vga_register_types(void)
{
    type_register_static(&cirrus_vga_info);
    type_register_static(&cirrus_vga_explicit_pci_info);
    type_register_static(&cirrus_gd5430_pci_info);
    type_register_static(&cirrus_gd5434_pci_info);
    type_register_static(&cirrus_gd5446_pci_info);
    type_register_static(&cirrus_gd5446a_pci_info);
    type_register_static(&cirrus_gd5446b_pci_info);
}

type_init(cirrus_vga_register_types)
