/*
 * QEMU i440FX North Bridge Emulation
 *
 * Copyright (c) 2006 Fabrice Bellard
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 *
 */

#ifndef HW_PCI_I440FX_H
#define HW_PCI_I440FX_H

#include "hw/pci/pci_device.h"
#include "hw/pci-host/pam.h"
#include "qom/object.h"

#define I440FX_HOST_PROP_PCI_TYPE "pci-type"

#define TYPE_I440FX_PCI_HOST_BRIDGE "i440FX-pcihost"
#define TYPE_I440FX_PCI_DEVICE "i440FX"

OBJECT_DECLARE_SIMPLE_TYPE(PCII440FXState, I440FX_PCI_DEVICE)

struct PCII440FXState {
    /*< private >*/
    PCIDevice parent_obj;
    /*< public >*/

    PAMMemoryRegion pam_regions[PAM_REGIONS_COUNT];
    MemoryRegion smram_region;
    MemoryRegion smram, low_smram;
    MemoryRegion fixed_dram_hole[2];
    MemoryRegion fixed_dram_pci[2];
    /* Other chipsets may use offset 0x57 for a real register. */
    bool skip_legacy_coreboot_ram_size;
    bool strict_timing_config;
    bool strict_reserved_config;
    bool strict_shadow_reset;
    bool strict_smram;
    bool strict_pam_write_only;
    bool strict_pam_read_routing;
    bool strict_fixed_dram_hole;
    bool strict_dram_config;
    uint16_t dram_row_types;
    char *dram_chip;
    bool host_bus_66mhz;
    bool strict_error_reporting;
    qemu_irq serr_out;
    DeviceState *dbx;
};

void i440fx_update_memory_mappings(PCII440FXState *d, uint8_t smram);

#define TYPE_IGD_PASSTHROUGH_I440FX_PCI_DEVICE "igd-passthrough-i440FX"

#endif
