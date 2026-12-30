/*
 * Test connector capabilities independently of motherboard topology.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/isa/isa-slot.h"

static void test_slot_widths(void)
{
    for (unsigned slot = 0; slot <= 32; slot++) {
        for (unsigned card = 0; card <= 32; card++) {
            bool expected = (slot == 8 && card == 8) ||
                            (slot == 16 && (card == 8 || card == 16));

            g_assert_cmpint(isa_slot_supports_width(slot, card), ==, expected);
        }
    }
}

static void test_slot_pins(void)
{
    /* AT PIC numbering, including original IRQ2 pin wired to IRQ9. */
    const unsigned irq8 = 0x02f8, irq16 = 0xdef8;
    const unsigned dma8 = 0x0e, dma16 = 0xef;

    for (unsigned slot = 0; slot <= 32; slot++) {
        unsigned irqs = slot == 8 ? irq8 : slot == 16 ? irq16 : 0;
        unsigned dmas = slot == 8 ? dma8 : slot == 16 ? dma16 : 0;

        for (unsigned pin = 0; pin < 32; pin++) {
            g_assert_cmpint(isa_at_slot_has_irq(slot, pin), ==,
                            !!(irqs & (1u << pin)));
            g_assert_cmpint(isa_at_slot_has_dma(slot, pin), ==,
                            !!(dmas & (1u << pin)));
        }
        g_assert_false(isa_at_slot_has_irq(slot, UINT_MAX));
        g_assert_false(isa_at_slot_has_dma(slot, UINT_MAX));
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/isa-slot/widths", test_slot_widths);
    g_test_add_func("/isa-slot/pins", test_slot_pins);
    return g_test_run();
}
