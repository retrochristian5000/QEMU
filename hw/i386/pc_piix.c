/*
 * QEMU PC System Emulator
 *
 * Copyright (c) 2003-2004 Fabrice Bellard
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include CONFIG_DEVICES

#include "qemu/units.h"
#include "hw/char/parallel-isa.h"
#include "hw/char/serial-isa.h"
#include "hw/input/i8042.h"
#include "hw/i386/x86.h"
#include "hw/i386/pc.h"
#include "hw/i386/apic.h"
#include "hw/intc/i8259.h"
#include "hw/pci-host/i440fx.h"
#ifdef CONFIG_PCI_I440BX
#include "hw/pci-host/i440bx.h"
#endif
#include "hw/southbridge/piix.h"
#include "hw/nvram/fw_cfg.h"
#include "hw/display/ramfb.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_ids.h"
#include "hw/usb/usb.h"
#include "net/net.h"
#include "hw/ide/pci.h"
#include "system/legacy-drive.h"
#include "hw/scsi/scsi.h"
#include "hw/core/irq.h"
#include "system/kvm.h"
#include "kvm/kvm_i386.h"
#include "hw/i386/kvm/clock.h"
#include "hw/core/sysbus.h"
#include "hw/i2c/smbus_eeprom.h"
#include "system/memory.h"
#include "hw/acpi/acpi.h"
#include "hw/vfio/types.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "system/xen.h"
#ifdef CONFIG_XEN
#include <xen/hvm/hvm_info_table.h>
#include "hw/xen/xen_pt.h"
#include "hw/xen/xen_igd.h"
#endif
#include "hw/xen/xen-x86.h"
#include "hw/xen/xen.h"
#include "migration/global_state.h"
#include "migration/misc.h"
#include "system/runstate.h"
#include "system/qtest.h"
#include "system/system.h"
#include "system/numa.h"
#include "hw/hyperv/vmbus-bridge.h"
#include "hw/mem/nvdimm.h"
#include "hw/uefi/var-service-api.h"
#include "hw/i386/acpi-build.h"
#include "target/i386/cpu.h"

#define XEN_IOAPIC_NUM_PIRQS 128ULL

static GlobalProperty pc_piix_compat_defaults[] = {
    { TYPE_RAMFB_DEVICE, "use-legacy-x86-rom", "true" },
    { TYPE_VFIO_PCI_NOHOTPLUG, "use-legacy-x86-rom", "true" },
};
static const size_t pc_piix_compat_defaults_len =
    G_N_ELEMENTS(pc_piix_compat_defaults);

/*
 * Return the global irq number corresponding to a given device irq
 * pin. We could also use the bus number to have a more precise mapping.
 */
static int pc_pci_slot_get_pirq(PCIDevice *pci_dev, int pci_intx)
{
    Object *parent = OBJECT(pci_dev)->parent;
    int slot_addend;

    /*
     * Intel 290550-001 section 3.8.3: integrated PIIX3 USB is wired
     * directly to PIRQD#, rather than through a PCI connector swizzle.
     * This matters when the board places PIIX3 at device 7 (VS440FX).
     * Standalone PCI USB controllers and PIIX4 keep their existing routing.
     */
    if (pci_intx == 3 && parent &&
        object_dynamic_cast(parent, TYPE_PIIX3_DEVICE) &&
        pci_dev == &PIIX_PCI_DEVICE(parent)->uhci.dev) {
        return 3;
    }

    slot_addend = PCI_SLOT(pci_dev->devfn) - 1;
    return (pci_intx + slot_addend) & 3;
}

static void piix_intx_routing_notifier_xen(PCIDevice *dev)
{
    int i;

    /* Scan for updates to PCI link routes. */
    for (i = 0; i < PIIX_NUM_PIRQS; i++) {
        const PCIINTxRoute route = pci_device_route_intx_to_irq(dev, i);
        const uint8_t v = route.mode == PCI_INTX_ENABLED ? route.irq : 0;
        xen_set_pci_link_route(i, v);
    }
}

static bool pc_chipset_controllers_supported(PCMachineState *pcms)
{
    X86MachineState *x86ms = X86_MACHINE(pcms);

    return !xen_enabled() &&
           (x86ms->pic == ON_OFF_AUTO_OFF || !kvm_pic_in_kernel()) &&
           (x86ms->pit == ON_OFF_AUTO_OFF || !kvm_pit_in_kernel());
}

/*
 * The PIIX3 soft reset is a CPU INIT pulse, not PCIRST#. The desktop
 * board routes this legacy CPU reset input to its bootstrap processor.
 */
static void pc_piix_cpu_init(void *opaque, int irq, int level)
{
    CPUState *cpu = opaque;

    if (level) {
        cpu_interrupt(cpu, CPU_INTERRUPT_INIT);
    }
}

/*
 * Optional PCI storage adapters, not integrated 440FX/PIIX functions.
 * Stable IDs make explicit device attachment independent of PCI slot order.
 */
static PCIDevice *pc_storage_adapter(PCMachineState *pcms, const char *type,
                                     const char *id)
{
    PCIDevice *dev;

    if (!module_object_class_by_name(type)) {
        error_report("PC storage adapter '%s' is unavailable in this build",
                     type);
        exit(EXIT_FAILURE);
    }
    dev = pci_new(-1, type);
    DEVICE(dev)->id = g_strdup(id);
    pci_realize_and_unref(dev, pcms->pcibus, &error_fatal);
    return dev;
}

static void pc_optional_storage_init(PCMachineState *pcms)
{
    if (pcms->scsi_enabled) {
#ifdef CONFIG_LSI_SCSI_PCI
        const char *model = pcms->scsi_model ?: "lsi53c810";
        PCIDevice *dev = pc_storage_adapter(pcms, model, "pc-scsi");
        BusState *bus = qdev_get_child_bus(DEVICE(dev), "pc-scsi.0");

        scsi_bus_legacy_handle_cmdline(SCSI_BUS(bus));
#else
        error_report("scsi=on requires LSI/NCR PCI SCSI support");
        exit(EXIT_FAILURE);
#endif
    }

    if (pcms->sata_enabled) {
        pc_storage_adapter(pcms, "ich9-ahci", "pc-sata");
    }
}

