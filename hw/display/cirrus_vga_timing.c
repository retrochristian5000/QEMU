/*
 * Cirrus Logic CL-GD5446 display clock and retrace timing.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "cirrus_vga_internal.h"

#define CIRRUS_REFCLK_HZ 14318180U
#define CIRRUS_MAX_VCLK_HZ 135000000U

/*
 * GD5446 TRM sections 4.5, 8.5, 8.17 and 9.9.
 * The programmable clock uses a seven-bit numerator, seven-bit
 * denominator and a divide-by-two post-scalar. The default frequencies
 * also provide a deterministic fallback while the PLL is unprogrammed.
 */
static uint32_t cirrus_gd5446_vclk(const VGACommonState *vga)
{
    static const uint32_t defaults[] = {
        25180000, 28325000, 41165000, 36082000
    };
    unsigned sel = (vga->msr >> 2) & 3;
    unsigned n = vga->sr[0x0b + sel] & 0x7f;
    unsigned d = (vga->sr[0x1b + sel] >> 1) & 0x7f;
    unsigned post = 1 + (vga->sr[0x1b + sel] & 1);
    uint64_t hz;

    /* TRM 8.18 and 9.9.1.1: SR1F[6] overrides MISC[3:2].
     * The MCLK post-scalar comes from SR1E[0], not the selected PLL.
     */
    if (vga->sr[0x1f] & 0x40) {
        unsigned m = vga->sr[0x1f] & 0x3f;
        unsigned mpost = 1 + (vga->sr[0x1e] & 1);

        /* Keep the deterministic fallback for unprogrammed clocks. */
        return m ? (uint64_t)CIRRUS_REFCLK_HZ * m / (8 * mpost) :
                   defaults[sel];
    }

    if (!n || !d) {
        return defaults[sel];
    }
    hz = (uint64_t)CIRRUS_REFCLK_HZ * n / (d * post);
    return hz > CIRRUS_MAX_VCLK_HZ ? defaults[sel] : hz;
}

/* End registers contain the low bits of a counter, not a duration. */
static unsigned counter_end(unsigned start, unsigned end, unsigned mask)
{
    unsigned delta = (end - start) & mask;

    return start + (delta ? delta : mask + 1);
}

void cirrus_gd5446_update_retrace_info(VGACommonState *vga)
{
    CirrusVGAState *s = container_of(vga, CirrusVGAState, vga);
    CirrusDisplayTiming *t = &s->display_timing;
    const uint8_t *cr = vga->cr;
    unsigned dots = (vga->sr[1] & 1) ? 8 : 9;
    unsigned divider = (vga->sr[1] & 8) ? 2 : 1;
    CirrusDisplayTiming old = *t;
    unsigned hblank_end = (cr[3] & 31) | ((cr[5] & 0x80) >> 2);
    unsigned vblank_end = cr[0x16];
    unsigned hblank_mask = 63;
    unsigned vblank_mask = 255;

    /* TRM table 4-2, section 8.32: CR1B[7] or CR1B[5]
     * enables the two extra bits of each blank-end comparator. */
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
        (cr[0x1b] & 0xa0)) {
        hblank_end |= (cr[0x1a] & 0x30) << 2;
        vblank_end |= (cr[0x1a] & 0xc0) << 2;
        hblank_mask = 255;
        vblank_mask = 1023;
    }

    cirrus_gd5446_sync_display_start(s);

    /* TRM 8.37: double-clock indexed mode clocks the CRTC at VCLK/2. */
    if (cirrus_gd5446_double_clock_palette(s)) {
        divider *= 2;
    }
    /* TRM 4.16: SR1, not MISC[0], selects the character width. */
    t->character_hz = cirrus_gd5446_vclk(vga) / (dots * divider);
    t->htotal = cr[0] + 5;
    /* TRM 4.44: CR17[2] divides only the vertical counter clock. */
    t->vertical_divider = s->gd5446_revision == CIRRUS_GD5446_REV_B &&
                          (cr[0x17] & 4) ? 2 : 1;
    t->vtotal = (cr[6] | ((cr[7] & 1) << 8) |
                 ((cr[7] & 0x20) << 4)) + 2;

    t->vsync_start = cr[0x10] | ((cr[7] & 4) << 6) |
                     ((cr[7] & 0x80) << 2);
    t->vsync_end = counter_end(t->vsync_start, cr[0x11] & 15, 15);

    t->hblank_start = cr[2];
    t->hblank_end = counter_end(t->hblank_start, hblank_end, hblank_mask);
    t->vblank_start = cr[0x15] | ((cr[7] & 8) << 5) |
                      ((cr[9] & 0x20) << 4);
    t->vblank_end = counter_end(t->vblank_start, vblank_end, vblank_mask);

    if (s->display_start_deadline &&
        (old.character_hz != t->character_hz || old.htotal != t->htotal ||
         old.vtotal != t->vtotal || old.vsync_start != t->vsync_start ||
         old.vertical_divider != t->vertical_divider)) {
        cirrus_gd5446_queue_display_start(s, s->pending_display_start);
    }
}

