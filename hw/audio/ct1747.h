/* CT1747-style YMF262 host interface, without synthesis.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_AUDIO_CT1747_H
#define HW_AUDIO_CT1747_H
#include <stdint.h>
#include <stdbool.h>

typedef struct CT1747 {
    uint16_t address;
    bool opl3;
    uint8_t preset[2];
    uint8_t control;
    uint8_t flags;
    uint64_t deadline[2];
} CT1747;

void ct1747_reset(CT1747 *s);
uint8_t ct1747_read(CT1747 *s, unsigned int port, uint64_t now);
void ct1747_write(CT1747 *s, unsigned int port, uint8_t value, uint64_t now);
#endif