/* PC hardware initialisation */
static void pc_init1(MachineState *machine, const char *host_type,
                     const char *pci_type)
{
    PCMachineState *pcms = PC_MACHINE(machine);
    PCMachineClass *pcmc = PC_MACHINE_GET_CLASS(pcms);
    X86MachineState *x86ms = X86_MACHINE(machine);
    MemoryRegion *system_memory = get_system_memory();
    MemoryRegion *system_io = get_system_io();
    Object *phb;
    ISABus *isa_bus;
    Object *piix4_pm = NULL;
    qemu_irq smi_irq;
    GSIState *gsi_state;
    MemoryRegion *ram_memory;
    MemoryRegion *pci_memory = NULL;
    ram_addr_t lowmem;
    uint64_t hole64_size = 0;
    PCIDevice *pci_dev;
    DeviceState *dev;
    size_t i;

    assert(pcmc->pci_enabled);

    legacy_drive_check_default_controller(
        pcms->ide_enabled, "ide",
        "use -legacy-drive-controller ID for an explicitly selected adapter "
        "(pc-sata when sata=on), or use -drive if=none and -device");

    if (pcms->chipset_controllers &&
        !pc_chipset_controllers_supported(pcms)) {
        /*
         * The hardware profile prefers the named userspace controllers.
         * Preserve accelerated configurations unless the user explicitly
         * requested these controllers.
         */
        if (!pcms->chipset_controllers_explicit) {
            pcms->chipset_controllers = false;
        } else {
            error_report("chipset-controllers requires userspace PIC and PIT "
                         "emulation");
            exit(EXIT_FAILURE);
        }
    }

    /*
     * Calculate ram split, for memory below and above 4G.  It's a bit
     * complicated for backward compatibility reasons ...
     *
     *  - Traditional split is 3.5G (lowmem = 0xe0000000).  This is the
     *    default value for max_ram_below_4g now.
     *
     *  - Then, to gigabyte align the memory, we move the split to 3G
     *    (lowmem = 0xc0000000).  But only in case we have to split in
     *    the first place, i.e. ram_size is larger than (traditional)
     *    lowmem.  And for new machine types (gigabyte_align = true)
     *    only, for live migration compatibility reasons.
     *
     *  - Next the max-ram-below-4g option was added, which allowed to
     *    reduce lowmem to a smaller value, to allow a larger PCI I/O
     *    window below 4G.  qemu doesn't enforce gigabyte alignment here,
     *    but prints a warning.
     *
     *  - Finally max-ram-below-4g got updated to also allow raising lowmem,
     *    so legacy non-PAE guests can get as much memory as possible in
     *    the 32bit address space below 4G.
     *
     *  - Note that Xen has its own ram setup code in xen_ram_init(),
     *    called via xen_hvm_init_pc().
     *
     * Examples:
     *    qemu -M pc-1.7 -m 4G    (old default)    -> 3584M low,  512M high
     *    qemu -M pc -m 4G        (new default)    -> 3072M low, 1024M high
     *    qemu -M pc,max-ram-below-4g=2G -m 4G     -> 2048M low, 2048M high
     *    qemu -M pc,max-ram-below-4g=4G -m 3968M  -> 3968M low (=4G-128M)
     */
    if (xen_enabled()) {
        xen_hvm_init_pc(pcms, &ram_memory);
    } else {
        ram_memory = machine->ram;
        if (!pcms->max_ram_below_4g) {
            pcms->max_ram_below_4g = 0xe0000000; /* default: 3.5G */
        }
        lowmem = pcms->max_ram_below_4g;
        if (machine->ram_size >= pcms->max_ram_below_4g) {
            if (pcmc->gigabyte_align) {
                if (lowmem > 0xc0000000) {
                    lowmem = 0xc0000000;
                }
                if (lowmem & (1 * GiB - 1)) {
                    warn_report("Large machine and max_ram_below_4g "
                                "(%" PRIu64 ") not a multiple of 1G; "
                                "possible bad performance.",
                                pcms->max_ram_below_4g);
                }
            }
        }

        if (machine->ram_size >= lowmem) {
            x86ms->above_4g_mem_size = machine->ram_size - lowmem;
            x86ms->below_4g_mem_size = lowmem;
        } else {
            x86ms->above_4g_mem_size = 0;
            x86ms->below_4g_mem_size = machine->ram_size;
        }
    }

    pc_machine_init_sgx_epc(pcms);
    x86_cpus_init(x86ms, pcmc->default_cpu_version);

    if (kvm_enabled()) {
        kvmclock_create(pcmc->kvmclock_create_always);
    }

    pci_memory = g_new(MemoryRegion, 1);
    memory_region_init(pci_memory, NULL, "pci", UINT64_MAX);

    phb = OBJECT(qdev_new(host_type));
    /* Preserve the existing QOM path for firmware and migration users. */
    object_property_add_child(OBJECT(machine), "i440fx", phb);
    object_property_set_link(phb, PCI_HOST_PROP_RAM_MEM,
                             OBJECT(ram_memory), &error_fatal);
    object_property_set_link(phb, PCI_HOST_PROP_PCI_MEM,
                             OBJECT(pci_memory), &error_fatal);
    object_property_set_link(phb, PCI_HOST_PROP_SYSTEM_MEM,
                             OBJECT(system_memory), &error_fatal);
    object_property_set_link(phb, PCI_HOST_PROP_IO_MEM,
                             OBJECT(system_io), &error_fatal);
    object_property_set_uint(phb, PCI_HOST_BELOW_4G_MEM_SIZE,
                             x86ms->below_4g_mem_size, &error_fatal);
    object_property_set_uint(phb, PCI_HOST_ABOVE_4G_MEM_SIZE,
                             x86ms->above_4g_mem_size, &error_fatal);
    object_property_set_str(phb, I440FX_HOST_PROP_PCI_TYPE, pci_type,
                            &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(phb), &error_fatal);

    pcms->pcibus = PCI_BUS(qdev_get_child_bus(DEVICE(phb), "pci.0"));
    pci_bus_map_irqs(pcms->pcibus,
                     xen_enabled() ? xen_pci_slot_get_pirq
                                   : pc_pci_slot_get_pirq);

    hole64_size = object_property_get_uint(phb,
                                           PCI_HOST_PROP_PCI_HOLE64_SIZE,
                                           &error_abort);

    /* allocate ram and load rom/bios */
    if (!xen_enabled()) {
        pc_memory_init(pcms, system_memory, pci_memory, hole64_size);
    } else {
        assert(machine->ram_size == x86ms->below_4g_mem_size +
                                    x86ms->above_4g_mem_size);

        pc_system_flash_cleanup_unused(pcms);
        if (machine->kernel_filename != NULL) {
            /* For xen HVM direct kernel boot, load linux here */
            xen_load_linux(pcms);
        }
    }

    gsi_state = pc_gsi_create(&x86ms->gsi, true);

    pci_dev = pci_new_multifunction(pcmc->vs440fx_slots ?
                                     PCI_DEVFN(7, 0) : -1,
                                     pcms->south_bridge);
    object_property_set_bool(OBJECT(pci_dev), "has-ide",
                             pcms->ide_enabled, &error_abort);
    object_property_set_bool(OBJECT(pci_dev), "has-usb",
                             machine_usb(machine), &error_abort);
    object_property_set_bool(OBJECT(pci_dev), "has-acpi",
                             x86_machine_is_acpi_enabled(x86ms),
                             &error_abort);
    object_property_set_bool(OBJECT(pci_dev), "has-pic", false,
                             &error_abort);
    object_property_set_bool(OBJECT(pci_dev), "has-pit", false,
                             &error_abort);
    object_property_set_bool(OBJECT(pci_dev), "chipset-dma",
                             pcms->chipset_controllers, &error_abort);
    qdev_prop_set_uint32(DEVICE(pci_dev), "smb_io_base", 0xb100);
    if (pcmc->honor_piix_smbus) {
        qdev_prop_set_bit(DEVICE(pci_dev), "has-smbus",
                          pcms->smbus_enabled);
    }
    object_property_set_bool(OBJECT(pci_dev), "smm-enabled",
                             x86_machine_is_smm_enabled(x86ms),
                             &error_abort);
    dev = DEVICE(pci_dev);
    for (i = 0; i < ISA_NUM_IRQS; i++) {
        qdev_connect_gpio_out_named(dev, "isa-irqs", i, x86ms->gsi[i]);
    }
    pci_realize_and_unref(pci_dev, pcms->pcibus, &error_fatal);

    /*
     * MBIRQ0 is a reset-disabled register, not a user-facing boot option.
     * The board tells its firmware how the secondary IDE connector is wired.
     * The normal i440FX IOAPIC topology uses IRQ15 and MIRQ0 as IRQ0 output;
     * the alternate PIC-only MIRQ0 wiring uses motherboard route 15.
     * Older generic/versioned configurations keep their existing behavior.
     */
    if (!xen_enabled() && x86ms->fw_cfg &&
        object_dynamic_cast(OBJECT(pci_dev), TYPE_PIIX3_DEVICE)) {
        PIIXState *piix = PIIX_PCI_DEVICE(pci_dev);

        if (piix->strict_config_regs || piix->mirq0_secondary_ide) {
            uint8_t *mbirq0 = g_new(uint8_t, 1);

            *mbirq0 = piix->mirq0_secondary_ide ? 0x0f : 0xa0;
            fw_cfg_add_file(x86ms->fw_cfg, "etc/piix3-mbirq0", mbirq0, 1);
        }
    }

    if (pcmc->vs440fx_slots) {
        /* TPS 281812-003, table 11. Reserve all non-connector root
         * slots after realizing the integrated multifunction PIIX3. */
        const uint32_t connectors = (1U << 0x0b) | (1U << 0x0f) |
                                    (1U << 0x11) | (1U << 0x13);

        pci_bus_set_slot_reserved_mask(pcms->pcibus,
            pci_bus_get_slot_reserved_mask(pcms->pcibus) | ~connectors);
    }

    /*
     * TCG and KVM implement CPU_INTERRUPT_INIT. Qtest can exercise the
     * routing without executing a CPU. Leave other accelerators on the
     * existing reset behavior until their INIT support is verified.
     */
    if (!xen_enabled() &&
        !strcmp(pcms->south_bridge, TYPE_PIIX3_DEVICE) &&
        PIIX_PCI_DEVICE(pci_dev)->strict_reset_control &&
        (tcg_enabled() || kvm_enabled() || qtest_enabled())) {
        qdev_connect_gpio_out_named(dev, "cpu-init", 0,
            qemu_allocate_irq(pc_piix_cpu_init, first_cpu, 0));
    }

    /* Only the native PIIX3 conventional -bios path is wired for now. */
    if (!xen_enabled() && !x86ms->igvm && !machine->cgs &&
        !pcms->rom_chip && !pcms->flash[0] &&
        !strcmp(pci_type, TYPE_I440FX_PCI_DEVICE) &&
        !strcmp(pcms->south_bridge, TYPE_PIIX3_DEVICE)) {
        piix3_wire_bios_decode(PIIX_PCI_DEVICE(pci_dev), pci_memory,
                              &x86ms->bios, &x86ms->isa_bios);
    }

    if (xen_enabled()) {
        pci_device_set_intx_routing_notifier(
                    pci_dev, piix_intx_routing_notifier_xen);

        /*
         * Xen supports additional interrupt routes from the PCI devices to
         * the IOAPIC: the four pins of each PCI device on the bus are also
         * connected to the IOAPIC directly.
         * These additional routes can be discovered through ACPI.
         */
        pci_bus_irqs(pcms->pcibus, xen_intx_set_irq, pci_dev,
                     XEN_IOAPIC_NUM_PIRQS);
    }

    isa_bus = ISA_BUS(qdev_get_child_bus(DEVICE(pci_dev), "isa.0"));
    x86ms->rtc = ISA_DEVICE(object_resolve_path_component(OBJECT(pci_dev),
                                                          "rtc"));
    piix4_pm = object_resolve_path_component(OBJECT(pci_dev), "pm");
    if (pcms->ide_enabled) {
        dev = DEVICE(object_resolve_path_component(OBJECT(pci_dev), "ide"));
        pci_ide_create_devs_with_models(PCI_DEVICE(dev),
                                        pcms->ide_hd_model ?:
                                        (object_property_find(OBJECT(pcms),
                                                              "ide-hd-model")
                                         ? "auto" : NULL),
                                        pcms->ide_cd_model ?:
                                        (object_property_find(OBJECT(pcms),
                                                              "ide-cd-model")
                                         ? "toshiba-xm-6202b" : NULL));
        pcms->idebus[0] = qdev_get_child_bus(dev, "ide.0");
        pcms->idebus[1] = qdev_get_child_bus(dev, "ide.1");
    }

    if (x86ms->pic == ON_OFF_AUTO_ON || x86ms->pic == ON_OFF_AUTO_AUTO) {
        pc_i8259_create_model(isa_bus, gsi_state->i8259_irq,
                              pcms->chipset_controllers);
        if (pcms->chipset_controllers &&
            !strcmp(pcms->south_bridge, TYPE_PIIX3_DEVICE)) {
            i8259_enable_piix3_aliases(isa_bus);
        }
    }

    ioapic_init_gsi_model(gsi_state, phb, pcms->chipset_controllers);

    if (tcg_enabled()) {
        x86_register_ferr_irq(x86ms->gsi[13]);
    }

    pc_vga_init(isa_bus, pcms->pcibus);

    /* init basic PC hardware */
    pc_basic_device_init(pcms, isa_bus, x86ms->gsi, x86ms->rtc,
                         !MACHINE_CLASS(pcmc)->no_floppy, 0x4);

    if (qdev_is_realized(DEVICE(pcms->pcspk)) &&
        object_property_get_bool(OBJECT(pcms->pcspk), "nmi-control",
                                 &error_abort) &&
        !strcmp(pci_type, TYPE_I440FX_PCI_DEVICE)) {
        PCIDevice *pmc = pci_find_device(pcms->pcibus, 0, PCI_DEVFN(0, 0));

        if (pmc && I440FX_PCI_DEVICE(pmc)->strict_error_reporting) {
            qdev_connect_gpio_out_named(DEVICE(pmc), "serr", 0,
                qdev_get_gpio_in_named(DEVICE(pcms->pcspk), "nmi-source", 0));
        }
    }

    pc_nic_init(pcmc, isa_bus, pcms->pcibus);
    pc_optional_storage_init(pcms);

    if (pcms->pcmcia_enabled) {
        if (!module_object_class_by_name("i82092aa")) {
            error_report("pcmcia=on requires the Intel 82092AA device "
                         "in this build");
            exit(EXIT_FAILURE);
        }
        pci_create_simple(pcms->pcibus, -1, "i82092aa");
    }

    if (piix4_pm) {
        smi_irq = qemu_allocate_irq(pc_acpi_smi_interrupt, first_cpu, 0);

        qdev_connect_gpio_out_named(DEVICE(piix4_pm), "smi-irq", 0, smi_irq);
        if (object_property_get_bool(piix4_pm, "has-smbus", &error_abort)) {
            pcms->smbus = I2C_BUS(qdev_get_child_bus(DEVICE(piix4_pm), "i2c"));
            /* TODO: Populate SPD eeprom data. */
            smbus_eeprom_init(pcms->smbus, 8, NULL, 0);
        }

        object_property_add_link(OBJECT(machine), PC_MACHINE_ACPI_DEVICE_PROP,
                                 TYPE_HOTPLUG_HANDLER,
                                 (Object **)&x86ms->acpi_dev,
                                 object_property_allow_set_link,
                                 OBJ_PROP_LINK_STRONG);
        object_property_set_link(OBJECT(machine), PC_MACHINE_ACPI_DEVICE_PROP,
                                 piix4_pm, &error_abort);
    }

    if (machine->nvdimms_state->is_enabled) {
        nvdimm_init_acpi_state(machine->nvdimms_state, system_io,
                               x86_nvdimm_acpi_dsmio,
                               x86ms->fw_cfg, OBJECT(pcms));
    }
}

