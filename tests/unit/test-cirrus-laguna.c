/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "hw/display/cirrus_laguna.h"

int main(void)
{
    for (unsigned raw = 0; raw < 256; raw++) {
        assert(cirrus_laguna_rdram_mib(raw) == raw % 8 + 1);
        for (unsigned mib = 0; mib <= 9; mib++) {
            uint8_t reg = raw;
            bool valid = mib >= 1 && mib <= 8;

            assert(cirrus_laguna_set_rdram_mib(&reg, mib) == valid);
            assert((reg & 0xf8) == (raw & 0xf8));
            if (valid) {
                assert(cirrus_laguna_rdram_mib(reg) == mib);
            } else {
                assert(reg == raw);
            }
        }
    }

    for (unsigned a = 0; a < 256; a++) {
        for (unsigned b = 0; b < 256; b++) {
            CirrusLagunaVCLK3 clock = cirrus_laguna_vclk3(a, b);

            assert(clock.numerator == b);
            assert(clock.denominator_post == a);
        }
    }
    puts("Laguna RDRAM field and VCLK3 register order: PASS");
    return 0;
}
