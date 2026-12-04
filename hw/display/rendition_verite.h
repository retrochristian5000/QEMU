/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_DISPLAY_RENDITION_VERITE_H
#define HW_DISPLAY_RENDITION_VERITE_H

#include <stdint.h>

/*
 * The historical rendition XFree86 driver documents four PCI memory
 * byte-order modes in MEMENDIAN[1:0], and matching input FIFO ports.
 * Work on a logical 32-bit word, independent of host byte ordering.
 * This helper does not specify subword PCI transaction lane semantics.
 */
typedef enum VeriteByteOrder {
    VERITE_SWAP_NONE = 0,
    VERITE_SWAP_REVERSE = 1,
    VERITE_SWAP_WITHIN_HALF = 2,
    VERITE_SWAP_HALFWORDS = 3,
} VeriteByteOrder;

static inline uint32_t verite_swap_word(uint32_t value, uint8_t memendian)
{
    unsigned mode = memendian & 3;

    if (mode == VERITE_SWAP_REVERSE || mode == VERITE_SWAP_WITHIN_HALF) {
        value = ((value & 0x00ff00ffU) << 8) |
                ((value & 0xff00ff00U) >> 8);
    }
    if (mode == VERITE_SWAP_REVERSE || mode == VERITE_SWAP_HALFWORDS) {
        value = (value << 16) | (value >> 16);
    }
    return value;
}

/* Decode only the four documented aligned FIFO word ports. */
static inline int verite_fifo_word_order(uint32_t offset)
{
    if (offset > 0x0c || (offset & 3)) {
        return -1;
    }
    return offset >> 2;
}

#endif /* HW_DISPLAY_RENDITION_VERITE_H */