typedef enum PCSouthBridgeOption {
    PC_SOUTH_BRIDGE_OPTION_PIIX3,
    PC_SOUTH_BRIDGE_OPTION_PIIX4,
    PC_SOUTH_BRIDGE_OPTION_MAX,
} PCSouthBridgeOption;

static const QEnumLookup PCSouthBridgeOption_lookup = {
    .array = (const char *const[]) {
        [PC_SOUTH_BRIDGE_OPTION_PIIX3] = TYPE_PIIX3_DEVICE,
        [PC_SOUTH_BRIDGE_OPTION_PIIX4] = TYPE_PIIX4_PCI_DEVICE,
    },
    .size = PC_SOUTH_BRIDGE_OPTION_MAX
};

static bool pc_get_chipset_controllers(Object *obj, Error **errp)
{
    return PC_MACHINE(obj)->chipset_controllers;
}

static void pc_set_chipset_controllers(Object *obj, bool value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    pcms->chipset_controllers = value;
    pcms->chipset_controllers_explicit = true;
}

static int pc_get_chipset_controllers_mode(Object *obj, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    if (!pcms->chipset_controllers_explicit) {
        return ON_OFF_AUTO_AUTO;
    }
    return pcms->chipset_controllers ? ON_OFF_AUTO_ON : ON_OFF_AUTO_OFF;
}

