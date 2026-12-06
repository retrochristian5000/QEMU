/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_IDE_CACHE_STATE_H
#define HW_IDE_CACHE_STATE_H

#include <stdint.h>
#include <stdbool.h>

/* ATA IDENTIFY is a byte array of little-endian 16-bit words.
 * Word 85 bit 5 is the write-cache-enabled flag, not byte 85 bit 5.
 */
static inline bool ide_identify_write_cache_enabled(const uint8_t *identify)
{
    return (identify[2 * 85] & (1u << 5)) != 0;
}

#endif
