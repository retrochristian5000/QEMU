#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test the shared VME flag policy without starting a guest."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "target/i386/tcg/vme-flags.h"

SOURCE = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#define TF_MASK 0x100u
#define IF_MASK 0x200u
#define IOPL_MASK 0x3000u
#define NT_MASK 0x4000u
#define RF_MASK 0x10000u
#define VM_MASK 0x20000u
#define VIF_MASK 0x80000u
#define VIP_MASK 0x100000u
#define CR4_VME_MASK 1u
#define CR4_PVI_MASK 2u

#include "vme-flags.h"

int main(void)
{
    for (unsigned cpl = 0; cpl < 4; cpl++) {
        for (unsigned wide = 0; wide < 2; wide++) {
            uint32_t mask = vme_system_flags_mask(cpl, wide);

            assert(mask == (cpl == 0 && wide ? VIF_MASK | VIP_MASK : 0));
            for (unsigned old = 0; old < 4; old++) {
                for (unsigned next = 0; next < 4; next++) {
                    uint32_t before = VM_MASK | IF_MASK |
                                      (old & 1 ? VIF_MASK : 0) |
                                      (old & 2 ? VIP_MASK : 0);
                    uint32_t image = (next & 1 ? VIF_MASK : 0) |
                                     (next & 2 ? VIP_MASK : 0);
                    uint32_t result = (before & ~mask) | (image & mask);

                    assert((result & (VM_MASK | IF_MASK)) == (VM_MASK | IF_MASK));
                    assert((result & (VIF_MASK | VIP_MASK)) ==
                           (mask ? image : before & (VIF_MASK | VIP_MASK)));
                }
            }
        }
    }

    for (uint32_t cr4 = 0; cr4 < 4; cr4++) {
        for (unsigned vm = 0; vm < 2; vm++) {
            for (unsigned vip = 0; vip < 2; vip++) {
                uint32_t flags = (vm ? VM_MASK : 0) |
                                 (vip ? VIP_MASK : 0);
                bool enabled = (cr4 & (vm ? 1u : 2u)) != 0;

                assert(vme_if_allowed(cr4, flags, false) == enabled);
                assert(vme_if_allowed(cr4, flags, true) ==
                       (enabled && !vip));
            }
        }
    }

    for (uint32_t cr4 = 0; cr4 < 4; cr4++) {
        assert(vme_iret_allowed(cr4, false) == !!(cr4 & CR4_VME_MASK));
        assert(!vme_iret_allowed(cr4, true));
    }

    for (unsigned vif = 0; vif < 2; vif++) {
        for (uint32_t image = 0; image <= 0xffff; image++) {
            uint32_t flags = image | (vif ? VIF_MASK : 0);
            uint32_t pushed = vme_flags_image(flags);

            assert((pushed & IOPL_MASK) == IOPL_MASK);
            assert(!!(pushed & IF_MASK) == vif);
            assert((pushed & ~(IOPL_MASK | IF_MASK)) ==
                   (image & ~(IOPL_MASK | IF_MASK)));
        }
    }

    for (unsigned vip = 0; vip < 2; vip++) {
        for (uint32_t image = 0; image <= 0xffff; image++) {
            uint32_t old = VM_MASK | IF_MASK | VIF_MASK | 0x1000u |
                           (vip ? VIP_MASK : 0);
            uint32_t value = 0xdeadbeefu;
            bool allowed = !(image & TF_MASK) &&
                           !(vip && (image & IF_MASK));

            assert(vme_flags_restore(old, image, &value) == allowed);
            if (allowed) {
                uint32_t mask = TF_MASK | NT_MASK | VIF_MASK;
                uint32_t result = (old & ~mask) | (value & mask);

                assert(!!(result & VIF_MASK) == !!(image & IF_MASK));
                assert((result & (IF_MASK | IOPL_MASK | VM_MASK |
                                  VIP_MASK)) ==
                       (old & (IF_MASK | IOPL_MASK | VM_MASK | VIP_MASK)));
            } else {
                assert(value == 0xdeadbeefu);
            }
        }
    }
    for (unsigned vector = 0; vector < 256; vector++) {
        uint32_t byte = 0x68 + (vector >> 3);
        uint32_t offset = 0xdeadbeefu;
        assert(vme_bitmap_offset(byte, 0x88, vector, &offset));
        assert(offset == byte);
        assert(!vme_bitmap_offset(byte - 1, 0x88, vector, &offset));
        assert(offset == byte);
        assert(!vme_bitmap_offset(102, 0x88, vector, &offset));
        assert(!vme_bitmap_offset(0xffff, 31, vector, &offset));
    }
    for (unsigned iopl = 0; iopl < 4; iopl++) {
        for (unsigned bits = 0; bits < 8; bits++) {
            uint32_t flags = VM_MASK | TF_MASK | RF_MASK | (iopl << 12) |
                             (bits & 1 ? IF_MASK : 0) |
                             (bits & 2 ? VIF_MASK : 0) |
                             (bits & 4 ? VIP_MASK : 0);
            uint32_t image = vme_int_flags_image(flags);
            uint32_t result = flags & ~vme_int_clear_mask(flags);

            assert((image & IOPL_MASK) == IOPL_MASK);
            assert(!!(image & IF_MASK) ==
                   !!(flags & (iopl == 3 ? IF_MASK : VIF_MASK)));
            assert(!(result & (TF_MASK | RF_MASK)));
            assert(!(result & (iopl == 3 ? IF_MASK : VIF_MASK)));
            assert((result & (iopl == 3 ? VIF_MASK : IF_MASK)) ==
                   (flags & (iopl == 3 ? VIF_MASK : IF_MASK)));
            assert((result & (VM_MASK | VIP_MASK | IOPL_MASK)) ==
                   (flags & (VM_MASK | VIP_MASK | IOPL_MASK)));
        }
    }
    return 0;
}
"""


class VMEFlagTests(unittest.TestCase):
    def test_policy(self):
        cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        self.assertIsNotNone(cc, "native C compiler required")
        with tempfile.TemporaryDirectory(prefix="qemu-vme-flags-") as work:
            source = Path(work) / "test.c"
            binary = Path(work) / "test"
            source.write_text(SOURCE, encoding="utf-8")
            subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=undefined", "-I", str(HEADER.parent),
                            str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