static void pc_set_chipset_controllers_mode(Object *obj, int value,
                                            Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    pcms->chipset_controllers_explicit = value != ON_OFF_AUTO_AUTO;
    pcms->chipset_controllers = value == ON_OFF_AUTO_ON ||
        (value == ON_OFF_AUTO_AUTO &&
         PC_MACHINE_GET_CLASS(pcms)->default_chipset_controllers);
}

static bool pc_get_pcmcia(Object *obj, Error **errp)
{
    return PC_MACHINE(obj)->pcmcia_enabled;
}

static void pc_set_pcmcia(Object *obj, bool value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    pcms->pcmcia_mode = value ? ON_OFF_AUTO_ON : ON_OFF_AUTO_OFF;
    pcms->pcmcia_enabled = value;
}

static int pc_get_pcmcia_mode(Object *obj, Error **errp)
{
    return PC_MACHINE(obj)->pcmcia_mode;
}

static void pc_set_pcmcia_mode(Object *obj, int value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    pcms->pcmcia_mode = value;
    pcms->pcmcia_enabled = value == ON_OFF_AUTO_ON ||
        (value == ON_OFF_AUTO_AUTO && PC_MACHINE_GET_CLASS(pcms)->laptop &&
         defaults_enabled() && module_object_class_by_name("i82092aa"));
}

static int pc_get_south_bridge(Object *obj, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);
    int i;

    for (i = 0; i < PCSouthBridgeOption_lookup.size; i++) {
        if (g_strcmp0(PCSouthBridgeOption_lookup.array[i],
                      pcms->south_bridge) == 0) {
            return i;
        }
    }

    error_setg(errp, "Invalid south bridge value set");
    return 0;
}

static void pc_set_south_bridge(Object *obj, int value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    if (value < 0) {
        error_setg(errp, "Value can't be negative");
        return;
    }

    if (value >= PCSouthBridgeOption_lookup.size) {
        error_setg(errp, "Value too big");
        return;
    }

    pcms->south_bridge = PCSouthBridgeOption_lookup.array[value];
}

#ifdef CONFIG_XEN
static void pc_xen_hvm_init(MachineState *machine)
{
    PCMachineState *pcms = PC_MACHINE(machine);

    if (!xen_enabled()) {
        error_report("xenfv machine requires the xen accelerator");
        exit(1);
    }

    pc_init1(machine, TYPE_I440FX_PCI_HOST_BRIDGE,
                      xen_igd_gfx_pt_enabled()
                      ? TYPE_IGD_PASSTHROUGH_I440FX_PCI_DEVICE
                      : TYPE_I440FX_PCI_DEVICE);

    xen_igd_reserve_slot(pcms->pcibus);
    pci_create_simple(pcms->pcibus, -1, "xen-platform");
}
#endif

