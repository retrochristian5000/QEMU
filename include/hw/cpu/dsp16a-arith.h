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

/* AUC table 2-2: CLR and SAT are active low. */
#define DSP16A_AUC_SAT_A0 (1u << 2)
#define DSP16A_AUC_SAT_A1 (1u << 3)
#define DSP16A_AUC_CLR_A0 (1u << 4)
#define DSP16A_AUC_CLR_A1 (1u << 5)
#define DSP16A_AUC_CLR_Y  (1u << 6)

static inline uint32_t dsp16a_y_write_high(uint32_t y, uint16_t word,
                                           uint8_t auc)
{
    return ((uint32_t)word << 16) |
           ((auc & DSP16A_AUC_CLR_Y) ? (y & UINT16_MAX) : 0);
}

static inline uint32_t dsp16a_y_write_low(uint32_t y, uint16_t word)
{
    return (y & UINT32_C(0xffff0000)) | word;
}

/* A high-word load sign-extends bit 31 into the four guard bits. */
static inline uint64_t dsp16a_acc_write_high(uint64_t a, uint16_t word,
                                             uint8_t auc, bool acc1)
{
    unsigned clr = acc1 ? DSP16A_AUC_CLR_A1 : DSP16A_AUC_CLR_A0;
    uint64_t high = (uint64_t)((int64_t)dsp16a_signed_word(word) * 65536);

    return (high & DSP16A_ACC_MASK) |
           ((auc & clr) ? (a & UINT16_MAX) : 0);
}

static inline uint64_t dsp16a_acc_write_low(uint64_t a, uint16_t word)
{
    return (a & (DSP16A_ACC_MASK & ~UINT64_C(0xffff))) | word;
}

/* Saturate the complete value before selecting the bus word. */
static inline uint16_t dsp16a_acc_read_word(uint64_t a, uint8_t auc,
                                           bool acc1, bool low)
{
    unsigned sat = acc1 ? DSP16A_AUC_SAT_A1 : DSP16A_AUC_SAT_A0;
    uint32_t value = dsp16a_acc_transfer(a, !(auc & sat));

    return low ? (uint16_t)value : (uint16_t)(value >> 16);
}

#endif /* HW_CPU_DSP16A_ARITH_H */
