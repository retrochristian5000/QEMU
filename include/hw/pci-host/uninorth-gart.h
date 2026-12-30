/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_PCI_HOST_UNINORTH_GART_H
#define HW_PCI_HOST_UNINORTH_GART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UNINORTH_GART_PAGE_SIZE 4096U
#define UNINORTH_GART_PAGE_MASK 0xfffff000U
#define UNINORTH_GART_SIZE_MASK 0x0000007fU
#define UNINORTH_GART_APER_MASK 0xf0000000U
#define UNINORTH_GART_PTE_VALID 1U

/* The callback accesses guest physical RAM, never an AGP or PCI aperture. */
typedef bool (*UninorthGartRAM)(void *opaque, uint32_t addr,
                                void *buf, size_t len, bool write);

static inline bool uninorth_gart_rw(uint32_t table, uint32_t aperture,
                                   bool enabled, uint64_t addr, void *buf,
                                   size_t len, bool write,
                                   UninorthGartRAM ram, void *opaque)
{
    uint32_t pages = table & UNINORTH_GART_SIZE_MASK;
    uint64_t base = aperture & UNINORTH_GART_APER_MASK;
    uint64_t span = (uint64_t)pages * 4 * 1024 * 1024;
    uint64_t table_base = table & UNINORTH_GART_PAGE_MASK;
    uint8_t *data = buf;

    if (!enabled || !pages || pages > 64 || (pages & (pages - 1)) ||
        addr < base || addr - base > span || len > span - (addr - base) ||
        table_base + (uint64_t)pages * UNINORTH_GART_PAGE_SIZE >
        (UINT64_C(1) << 32)) {
        return false;
    }

    while (len) {
        uint64_t offset = addr - base;
        uint32_t in_page = offset & (UNINORTH_GART_PAGE_SIZE - 1);
        uint32_t entry_addr = table_base + (offset >> 12) * 4;
        uint8_t entry[4];
        uint32_t pte;
        size_t chunk = UNINORTH_GART_PAGE_SIZE - in_page;

        if (chunk > len) {
            chunk = len;
        }
        if (!ram(opaque, entry_addr, entry, sizeof(entry), false)) {
            return false;
        }
        pte = (uint32_t)entry[0] | ((uint32_t)entry[1] << 8) |
              ((uint32_t)entry[2] << 16) | ((uint32_t)entry[3] << 24);
        if (!(pte & UNINORTH_GART_PTE_VALID) ||
            !ram(opaque, (pte & UNINORTH_GART_PAGE_MASK) | in_page,
                 data, chunk, write)) {
            return false;
        }
        addr += chunk;
        data += chunk;
        len -= chunk;
    }
    return true;
}

#endif
