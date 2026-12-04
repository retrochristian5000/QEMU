/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include "hw/display/ati_mach64.h"

int main(void)
{
    static const unsigned fields[] = { 0, 0, 3, 0, 7, 0, 9, 0, 11 };

    for (unsigned legacy = 0; legacy < 2; legacy++) {
        uint32_t base = legacy ? MACH64_VGA_BLOCK1 : MACH64_LINEAR_BLOCK1;

        for (unsigned enabled = 0; enabled < 2; enabled++) {
            for (unsigned ext = 0; ext < 2; ext++) {
                for (unsigned disabled = 0; disabled < 2; disabled++) {
                    uint32_t cntl = (ext ? MACH64_BUS_EXT_REG_EN : 0) |
                                    (disabled ? MACH64_BUS_APER_REG_DIS : 0);

                    for (uint32_t addr = base - 1; addr <= base + 0x800;
                         addr++) {
                        uint16_t offset = 0xffff;
                        int expected = -1;
                        int block;

                        if (enabled && (legacy || !disabled)) {
                            if (addr >= base + 0x400 && addr < base + 0x800) {
                                expected = 0;
                            } else if (ext && addr >= base &&
                                       addr < base + 0x400) {
                                expected = 1;
                            }
                        }

                        block = mach64_register_block(addr, legacy, enabled,
                                                      cntl, &offset);
                        assert(block == expected);
                        assert(offset == (block < 0 ? 0xffff :
                                          (addr - base) % 0x400));
                    }
                }
            }
        }
    }

    for (unsigned mib = 0; mib <= 16; mib++) {
        for (unsigned low = 0; low < 16; low++) {
            uint32_t reg = 0xa5a5a5a0U | low;
            uint32_t old = reg;
            bool valid = mib < sizeof(fields) / sizeof(fields[0]) &&
                         fields[mib] != 0;

            assert(mach64_aiw_pro_mem_size(&reg, mib) == valid);
            assert(reg == (valid ? (old & ~0xfU) | fields[mib] : old));
        }
    }
    return 0;
}
