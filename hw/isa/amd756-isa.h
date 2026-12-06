/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ISA_AMD756_ISA_H
#define HW_ISA_AMD756_ISA_H

#include <stdbool.h>
#include <stdint.h>

/* AMD 22548B/0, section 5.8 (table 8) and 5.10.6 (table 13). */
#define AMD756_ISA_CLOCK_CTRL 0x42
#define AMD756_ISA_CLOCK_ENABLE 0x08
#define AMD756_TYPE_F_CTRL 0x45
#define AMD756_TYPE_F_LINE_BUFFER 0x80

/*
 * The clock select enable is clear at reset, forcing PCLK/4
 * regardless of the selector. Table 8 applies when enabled.
 * The caller supplies board clock frequencies in Hz.
 */
static inline uint32_t amd756_isa_clock_hz(uint8_t ctrl, uint32_t pclk_hz,
                                          uint32_t osc_hz)
{
    static const uint8_t dividers[] = { 3, 2, 4, 6, 5, 10, 12 };
    unsigned int select = ctrl & 7;

    if (!(ctrl & AMD756_ISA_CLOCK_ENABLE)) {
        return pclk_hz / 4;
    }
    if (select == 7) {
        return osc_hz / 2;
    }
    return pclk_hz / dividers[select];
}

/* Channel 4 is the cascade, not a transferable DMA channel. */
static inline bool amd756_type_f_enabled(uint8_t ctrl, unsigned int channel)
{
    if (channel >= 8 || channel == 4) {
        return false;
    }
    return (ctrl & (1U << (channel - (channel > 4)))) != 0;
}

static inline bool amd756_dma_line_buffer_enabled(uint8_t ctrl)
{
    return (ctrl & AMD756_TYPE_F_LINE_BUFFER) != 0;
}

#endif /* HW_ISA_AMD756_ISA_H */
