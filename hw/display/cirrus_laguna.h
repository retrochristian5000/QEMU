/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_DISPLAY_CIRRUS_LAGUNA_H
#define HW_DISPLAY_CIRRUS_LAGUNA_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Laguna SR14[2:0] reports installed RDRAM in 1 MiB increments.
 * The interpretation is corroborated by the Linux cirrusfb driver.
 * Do not use the Alpine SR0F DRAM-width/bank-switching probe.
 */
static inline unsigned cirrus_laguna_rdram_mib(uint8_t sr14)
{
    return (sr14 & 7) + 1;
}

/* Construct the size field without changing the other configuration bits. */
static inline bool cirrus_laguna_set_rdram_mib(uint8_t *sr14, unsigned mib)
{
    if (mib < 1 || mib > 8) {
        return false;
    }
    *sr14 = (*sr14 & 0xf8) | (mib - 1);
    return true;
}

/*
 * VCLK3 register order differs from Alpine: SR0E holds the encoded
 * denominator/post-divider and SR1E holds the numerator.
 * Keep the raw fields here; clock limits and lock behavior are separate.
 */
typedef struct CirrusLagunaVCLK3 {
    uint8_t numerator;
    uint8_t denominator_post;
} CirrusLagunaVCLK3;

static inline CirrusLagunaVCLK3 cirrus_laguna_vclk3(uint8_t sr0e,
                                                   uint8_t sr1e)
{
    return (CirrusLagunaVCLK3) {
        .numerator = sr1e,
        .denominator_post = sr0e,
    };
}

#endif /* HW_DISPLAY_CIRRUS_LAGUNA_H */
