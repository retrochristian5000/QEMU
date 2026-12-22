/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UI_POSTCODE_H
#define UI_POSTCODE_H

#define POSTCODE_AVAILABLE (1U << 16)
#define POSTCODE_VALID (1U << 17)
#define POSTCODE_PREVIOUS_VALID (1U << 18)

/* Low byte: latest code; next byte: previous code; flags above. */
void qemu_postcode_enable(void);
void qemu_postcode_record(uint8_t code);
/* Restore an already enabled inspector from an explicit ISA latch. */
void qemu_postcode_restore(uint8_t code, uint8_t previous, uint64_t count);
uint32_t qemu_postcode_snapshot(void);

#endif