/*
 * IBM VGA/XGA Technical Reference (May 1992), p. 2-67: the CRTC
 * samples the display start on the rising vertical retrace edge.
 * No periodic timer is needed: synchronize before register changes
 * and scanout. Use the same virtual clock as Input Status 1.
 */
void cirrus_gd5446_sync_display_start(CirrusVGAState *s)
{
    if (s->display_start_deadline &&
        qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >= s->display_start_deadline) {
        s->active_display_start = s->pending_display_start;
        s->display_start_deadline = 0;
    }
}

void cirrus_gd5446_queue_display_start(CirrusVGAState *s, uint32_t address)
{
    const CirrusDisplayTiming *t = &s->display_timing;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t frame = (uint64_t)t->htotal * t->vtotal * t->vertical_divider;
    uint64_t edge = (uint64_t)t->htotal * t->vsync_start * t->vertical_divider;
    uint64_t phase, delta, fraction, delay;

    if (address == s->active_display_start) {
        s->display_start_deadline = 0;
        return;
    }
    if (!t->character_hz || !frame || edge >= frame || now < 0) {
        s->active_display_start = address;
        s->display_start_deadline = 0;
        return;
    }

    phase = muldiv64(now, t->character_hz, NANOSECONDS_PER_SECOND) % frame;
    delta = edge > phase ? edge - phase : frame - phase + edge;
    fraction = ((uint64_t)(now % NANOSECONDS_PER_SECOND) *
                t->character_hz) % NANOSECONDS_PER_SECOND;
    delay = (delta * NANOSECONDS_PER_SECOND - fraction +
             t->character_hz - 1) / t->character_hz;
    s->pending_display_start = address;
    s->display_start_deadline = delay > (uint64_t)(INT64_MAX - now) ?
                                INT64_MAX : now + (int64_t)delay;
}

/* Derive both the status port and GR16/17 from the same virtual clock. */
static uint64_t cirrus_gd5446_frame_character(const CirrusDisplayTiming *t)
{
    if (!t->character_hz || !t->htotal || !t->vtotal ||
        !t->vertical_divider) {
        return 0;
    }

    return muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                    t->character_hz, NANOSECONDS_PER_SECOND) %
           ((uint64_t)t->htotal * t->vtotal * t->vertical_divider);
}

unsigned cirrus_gd5446_display_line(const CirrusVGAState *s)
{
    const CirrusDisplayTiming *t = &s->display_timing;

    if (!t->htotal || !t->vertical_divider) {
        return 0;
    }
    return (cirrus_gd5446_frame_character(t) / t->htotal /
            t->vertical_divider) & 0x3ff;
}

uint8_t cirrus_gd5446_retrace(VGACommonState *vga)
{
    CirrusVGAState *s = container_of(vga, CirrusVGAState, vga);
    const CirrusDisplayTiming *t = &s->display_timing;
    uint8_t val = vga->st01 & ~(ST01_V_RETRACE | ST01_DISP_ENABLE);
    uint64_t character;
    unsigned line, column;

    /* Static clock mode does not advance guest-visible retrace.
     * The exact stopped counter phase is not modeled. */
    if (s->gd5446_revision == CIRRUS_GD5446_REV_B &&
        (vga->gr[0x0e] & 8)) {
        return val | ST01_DISP_ENABLE;
    }
    if (!t->character_hz || !t->htotal || !t->vtotal ||
        !t->vertical_divider) {
        return val;
    }

    /* Virtual time, no host sleeps or per-scanline timer callbacks. */
    character = cirrus_gd5446_frame_character(t);
    line = character / t->htotal / t->vertical_divider;
    column = character % t->htotal;

    if (line >= t->vsync_start && line < t->vsync_end) {
        val |= ST01_V_RETRACE;
    }
    if ((vga->sr[1] & 0x20) ||
        (line >= t->vblank_start && line < t->vblank_end) ||
        (column >= t->hblank_start && column < t->hblank_end)) {
        val |= ST01_DISP_ENABLE;
    }
    return val;
}
