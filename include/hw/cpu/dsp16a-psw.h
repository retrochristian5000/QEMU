/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_CPU_DSP16A_PSW_H
#define HW_CPU_DSP16A_PSW_H

#include "hw/cpu/dsp16a-arith.h"

/* WE DSP16/DSP16A manual, table 2-1 and section 3.3. */
#define DSP16A_PSW_LMI (1u << 15)
#define DSP16A_PSW_LEQ (1u << 14)
#define DSP16A_PSW_LLV (1u << 13)
#define DSP16A_PSW_LMV (1u << 12)
#define DSP16A_PSW_A1V (1u << 9)
#define DSP16A_PSW_A0V (1u << 4)
#define DSP16A_PSW_DAU_MASK 0xf000u
#define DSP16A_PSW_STATUS_MASK 0xf210u
#define DSP16A_PSW_GUARD_MASK 0x01efu

/* Guard bits reside in the accumulators, not a second copy in PSW. */
static inline uint16_t dsp16a_psw_read(uint16_t status,
                                      uint64_t a0, uint64_t a1)
{
    return (status & DSP16A_PSW_STATUS_MASK) |
           ((a0 >> 32) & 15) | (((a1 >> 32) & 15) << 5);
}

/* Reserved bits are ignored on writes and read as zero in this model. */
static inline uint16_t dsp16a_psw_write(uint16_t value,
                                       uint64_t *a0, uint64_t *a1)
{
    *a0 = (*a0 & UINT32_MAX) | ((uint64_t)(value & 15) << 32);
    *a1 = (*a1 & UINT32_MAX) | ((uint64_t)((value >> 5) & 15) << 32);
    return value & DSP16A_PSW_STATUS_MASK;
}

/*
 * exact is the signed result before 36-bit truncation. LMI, LEQ and
 * LMV describe the truncated result; LLV describes the exact result.
 * Per-accumulator overflow latches are left to instruction semantics.
 */
static inline uint16_t dsp16a_psw_dau_result(uint16_t status, int64_t exact)
{
    int64_t result = dsp16a_acc_signed((uint64_t)exact);
    uint16_t flags = 0;

    if (result < 0) {
        flags |= DSP16A_PSW_LMI;
    }
    if (result == 0) {
        flags |= DSP16A_PSW_LEQ;
    }
    if (exact != result) {
        flags |= DSP16A_PSW_LLV;
    }
    if (result < INT32_MIN || result > INT32_MAX) {
        flags |= DSP16A_PSW_LMV;
    }
    return (status & (DSP16A_PSW_A0V | DSP16A_PSW_A1V)) | flags;
}

/* Both signed 36-bit operands fit safely in an int64_t sum/difference. */
static inline uint64_t dsp16a_psw_addsub(uint64_t a, uint64_t b,
                                         bool subtract, uint16_t *status)
{
    int64_t lhs = dsp16a_acc_signed(a);
    int64_t rhs = dsp16a_acc_signed(b);
    int64_t exact = subtract ? lhs - rhs : lhs + rhs;

    *status = dsp16a_psw_dau_result(*status, exact);
    return (uint64_t)exact & DSP16A_ACC_MASK;
}

#endif /* HW_CPU_DSP16A_PSW_H */
