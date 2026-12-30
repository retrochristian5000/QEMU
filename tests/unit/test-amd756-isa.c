/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include "hw/isa/amd756-isa.h"

int main(void)
{
    static const uint32_t clocks[] = {
        11000000, 16500000, 8250000, 5500000,
        6600000, 3300000, 2750000, 7159090,
    };
    static const unsigned int masks[] = {
        1, 2, 4, 8, 0, 16, 32, 64,
    };

    for (unsigned int ctrl = 0; ctrl < 256; ctrl++) {
        assert(amd756_isa_clock_hz(ctrl, 33000000, 14318180) ==
               ((ctrl & 8) ? clocks[ctrl & 7] : 8250000));
        for (unsigned int channel = 0; channel < 8; channel++) {
            assert(amd756_type_f_enabled(ctrl, channel) ==
                   ((ctrl & masks[channel]) != 0));
        }
        assert(!amd756_type_f_enabled(ctrl, 8));
        assert(!amd756_type_f_enabled(ctrl, UINT32_MAX));
        assert(amd756_dma_line_buffer_enabled(ctrl) == ((ctrl & 128) != 0));
    }
    return 0;
}
