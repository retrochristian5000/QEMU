/* CT1747-style YMF262 host interface, without synthesis.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "ct1747.h"

/* Nominal 80 and 320 microsecond counter increments. */
static uint64_t period(const CT1747 *s, unsigned int timer)
{
    return (256 - s->preset[timer]) * (timer ? 320000ULL : 80000ULL);
}

static void update(CT1747 *s, uint64_t now)
{
    for (unsigned int i = 0; i < 2; i++) {
        uint8_t flag = 0x40 >> i;

        if ((s->control & (1U << i)) && now >= s->deadline[i]) {
            uint64_t step = period(s, i);

            if (!(s->control & flag)) {
                s->flags |= flag;
            }
            /* Preserve periodic phase without iterating missed periods. */
            s->deadline[i] = now + step - (now - s->deadline[i]) % step;
        }
    }
}

void ct1747_reset(CT1747 *s)
{
    *s = (CT1747) { 0 };
}

uint8_t ct1747_read(CT1747 *s, unsigned int port, uint64_t now)
{
    update(s, now);
    return port & 1 ? 0 : s->flags | (s->flags ? 0x80 : 0);
}

void ct1747_write(CT1747 *s, unsigned int port, uint8_t value, uint64_t now)
{
    update(s, now);
    if (!(port & 1)) {
        s->address = value;
        if ((port & 2) && (s->opl3 || value == 5)) {
            s->address |= 0x100;
        }
        return;
    }

    switch (s->address) {
    case 2:
    case 3:
        s->preset[s->address - 2] = value;
        break;
    case 4:
        if (value & 0x80) {
            s->flags = 0;
            break;
        }
        for (unsigned int i = 0; i < 2; i++) {
            if ((value & (1U << i)) && !(s->control & (1U << i))) {
                s->deadline[i] = now + period(s, i);
            }
        }
        s->control = value & 0x63;
        s->flags &= ~s->control;
        break;
    case 0x105:
        s->opl3 = value & 1;
        break;
    default:
        /* No synthesis registers in the probe-only front end. */
        break;
    }
}