static void pc_i440fx_init(MachineState *machine)
{
    pc_init1(machine, TYPE_I440FX_PCI_HOST_BRIDGE, TYPE_I440FX_PCI_DEVICE);
}

static bool pc_get_ide(Object *obj, Error **errp)
{
    return PC_MACHINE(obj)->ide_enabled;
}

static void pc_set_ide(Object *obj, bool value, Error **errp)
{
    PC_MACHINE(obj)->ide_enabled = value;
}

static bool pc_get_scsi(Object *obj, Error **errp)
{
    return PC_MACHINE(obj)->scsi_enabled;
}

static void pc_set_scsi(Object *obj, bool value, Error **errp)
{
    PC_MACHINE(obj)->scsi_enabled = value;
}

static char *pc_get_scsi_model(Object *obj, Error **errp)
{
    return g_strdup(PC_MACHINE(obj)->scsi_model ?: "lsi53c810");
}

static void pc_set_scsi_model(Object *obj, const char *value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    if (strcmp(value, "lsi53c810") && strcmp(value, "lsi53c895a")) {
        error_setg(errp, "Unknown PC SCSI controller '%s'", value);
        return;
    }
    g_free(pcms->scsi_model);
    pcms->scsi_model = g_strdup(value);
}

static void pc_i440fx_machine_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);
    ObjectClass *oc = OBJECT_CLASS(m);
    pcmc->default_south_bridge = TYPE_PIIX3_DEVICE;
    pcmc->pci_root_uid = 0;
    pcmc->default_cpu_version = 1;

    m->family = "pc_piix";
    m->desc = "Standard PC (i440FX + PIIX, 1996)";
    m->default_machine_opts = "firmware=bios-256k.bin";
    m->default_display = "std";
    m->default_nic = "e1000";
    m->no_floppy = !module_object_class_by_name(TYPE_ISA_FDC);
    m->no_parallel = !module_object_class_by_name(TYPE_ISA_PARALLEL);
    machine_class_allow_dynamic_sysbus_dev(m, TYPE_RAMFB_DEVICE);
    machine_class_allow_dynamic_sysbus_dev(m, TYPE_VMBUS_BRIDGE);
    machine_class_allow_dynamic_sysbus_dev(m, TYPE_UEFI_VARS_X64);

    object_class_property_add_enum(oc, "x-south-bridge", "PCSouthBridgeOption",
                                   &PCSouthBridgeOption_lookup,
                                   pc_get_south_bridge,
                                   pc_set_south_bridge);
    object_class_property_set_description(oc, "x-south-bridge",
                                     "Use a different south bridge than PIIX3");
    object_class_property_add_bool(oc, "chipset-controllers",
                                   pc_get_chipset_controllers,
                                   pc_set_chipset_controllers);
    object_class_property_set_description(oc, "chipset-controllers",
        "Select explicit 8259A, 8254, 82C37 and userspace 82093AA profiles");
    object_class_property_add_enum(oc, "chipset-controllers-mode", "OnOffAuto",
        &OnOffAuto_lookup, pc_get_chipset_controllers_mode,
        pc_set_chipset_controllers_mode);
    object_class_property_set_description(oc, "chipset-controllers-mode",
        "Named controller policy (on/off/auto; auto follows profile and accel)");
    object_class_property_add_bool(oc, "ide", pc_get_ide, pc_set_ide);
    object_class_property_set_description(oc, "ide",
        "Enable the integrated PIIX parallel ATA controller (default on)");
    object_class_property_add_bool(oc, "scsi", pc_get_scsi, pc_set_scsi);
    object_class_property_set_description(oc, "scsi",
        "Enable an optional PCI SCSI controller (default off)");
    object_class_property_add_str(oc, "scsi-model", pc_get_scsi_model,
                                  pc_set_scsi_model);
    object_class_property_set_description(oc, "scsi-model",
        "PCI SCSI controller model (lsi53c810 or lsi53c895a)");
    object_class_property_add_bool(oc, "pcmcia",
                                   pc_get_pcmcia, pc_set_pcmcia);
    object_class_property_set_description(oc, "pcmcia",
        "Enable automatic Intel 82092AA PCI-to-PCMCIA bridge creation");
    object_class_property_add_enum(oc, "pcmcia-mode", "OnOffAuto",
        &OnOffAuto_lookup, pc_get_pcmcia_mode, pc_set_pcmcia_mode);
    object_class_property_set_description(oc, "pcmcia-mode",
        "PCMCIA policy (on/off/auto; auto follows profile and default devices)");
    compat_props_add(m->compat_props,
                     pc_piix_compat_defaults, pc_piix_compat_defaults_len);
}

/*
 * Keep the hardware-oriented and generic defaults separate.
 */
static GlobalProperty pc_hardware_defaults[] = {
    { TYPE_I8042, "mouse-model", "microsoft-intellimouse-1996" },
    { "i8254", "strict-programming", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-timing-config", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-reserved-config", "on" },
};

static void pc_hardware_common_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_options(m);
    pcmc->default_chipset_controllers = true;
    pcmc->default_serial_type = TYPE_NS16550A;
    pcmc->default_fdc_type = TYPE_I82078;
    if (module_object_class_by_name("am79c970a-pci")) {
        m->default_nic = "am79c970a-pci";
    }
    /*
     * Prefer the named PCI card, but keep minimal builds usable when
     * Cirrus emulation was omitted from the target configuration.
     */
    if (module_object_class_by_name("gd5446-pci")) {
        m->default_display = "gd5446-pci";
    }
    m->default_machine_opts = "firmware=bios-256k.bin,vmport=off";
    compat_props_add(m->compat_props, pc_hardware_defaults,
                     G_N_ELEMENTS(pc_hardware_defaults));
}

static char *pc_get_ide_hd_model(Object *obj, Error **errp)
{
    return g_strdup(PC_MACHINE(obj)->ide_hd_model ?: "auto");
}

static void pc_set_ide_hd_model(Object *obj, const char *value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    if (strcmp(value, "auto") && strcmp(value, "ide-hd") &&
        strcmp(value, "ide-ssd") &&
        strcmp(value, "seagate-st31640a") &&
        strcmp(value, "seagate-st32140a") &&
        strcmp(value, "ibm-dtta-351010") &&
        strcmp(value, "quantum-fireball-tm1700at") &&
        strcmp(value, "quantum-fireball-tm3200at") &&
        strcmp(value, "seagate-st33221a") &&
        strcmp(value, "seagate-st34321a") &&
        strcmp(value, "seagate-st36531a") &&
        strcmp(value, "seagate-st38641a")) {
        error_setg(errp, "Unknown PC IDE hard disk model '%s'", value);
        return;
    }
    g_free(pcms->ide_hd_model);
    pcms->ide_hd_model = g_strdup(value);
}

