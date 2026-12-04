/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_CHAR_PC87108_BANK_H
#define HW_CHAR_PC87108_BANK_H

#include <stdint.h>

typedef struct PC87108BankState {
    uint8_t bsr;
    uint8_t lcr;
} PC87108BankState;

/* National Semiconductor PC87108A, August 1998, table 4. */
static inline int pc87108_bank_decode(uint8_t bsr)
{
    if (!(bsr & 0x80)) {
        return 0;
    }
    if (!(bsr & 0x40) || (bsr & 3)) {
        return 1;
    }
    if (bsr >= 0xe0 && bsr <= 0xf4) {
        return 2 + ((bsr - 0xe0) >> 2);
    }
    /* Reserved encoding: caller must not index the register array. */
    return -1;
}

static inline void pc87108_bank_reset(PC87108BankState *s)
{
    s->bsr = 0;
    s->lcr = 0;
}

/* Offset 3 writes BSR, and writes LCR only when BKSE is clear. */
static inline void pc87108_bank_write(PC87108BankState *s, uint8_t value)
{
    s->bsr = value;
    if (!(value & 0x80)) {
        s->lcr = value;
    }
}

#endif /* HW_CHAR_PC87108_BANK_H */
