/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QEMU_KEYMAP_POLICY_H
#define QEMU_KEYMAP_POLICY_H

/* QEMU key numbers encode the E0 prefix in bit 7; bits above the
 * low byte encode synthetic modifiers, not physical keys.
 */
static inline unsigned int keymap_physical_code(unsigned int code)
{
    return code & 0xff;
}

/* Only keys whose meanings change with Num Lock belong to this group.
 * KP_Subtract (4a) and KP_Add (4e) are independent of Num Lock.
 * Preserve the extended-key bit: dedicated arrows are not keypad keys.
 */
static inline int keymap_numlock_sensitive(unsigned int code)
{
    return (code >= 0x47 && code <= 0x49)
        || (code >= 0x4b && code <= 0x4d)
        || (code >= 0x4f && code <= 0x53);
}

#endif