static char *pc_get_ide_cd_model(Object *obj, Error **errp)
{
    return g_strdup(PC_MACHINE(obj)->ide_cd_model ?: "toshiba-xm-6202b");
}

static void pc_set_ide_cd_model(Object *obj, const char *value, Error **errp)
{
    PCMachineState *pcms = PC_MACHINE(obj);

    if (strcmp(value, "ide-cd") && strcmp(value, "oti-910") &&
        strcmp(value, "oti-011") && strcmp(value, "toshiba-xm-6202b")) {
        error_setg(errp, "Unknown PC IDE optical drive model '%s'", value);
        return;
    }
    g_free(pcms->ide_cd_model);
    pcms->ide_cd_model = g_strdup(value);
}

static GlobalProperty pc_desktop_defaults[] = {
    { "PIIX4_PM", "strict-pm-timer", "on" },
    { "PIIX4_PM", "strict-sci-mode", "on" },
    { "mc146818rtc", "nmi-mask-output", "on" },
    { "mc146818rtc", "strict-periodic-flag", "on" },
    { "mc146818rtc", "strict-shutdown-code", "on" },
    { TYPE_PORT92, "acpi-reserve", "on" },
    { "isa-pcspk", "nmi-control", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-shadow-reset", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-smram", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-pam-write-only", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-fixed-dram-hole", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-dram-config", "on" },
    { TYPE_I440FX_PCI_DEVICE, "strict-error-reporting", "on" },
    { TYPE_I440FX_PCI_HOST_BRIDGE, "strict-confadd", "on" },
    { TYPE_PIIX3_DEVICE, "strict-bios-decode", "on" },
    { TYPE_PIIX3_DEVICE, "strict-reset-control", "on" },
    { TYPE_PIIX3_DEVICE, "native-apm", "on" },
    { TYPE_PIIX3_DEVICE, "strict-config-regs", "on" },
    { "piix3-ide", "strict-bmiba", "on" },
    { "piix3-ide", "strict-timing-regs", "on" },
    { "piix3-ide", "strict-header", "on" },
    /* GD5446 is a PCI-only part: its legacy ranges follow PCI_COMMAND. */
    { "gd5446-pci", "pci-legacy-decode", "on" },
};

static void pc_i440fx_desktop_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_hardware_common_options(m);
    pcmc->honor_piix_smbus = true;
    pcmc->combined_a20 = true;
    pcmc->default_bios_debug = true;
    compat_props_add(m->compat_props, pc_desktop_defaults,
                     G_N_ELEMENTS(pc_desktop_defaults));
    ObjectClass *oc = OBJECT_CLASS(m);

    m->default_machine_opts =
        "firmware=bios-256k.bin,vmport=off,ide-hd-model=auto,"
        "ide-cd-model=toshiba-xm-6202b";
    object_class_property_add_str(oc, "ide-hd-model", pc_get_ide_hd_model,
                                  pc_set_ide_hd_model);
    object_class_property_set_description(oc, "ide-hd-model",
        "Legacy IDE disk profile (auto, ide-hd, ide-ssd, seagate-st31640a, "
        "seagate-st32140a, ibm-dtta-351010, quantum-fireball-tm1700at, "
        "quantum-fireball-tm3200at, seagate-st33221a, seagate-st34321a, "
        "seagate-st36531a, seagate-st38641a)");
    object_class_property_add_str(oc, "ide-cd-model", pc_get_ide_cd_model,
                                  pc_set_ide_cd_model);
    object_class_property_set_description(oc, "ide-cd-model",
        "Legacy IDE optical profile (toshiba-xm-6202b, ide-cd, "
        "oti-910, oti-011)");
    m->desc = "Intel 440FX PC (PIIX3 default, optional PIIX4 PM extension)";
}

static void pc_i440fx_desktop_machine_options(MachineClass *m)
{
    pc_i440fx_desktop_options(m);
    /*
     * Keep pc a CLI alias. Move both alias and is_default together
     * when the validated default chipset changes.
     */
    m->alias = "pc";
    m->is_default = true;
}

DEFINE_PC_MACHINE(i440fx_desktop, "pc-i440fx", pc_i440fx_init,
                  pc_i440fx_desktop_machine_options);

/* Retain the old machine type for existing launch configurations. */
static void pc_hardware_compat_machine_options(MachineClass *m)
{
    pc_i440fx_desktop_options(m);
    m->desc = "Intel 440FX PC (legacy pc-hardware name)";
    m->deprecation_reason = "Use pc-i440fx for the Intel 440FX profile";
    m->alias = NULL;
    m->is_default = false;
}

DEFINE_PC_MACHINE(hardware, "pc-hardware", pc_i440fx_init,
                  pc_hardware_compat_machine_options);

/*
 * Intel VS440FX, TPS 281812-003. Keep board policy separate from the
 * reusable chipset profile. Exact PIRQ wiring, Super I/O, optional audio
 * and the Socket 8 CPU model still need board-specific implementation.
 */
static void pc_vs440fx_init(MachineState *machine)
{
    PCMachineState *pcms = PC_MACHINE(machine);

    if (machine->ram_size < 8 * MiB || machine->ram_size > 256 * MiB ||
        machine->ram_size % (8 * MiB)) {
        error_report("pc-vs440fx requires 8 MiB to 256 MiB of RAM "
                     "in 8 MiB increments");
        exit(EXIT_FAILURE);
    }
    if (strcmp(pcms->south_bridge, TYPE_PIIX3_DEVICE)) {
        error_report("pc-vs440fx requires the PIIX3 southbridge");
        exit(EXIT_FAILURE);
    }

    if (x86_machine_is_acpi_enabled(X86_MACHINE(machine))) {
        error_report("pc-vs440fx requires acpi=off; relocated ACPI routing "
                     "is not implemented");
        exit(EXIT_FAILURE);
    }

    pc_i440fx_init(machine);
}

static GlobalProperty vs440fx_required[] = {
    /* Intel 82371SB section 2.3.11: IDETIM.IDE gates channel decode. */
    { "piix3-ide", "strict-decode", "on" },
};

