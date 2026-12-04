/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_CPU_DSP16A_ARITH_H
#define HW_CPU_DSP16A_ARITH_H

#include <stdbool.h>
#include <stdint.h>

#define DSP16A_ACC_SIGN (UINT64_C(1) << 35)
#define DSP16A_ACC_MASK ((UINT64_C(1) << 36) - 1)

/* WE DSP16/DSP16A information manual, section 2.5.1. */
static inline int64_t dsp16a_acc_signed(uint64_t bits)
{
    bits &= DSP16A_ACC_MASK;
    return (int64_t)(bits ^ DSP16A_ACC_SIGN) - (int64_t)DSP16A_ACC_SIGN;
}

static inline int32_t dsp16a_signed_word(uint16_t bits)
{
    return (int32_t)(bits ^ 0x8000) - 0x8000;
}

/* Multiply x by y[31:16], not by the full y register. */
static inline int32_t dsp16a_product(uint16_t x, uint32_t y)
{
    return dsp16a_signed_word(x) * dsp16a_signed_word(y >> 16);
}

/* AUC[1:0] aligns P for the ALU; encoding 3 is reserved. */
static inline bool dsp16a_align_product(int32_t p, unsigned align,
                                        int64_t *operand)
{
    switch (align) {
    case 0:
        *operand = p;
        return true;
    case 1:
        /* Arithmetic shift right by two without signed-shift assumptions. */
        *operand = p >= 0 ? p / 4 : ((int64_t)p - 3) / 4;
        return true;
    case 2:
        *operand = (int64_t)p * 4;
        return true;
    default:
        return false;
    }
}

/* Raw accumulator arithmetic; instruction-level PSW flags are separate. */
static inline uint64_t dsp16a_acc_add(uint64_t a, int64_t operand)
{
    return (a + (uint64_t)operand) & DSP16A_ACC_MASK;
}

/*
 * SAT controls transfers out of the accumulator, not every ALU operation.
 * The caller supplies the effective SAT enable for the selected accumulator.
 */
static inline uint32_t dsp16a_acc_transfer(uint64_t a, bool saturate)
{
    int64_t value = dsp16a_acc_signed(a);

    if (saturate) {
        if (value > INT32_MAX) {
            return INT32_MAX;
        }
        if (value < INT32_MIN) {
            return UINT32_C(0x80000000);
        }
    }
    return (uint32_t)value;
}

#endif /* HW_CPU_DSP16A_ARITH_H */
