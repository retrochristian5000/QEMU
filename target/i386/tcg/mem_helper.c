/*
 *  x86 memory access helpers
 *
 *  Copyright (c) 2003 Fabrice Bellard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/helper-proto.h"
#include "accel/tcg/cpu-ldst.h"
#include "qemu/int128.h"
#include "qemu/log.h"
#include "qemu/atomic128.h"
#include "tcg/tcg.h"
#include "helper-tcg.h"

/*
 * In real mode, the complete bounds pair must fit in the selected
 * segment before either memory read. The translator has already
 * truncated the effective offset and added the cached segment base.
 * Undo that addition modulo 2^32, before any A20 physical masking.
 * Preserve cached large limits (unreal mode). Protected-mode segment
 * validation is outside the scope of this check.
 */
static void bound_check_real_segment(CPUX86State *env, target_ulong addr,
                                     int seg, unsigned int bytes,
                                     uintptr_t ra)
{
    if (!(env->cr[0] & CR0_PE_MASK)) {
        uint32_t offset = (uint32_t)addr - (uint32_t)env->segs[seg].base;
        uint32_t limit = env->segs[seg].limit;

        if (offset > limit || bytes - 1 > limit - offset) {
            raise_exception_err_ra(env, seg == R_SS ? EXCP0C_STACK :
                                   EXCP0D_GPF, 0, ra);
        }
    }
}

void helper_boundw(CPUX86State *env, target_ulong a0, int v, int seg)
{
    int low, high;

    bound_check_real_segment(env, a0, seg, 4, GETPC());
    low = cpu_ldsw_le_data_ra(env, a0, GETPC());
    high = cpu_ldsw_le_data_ra(env, a0 + 2, GETPC());
    v = (int16_t)v;
    if (v < low || v > high) {
        if (!(env->cr[0] & CR0_PE_MASK)) {
            qemu_log_warn_once(CPU_LOG_INT,
                               "x86 real-mode BOUND16: addr=" TARGET_FMT_lx
                               " index=%d low=%d high=%d\n", a0, v, low, high);
        }
        if (env->hflags & HF_MPX_EN_MASK) {
            env->bndcs_regs.sts = 0;
        }
        raise_exception_ra(env, EXCP05_BOUND, GETPC());
    }
}

void helper_boundl(CPUX86State *env, target_ulong a0, int v, int seg)
{
    int low, high;

    bound_check_real_segment(env, a0, seg, 8, GETPC());
    low = cpu_ldl_le_data_ra(env, a0, GETPC());
    high = cpu_ldl_le_data_ra(env, a0 + 4, GETPC());
    if (v < low || v > high) {
        if (!(env->cr[0] & CR0_PE_MASK)) {
            qemu_log_warn_once(CPU_LOG_INT,
                               "x86 real-mode BOUND32: addr=" TARGET_FMT_lx
                               " index=%d low=%d high=%d\n", a0, v, low, high);
        }
        if (env->hflags & HF_MPX_EN_MASK) {
            env->bndcs_regs.sts = 0;
        }
        raise_exception_ra(env, EXCP05_BOUND, GETPC());
    }
}