static void pc_vs440fx_machine_options(MachineClass *m)
{
    pc_i440fx_desktop_options(m);
    compat_props_add(m->compat_props, vs440fx_required,
                     G_N_ELEMENTS(vs440fx_required));
    PC_MACHINE_CLASS(m)->vs440fx_slots = true;
    m->desc = "Experimental Intel VS440FX motherboard (1996)";
    m->default_ram_size = 64 * MiB;
    m->max_cpus = 1;
    m->has_hotpluggable_cpus = false;
    /* Pentium II is a temporary P6-class surrogate, not Socket 8. */
    m->default_cpu_type = X86_CPU_TYPE_NAME("pentium2");
    m->default_machine_opts =
        "firmware=bios-256k.bin,vmport=off,acpi=off,hpet-mode=off,"
        "ide-hd-model=auto,ide-cd-model=toshiba-xm-6202b";
}

DEFINE_PC_MACHINE(vs440fx, "pc-vs440fx", pc_vs440fx_init,
                  pc_vs440fx_machine_options);

static void pc_laptop_machine_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_hardware_common_options(m);
    pcmc->laptop = true;
    m->desc = "Laptop PC (i440FX + PIIX, portable hardware defaults)";
}

DEFINE_PC_MACHINE(laptop, "laptop-pc", pc_i440fx_init,
                  pc_laptop_machine_options);

static void pc_generic_machine_options(MachineClass *m)
{
    pc_i440fx_machine_options(m);
    m->desc = "Generic PC (i440FX + PIIX, compatible controllers)";
    m->alias = "generic-pc";
}

/*
 * TYPE_PC_MACHINE already owns the abstract QOM name generic-pc-machine.
 * Use a different concrete type name and expose the requested CLI alias.
 */
DEFINE_PC_MACHINE(generic, "pc-generic", pc_i440fx_init,
                  pc_generic_machine_options);

#ifdef CONFIG_PCI_I440BX
static void pc_i440bx_init(MachineState *machine)
{
    PCMachineState *pcms = PC_MACHINE(machine);

    if (xen_enabled()) {
        error_report("pc-i440bx does not support Xen");
        exit(EXIT_FAILURE);
    }
    if (machine->ram_size < 8 * MiB || machine->ram_size > GiB ||
        machine->ram_size % (8 * MiB)) {
        error_report("pc-i440bx requires 8 MiB to 1 GiB of RAM "
                     "in 8 MiB increments");
        exit(EXIT_FAILURE);
    }
    if (pcms->max_ram_below_4g &&
        pcms->max_ram_below_4g < machine->ram_size) {
        error_report("pc-i440bx requires all RAM below 4 GiB");
        exit(EXIT_FAILURE);
    }
    if (strcmp(pcms->south_bridge, TYPE_PIIX4_PCI_DEVICE)) {
        error_report("pc-i440bx requires the PIIX4 southbridge");
        exit(EXIT_FAILURE);
    }
    pc_init1(machine, TYPE_I440BX_PCI_HOST_BRIDGE, TYPE_I440BX_PCI_DEVICE);
}

static void pc_i440bx_machine_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_options(m);
    pcmc->default_south_bridge = TYPE_PIIX4_PCI_DEVICE;
    pcmc->has_reserved_memory = false;
    m->desc = "Experimental Intel 440BX + PIIX4 PC (AGP disabled)";
    m->default_cpu_type = X86_CPU_TYPE_NAME("pentium2");
    m->default_ram_size = 128 * MiB;
    m->max_cpus = 2;
    m->has_hotpluggable_cpus = false;
    /* The stock BIOS does not recognize the BX host ID. */
    m->default_machine_opts = "firmware=bios-440bx.bin";
}

DEFINE_PC_MACHINE(i440bx, "pc-i440bx", pc_i440bx_init,
                  pc_i440bx_machine_options);
#endif

/*
 * Monorail PC 133 (1997) compatibility profile.
 *
 * The original integrated PC used a custom MiTAC board, AMD/Pentium-class
 * processor, EDO SIMMs and Chips & Technologies 65548 LCD video. The exact
 * board and video chip are not implemented by QEMU: i440FX/PIIX and standard
 * VGA are deliberate substitutes, NOT a claim of electrical equivalence.
 * Keep this separate from the 1998 Series 8005 tower investigation.
 */
// WHP_MONORAIL_PC133_BEGIN
static void pc_monorail_pc133_init(MachineState *machine)
{
    /* Original PC 133 shipped with 16 MiB and supported up to 80 MiB. */
    if (machine->ram_size < 16 * MiB || machine->ram_size > 80 * MiB) {
        error_report("monorail-pc133 requires 16-80 MiB of RAM");
        exit(1);
    }
    pc_i440fx_init(machine);
}

static void pc_monorail_pc133_machine_options(MachineClass *m)
{
    pc_i440fx_machine_options(m);

    m->family = "monorail";
    m->desc = "Monorail PC 133 (1997, approximate i440FX/PIIX hardware)";
    m->default_cpu_type = X86_CPU_TYPE_NAME("pentium");
    m->default_ram_size = 16 * MiB;
    m->max_cpus = 1;
    m->has_hotpluggable_cpus = false;
    m->default_display = "std"; /* VGA fallback, not C&T 65548 LCD. */
    m->default_nic = "ne2k_isa"; /* Optional ISA expansion, not onboard NIC. */
}

DEFINE_PC_MACHINE(monorail_pc133, "monorail-pc133",
                  pc_monorail_pc133_init,
                  pc_monorail_pc133_machine_options);
// WHP_MONORAIL_PC133_END

#ifdef CONFIG_XEN
/* Retain the old compatibility chain only for xenfv-4.2. */
static void pc_i440fx_machine_11_0_options(MachineClass *m)
{
    pc_i440fx_machine_options(m);
    compat_props_add(m->compat_props, hw_compat_11_0, hw_compat_11_0_len);
    compat_props_add(m->compat_props, pc_compat_11_0, pc_compat_11_0_len);
}

static void pc_i440fx_machine_10_2_options(MachineClass *m)
{
    pc_i440fx_machine_11_0_options(m);
    compat_props_add(m->compat_props, hw_compat_10_2, hw_compat_10_2_len);
    compat_props_add(m->compat_props, pc_compat_10_2, pc_compat_10_2_len);
}

static void pc_i440fx_machine_10_1_options(MachineClass *m)
{
    pc_i440fx_machine_10_2_options(m);
    m->smbios_memory_device_size = 2047 * TiB;
    compat_props_add(m->compat_props, hw_compat_10_1, hw_compat_10_1_len);
    compat_props_add(m->compat_props, pc_compat_10_1, pc_compat_10_1_len);
}

