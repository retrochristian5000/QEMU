/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include "hw/display/rendition_verite.h"

int main(void)
{
    static const uint32_t examples[] = {
        0x01234567U, 0x67452301U, 0x23016745U, 0x45670123U,
    };
    static const unsigned lanes[4][4] = {
        { 0, 1, 2, 3 },
        { 3, 2, 1, 0 },
        { 1, 0, 3, 2 },
        { 2, 3, 0, 1 },
    };

    for (unsigned reg = 0; reg < 256; reg++) {
        assert(verite_swap_word(0x01234567U, reg) == examples[reg & 3]);
        for (unsigned bit = 0; bit < 32; bit++) {
            uint32_t word = UINT32_C(1) << bit;
            unsigned dest = lanes[reg & 3][bit / 8] * 8 + bit % 8;

            assert(verite_swap_word(word, reg) == (UINT32_C(1) << dest));
            assert(verite_swap_word(verite_swap_word(word, reg), reg) == word);
        }
    }

    for (unsigned offset = 0; offset < 256; offset++) {
        int mode = verite_fifo_word_order(offset);

        assert(mode == (offset <= 12 && !(offset & 3) ?
                        (int)(offset / 4) : -1));
        if (mode >= 0) {
            assert(verite_swap_word(0x01234567U, mode) == examples[mode]);
        }
    }
    assert(verite_fifo_word_order(UINT32_MAX) == -1);
    return 0;
}
