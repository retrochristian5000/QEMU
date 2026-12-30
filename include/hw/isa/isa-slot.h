/*
 * PC/AT expansion connector capabilities, not motherboard resource counts.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ISA_SLOT_H
#define HW_ISA_SLOT_H

#include <stdbool.h>

#define ISA_SLOT_WIDTH_8  8
#define ISA_SLOT_WIDTH_16 16

static inline bool isa_slot_supports_width(unsigned slot, unsigned card)
{
    return (slot == ISA_SLOT_WIDTH_8 || slot == ISA_SLOT_WIDTH_16) &&
           (card == ISA_SLOT_WIDTH_8 || card == ISA_SLOT_WIDTH_16) &&
           slot >= card;
}

/* AT wiring: the original IRQ2 connector pin is routed to IRQ9. */
static inline bool isa_at_slot_has_irq(unsigned slot, unsigned irq)
{
    if (!isa_slot_supports_width(slot, ISA_SLOT_WIDTH_8)) {
        return false;
    }
    if ((irq >= 3 && irq <= 7) || irq == 9) {
        return true;
    }
    return slot == ISA_SLOT_WIDTH_16 &&
           (irq == 10 || irq == 11 || irq == 12 || irq == 14 || irq == 15);
}

/* Channel 0 and word DMA require the extension; channel 4 is cascade. */
static inline bool isa_at_slot_has_dma(unsigned slot, unsigned chan)
{
    if (!isa_slot_supports_width(slot, ISA_SLOT_WIDTH_8)) {
        return false;
    }
    return (chan >= 1 && chan <= 3) ||
           (slot == ISA_SLOT_WIDTH_16 &&
            (chan == 0 || (chan >= 5 && chan <= 7)));
}

#endif