static void pc_i440fx_machine_10_0_options(MachineClass *m)
{
    pc_i440fx_machine_10_1_options(m);
    compat_props_add(m->compat_props, hw_compat_10_0, hw_compat_10_0_len);
    compat_props_add(m->compat_props, pc_compat_10_0, pc_compat_10_0_len);
}

static void pc_i440fx_machine_9_2_options(MachineClass *m)
{
    pc_i440fx_machine_10_0_options(m);
    compat_props_add(m->compat_props, hw_compat_9_2, hw_compat_9_2_len);
    compat_props_add(m->compat_props, pc_compat_9_2, pc_compat_9_2_len);
}

static void pc_i440fx_machine_9_1_options(MachineClass *m)
{
    pc_i440fx_machine_9_2_options(m);
    compat_props_add(m->compat_props, hw_compat_9_1, hw_compat_9_1_len);
    compat_props_add(m->compat_props, pc_compat_9_1, pc_compat_9_1_len);
}

static void pc_i440fx_machine_9_0_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_9_1_options(m);
    m->smbios_memory_device_size = 16 * GiB;

    compat_props_add(m->compat_props, hw_compat_9_0, hw_compat_9_0_len);
    compat_props_add(m->compat_props, pc_compat_9_0, pc_compat_9_0_len);
    pcmc->isa_bios_alias = false;
}

static void pc_i440fx_machine_8_2_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_9_0_options(m);

    compat_props_add(m->compat_props, hw_compat_8_2, hw_compat_8_2_len);
    compat_props_add(m->compat_props, pc_compat_8_2, pc_compat_8_2_len);
    /* For pc-i44fx-8.2 and 8.1, use SMBIOS 3.X by default */
    pcmc->default_smbios_ep_type = SMBIOS_ENTRY_POINT_TYPE_64;
}

static void pc_i440fx_machine_8_1_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_8_2_options(m);
    pcmc->broken_32bit_mem_addr_check = true;

    compat_props_add(m->compat_props, hw_compat_8_1, hw_compat_8_1_len);
    compat_props_add(m->compat_props, pc_compat_8_1, pc_compat_8_1_len);
}

static void pc_i440fx_machine_8_0_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_8_1_options(m);
    compat_props_add(m->compat_props, hw_compat_8_0, hw_compat_8_0_len);
    compat_props_add(m->compat_props, pc_compat_8_0, pc_compat_8_0_len);

    /* For pc-i44fx-8.0 and older, use SMBIOS 2.8 by default */
    pcmc->default_smbios_ep_type = SMBIOS_ENTRY_POINT_TYPE_32;
}

static void pc_i440fx_machine_7_2_options(MachineClass *m)
{
    pc_i440fx_machine_8_0_options(m);
    compat_props_add(m->compat_props, hw_compat_7_2, hw_compat_7_2_len);
    compat_props_add(m->compat_props, pc_compat_7_2, pc_compat_7_2_len);
}

static void pc_i440fx_machine_7_1_options(MachineClass *m)
{
    pc_i440fx_machine_7_2_options(m);
    compat_props_add(m->compat_props, hw_compat_7_1, hw_compat_7_1_len);
    compat_props_add(m->compat_props, pc_compat_7_1, pc_compat_7_1_len);
}

static void pc_i440fx_machine_7_0_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);
    pc_i440fx_machine_7_1_options(m);
    pcmc->enforce_amd_1tb_hole = false;
    compat_props_add(m->compat_props, hw_compat_7_0, hw_compat_7_0_len);
    compat_props_add(m->compat_props, pc_compat_7_0, pc_compat_7_0_len);
}

static void pc_i440fx_machine_6_2_options(MachineClass *m)
{
    pc_i440fx_machine_7_0_options(m);
    compat_props_add(m->compat_props, hw_compat_6_2, hw_compat_6_2_len);
    compat_props_add(m->compat_props, pc_compat_6_2, pc_compat_6_2_len);
}

static void pc_i440fx_machine_6_1_options(MachineClass *m)
{
    pc_i440fx_machine_6_2_options(m);
    compat_props_add(m->compat_props, hw_compat_6_1, hw_compat_6_1_len);
    compat_props_add(m->compat_props, pc_compat_6_1, pc_compat_6_1_len);
    m->smp_props.prefer_sockets = true;
}

static void pc_i440fx_machine_6_0_options(MachineClass *m)
{
    pc_i440fx_machine_6_1_options(m);
    compat_props_add(m->compat_props, hw_compat_6_0, hw_compat_6_0_len);
    compat_props_add(m->compat_props, pc_compat_6_0, pc_compat_6_0_len);
}

static void pc_i440fx_machine_5_2_options(MachineClass *m)
{
    pc_i440fx_machine_6_0_options(m);
    compat_props_add(m->compat_props, hw_compat_5_2, hw_compat_5_2_len);
    compat_props_add(m->compat_props, pc_compat_5_2, pc_compat_5_2_len);
}

static void pc_i440fx_machine_5_1_options(MachineClass *m)
{
    PCMachineClass *pcmc = PC_MACHINE_CLASS(m);

    pc_i440fx_machine_5_2_options(m);
    compat_props_add(m->compat_props, hw_compat_5_1, hw_compat_5_1_len);
    compat_props_add(m->compat_props, pc_compat_5_1, pc_compat_5_1_len);
    pcmc->kvmclock_create_always = false;
    pcmc->pci_root_uid = 1;
}

static void pc_i440fx_machine_5_0_options(MachineClass *m)
{
    pc_i440fx_machine_5_1_options(m);
    m->numa_mem_supported = true;
    compat_props_add(m->compat_props, hw_compat_5_0, hw_compat_5_0_len);
    compat_props_add(m->compat_props, pc_compat_5_0, pc_compat_5_0_len);
    m->auto_enable_numa_with_memdev = false;
}

static void pc_i440fx_machine_4_2_options(MachineClass *m)
{
    pc_i440fx_machine_5_0_options(m);
    compat_props_add(m->compat_props, hw_compat_4_2, hw_compat_4_2_len);
    compat_props_add(m->compat_props, pc_compat_4_2, pc_compat_4_2_len);
}

static void xenfv_machine_4_2_options(MachineClass *m)
{
    pc_i440fx_machine_4_2_options(m);
    m->desc = "Xen Fully-virtualized PC";
    m->max_cpus = HVM_MAX_VCPUS;
    m->default_machine_opts = "accel=xen,suppress-vmdesc=on";
}

DEFINE_PC_MACHINE(xenfv_4_2, "xenfv-4.2", pc_xen_hvm_init,
                  xenfv_machine_4_2_options);
#endif
