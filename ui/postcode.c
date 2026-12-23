/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/atomic.h"
#include "system/reset.h"
#include "ui/postcode.h"

/* Host-only observation state. Readers never need the BQL. */
static uint32_t snapshot;

static void postcode_reset(void *opaque)
{
    qatomic_set(&snapshot, POSTCODE_AVAILABLE);
}

void qemu_postcode_enable(void)
{
    /* Board/device initialization runs under the BQL. */
    if (!(qatomic_read(&snapshot) & POSTCODE_AVAILABLE)) {
        postcode_reset(NULL);
        qemu_register_reset(postcode_reset, NULL);
    }
}

void qemu_postcode_record(uint8_t code)
{
    uint32_t old, next;

    do {
        old = qatomic_read(&snapshot);
        if (!(old & POSTCODE_AVAILABLE)) {
            return;
        }
        next = POSTCODE_AVAILABLE | POSTCODE_VALID | code;
        if (old & POSTCODE_VALID) {
            next |= POSTCODE_PREVIOUS_VALID | ((old & 0xff) << 8);
        }
        /*
         * Linux inb_p/outb_p and early boot use port 80h for I/O
         * delays. Once both display bytes match, a repeated write
         * cannot change the inspector. The ISA latch still counts
         * every write and emits its trace event independently.
         */
        if (next == old) {
            return;
        }
    } while (qatomic_cmpxchg(&snapshot, old, next) != old);
}

/*
 * The ISA card owns the migrated latch. Publish it as one atomic snapshot
 * so the host inspector never displays a mix of saved and old codes.
 * A count of zero is distinct from a real write of FFh.
 */
void qemu_postcode_restore(uint8_t code, uint8_t previous, uint64_t count)
{
    uint32_t state = POSTCODE_AVAILABLE;

    if (count) {
        state |= POSTCODE_VALID | code;
    }
    if (count > 1) {
        state |= POSTCODE_PREVIOUS_VALID | ((uint32_t)previous << 8);
    }
    qatomic_set(&snapshot, state);
}

uint32_t qemu_postcode_snapshot(void)
{
    return qatomic_read(&snapshot);
}
