/*
 * Virtual-8086 and protected-mode virtual interrupt flag policy.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef X86_TCG_VME_FLAGS_H
#define X86_TCG_VME_FLAGS_H

/* Only privileged, wide system restores may load VIF and VIP. */
static inline uint32_t vme_system_flags_mask(unsigned cpl, bool wide)
{
    return cpl == 0 && wide ? VIF_MASK | VIP_MASK : 0;
}

/* Caller has already checked CPL > IOPL and CPL == 3. */
static inline bool vme_if_allowed(uint32_t cr4, uint32_t flags,
                                  bool set)
{
    uint32_t required = (flags & VM_MASK) ? CR4_VME_MASK : CR4_PVI_MASK;

    return (cr4 & required) && (!set || !(flags & VIP_MASK));
}

/*
 * Intel SDM Vol. 3A, System Flags and Fields (VIF/VIP), and Vol. 3B,
 * Protected-Mode Virtual Interrupts: virtual interrupt recognition
 * requires IOPL < 3. The caller checks CPL and protected mode.
 * This is not a physical interrupt and is independent of IF.
 */
static inline bool vme_pending_fault(uint32_t cr4, uint32_t flags)
{
    uint32_t required = (flags & VM_MASK) ? CR4_VME_MASK : CR4_PVI_MASK;

    return (cr4 & required) && (flags & IOPL_MASK) != IOPL_MASK &&
           (flags & (VIP_MASK | VIF_MASK)) == (VIP_MASK | VIF_MASK);
}

/* Restricted VM86 IRET is available only with VME and a word frame. */
static inline bool vme_iret_allowed(uint32_t cr4, bool wide)
{
    return (cr4 & CR4_VME_MASK) && !wide;
}

static inline uint32_t vme_flags_image(uint32_t flags)
{
    return ((flags & ~IF_MASK) | IOPL_MASK |
            ((flags & VIF_MASK) ? IF_MASK : 0)) & 0xffff;
}

static inline bool vme_flags_restore(uint32_t flags, uint32_t image,
                                     uint32_t *value)
{
    if ((image & TF_MASK) || ((flags & VIP_MASK) && (image & IF_MASK))) {
        return false;
    }
    *value = (image & 0xffff) | ((image & IF_MASK) ? VIF_MASK : 0);
    return true;
}

/* The interrupt redirection bitmap immediately precedes the I/O map. */
static inline bool vme_bitmap_offset(uint32_t limit, uint16_t io_base,
                                     uint8_t vector, uint32_t *offset)
{
    uint32_t byte = vector >> 3;

    if (io_base < 32 || limit < 103 || io_base - 32u + byte > limit) {
        return false;
    }
    *offset = io_base - 32u + byte;
    return true;
}

static inline uint32_t vme_int_clear_mask(uint32_t flags)
{
    return TF_MASK | RF_MASK |
           ((flags & IOPL_MASK) == IOPL_MASK ? IF_MASK : VIF_MASK);
}

static inline uint16_t vme_int_flags_image(uint32_t flags)
{
    return (flags & IOPL_MASK) == IOPL_MASK ? flags : vme_flags_image(flags);
}

#endif
