/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_DISPLAY_ATI_MACH64_H
#define HW_DISPLAY_ATI_MACH64_H

#include <stdbool.h>
#include <stdint.h>

#define MACH64_BUS_EXT_REG_EN (1U << 27)
#define MACH64_BUS_APER_REG_DIS (1U << 4)
#define MACH64_REG_BLOCK_SIZE 0x400U
#define MACH64_LINEAR_BLOCK0 0x7ffc00U
#define MACH64_LINEAR_BLOCK1 0x7ff800U
#define MACH64_VGA_BLOCK0 0xbfc00U
#define MACH64_VGA_BLOCK1 0xbf800U

/*
 * Decode register bytes only, not framebuffer accesses. For the linear
 * aperture addr is BAR-relative; for the small aperture it is physical.
 * The caller is responsible for PCI decode, CONFIG_CNTL and endianness.
 * A negative result leaves routing to the caller (not necessarily RAM).
 * Block 1 has a separate enable, and is not accessible through block I/O.
 */
static inline int mach64_register_block(uint32_t addr, bool legacy,
                                        bool aperture_enabled,
                                        uint32_t bus_cntl, uint16_t *offset)
{
    uint32_t base = legacy ? MACH64_VGA_BLOCK1 : MACH64_LINEAR_BLOCK1;
    uint32_t delta;

    if (!aperture_enabled ||
        (!legacy && (bus_cntl & MACH64_BUS_APER_REG_DIS)) || addr < base) {
        return -1;
    }

    delta = addr - base;
    if (delta >= 2 * MACH64_REG_BLOCK_SIZE ||
        (delta < MACH64_REG_BLOCK_SIZE &&
         !(bus_cntl & MACH64_BUS_EXT_REG_EN))) {
        return -1;
    }

    *offset = delta & (MACH64_REG_BLOCK_SIZE - 1);
    return delta < MACH64_REG_BLOCK_SIZE ? 1 : 0;
}

/*
 * Canonical GTB/GT PRO MEM_CNTL size encodings for the documented
 * All-in-Wonder PRO 2/4/6/8 MiB configurations. Other Mach64 variants
 * and the special GI size probe need separate policy.
 */
static inline bool mach64_aiw_pro_mem_size(uint32_t *mem_cntl, unsigned mib)
{
    uint32_t field;

    switch (mib) {
    case 2:
        field = 3;
        break;
    case 4:
        field = 7;
        break;
    case 6:
        field = 9;
        break;
    case 8:
        field = 11;
        break;
    default:
        return false;
    }

    *mem_cntl = (*mem_cntl & ~0xfU) | field;
    return true;
}

#endif /* HW_DISPLAY_ATI_MACH64_H */
