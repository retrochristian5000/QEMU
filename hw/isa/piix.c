/*
 * QEMU PIIX PCI ISA Bridge Emulation
 *
 * Copyright (c) 2006 Fabrice Bellard
 * Copyright (c) 2018 Hervé Poussineau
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
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/dma/i8257.h"
#include "piix-internal.h"
#include "hw/timer/i8254.h"
#include "hw/timer/i8254_internal.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/ide/piix.h"
#include "hw/intc/i8259.h"
#include "hw/isa/i8259_internal.h"
#include "hw/isa/isa.h"
#include "system/runstate.h"
#include "migration/vmstate.h"
#include "hw/acpi/acpi_aml_interface.h"

static void piix_request_i8259_irq(void *opaque, int irq, int level)
{
    PIIXState *s = opaque;
    qemu_set_irq(s->cpu_intr, level);
}

/* Intel 82371SB datasheet sections 2.2.3-2.2.7 and Table 2. */
#define PIIX3_COMMAND_FIXED (PCI_COMMAND_IO | PCI_COMMAND_MEMORY | \
                             PCI_COMMAND_MASTER)
#define PIIX3_COMMAND_WRITABLE (PCI_COMMAND_SPECIAL | PCI_COMMAND_SERR)
#define PIIX3_STATUS_W1C (PCI_STATUS_SIG_TARGET_ABORT | \
                          PCI_STATUS_REC_TARGET_ABORT | \
                          PCI_STATUS_REC_MASTER_ABORT | PCI_STATUS_SIG_SYSTEM_ERROR)

static void piix3_normalize_header(PCIDevice *dev)
{
    uint16_t cmd = pci_get_word(dev->config + PCI_COMMAND);
    uint16_t status = pci_get_word(dev->config + PCI_STATUS);

    pci_set_word(dev->config + PCI_COMMAND,
                 (cmd & PIIX3_COMMAND_WRITABLE) | PIIX3_COMMAND_FIXED);
    pci_set_word(dev->config + PCI_STATUS,
                 (status & PIIX3_STATUS_W1C) | PCI_STATUS_DEVSEL_MEDIUM);
    /* Function 0 has no BARs, subsystem IDs, ROM or interrupt line. */
    memset(dev->config + PCI_CACHE_LINE_SIZE, 0, 2);
    memset(dev->config + PCI_BIST, 0, 0x4c - PCI_BIST);
}

static void piix3_init_header(PCIDevice *dev)
{
    pci_set_word(dev->wmask + PCI_COMMAND, PIIX3_COMMAND_WRITABLE);
    pci_set_word(dev->w1cmask + PCI_STATUS, PIIX3_STATUS_W1C);
    memset(dev->wmask + PCI_CACHE_LINE_SIZE, 0, 2);
    memset(dev->wmask + PCI_BIST, 0, 0x4c - PCI_BIST);
    piix3_normalize_header(dev);
}

/*
 * Intel 290550-001, Table 2 and sections 2.2.8-2.2.24: the function 0
 * registers above 4Bh. Every byte not listed is reserved and reads 0.
 * "fixed" holds reserved bits whose documented default is non-zero.
 */
typedef struct PIIX3ConfigByte {
    uint8_t offset;
    uint8_t wmask;
    uint8_t w1cmask;
    uint8_t fixed;
} PIIX3ConfigByte;

static const PIIX3ConfigByte piix3_config_bytes[] = {
    { 0x4c, 0xff },                     /* IORT */
    { 0x4e, 0xf7 }, { 0x4f, 0x01 },     /* XBCS: 15:9 and 3 reserved */
    { 0x60, 0x8f }, { 0x61, 0x8f },     /* PIRQRC[A:D]: 6:4 reserved */
    { 0x62, 0x8f }, { 0x63, 0x8f },
    { 0x69, 0xfe },                     /* TOM: bit 0 reserved */
    { 0x6a, 0xd1 },                     /* MSTAT: NBRE, ESMIME, USBE, divisor */
    { 0x6b, 0x00, 0x80 },               /* MSTAT bit 15 is R/WC */
    { 0x70, 0xef },                     /* MBIRQ0; 71h is PIIX-only */
    { 0x76, 0x87, 0, 0x08 },            /* MBDMA: bit 3 reserved, default 1 */
    { 0x77, 0x87, 0, 0x08 },
    { 0x78, 0xff }, { 0x79, 0xff },     /* PCSC */
    { 0x80, 0x7f },                     /* APICBASE: bit 7 reserved */
    { 0x82, 0x0f },                     /* DLC: 7:4 reserved */
    { 0xa0, 0x1f },                     /* SMICNTL: 7:5 reserved */
    { 0xa2, 0xff }, { 0xa3, 0x01 },     /* SMIEN: 15:9 reserved */
    { 0xa4, 0xfb }, { 0xa5, 0xff },     /* SEE: 27:16 and 2 reserved */
    { 0xa7, 0xf0 },
    { 0xa8, 0xff },                     /* FTMR */
    { 0xaa, 0xff }, { 0xab, 0x01 },     /* SMIREQ: 15:9 reserved */
    { 0xac, 0xff },                     /* CTLTMR */
    { 0xae, 0xff },                     /* CTHTMR */
};

static void piix3_init_config_masks(PCIDevice *dev)
{
    memset(dev->wmask + 0x4c, 0, PCI_CONFIG_SPACE_SIZE - 0x4c);
    memset(dev->w1cmask + 0x4c, 0, PCI_CONFIG_SPACE_SIZE - 0x4c);
    for (size_t i = 0; i < ARRAY_SIZE(piix3_config_bytes); i++) {
        const PIIX3ConfigByte *b = &piix3_config_bytes[i];

        dev->wmask[b->offset] = b->wmask;
        dev->w1cmask[b->offset] = b->w1cmask;
    }
}

/* Drop reserved values left by older streams or by the shared reset. */
static void piix3_canonicalize_config(PCIDevice *dev)
{
    for (unsigned offset = 0x4c; offset < PCI_CONFIG_SPACE_SIZE; offset++) {
        dev->config[offset] &= dev->wmask[offset] | dev->w1cmask[offset];
    }
    for (size_t i = 0; i < ARRAY_SIZE(piix3_config_bytes); i++) {
        dev->config[piix3_config_bytes[i].offset] |=
            piix3_config_bytes[i].fixed;
    }
}

static bool piix3_strict_config(PIIXState *s)
{
    return s->strict_config_regs &&
           object_dynamic_cast(OBJECT(s), TYPE_PIIX3_DEVICE);
}

/* Intel 290550-001, sections 2.2.9 and 3.1.3. */
#define PIIX_XBCS           0x4e
#define PIIX_XBCS_LOWER     0x40
#define PIIX_XBCS_EXTENDED  0x80

static void piix3_update_bios_decode(PIIXState *s)
{
    uint8_t xbcs = s->dev.config[PIIX_XBCS];

    if (!s->bios_decode_wired) {
        return;
    }
    memory_region_transaction_begin();
    if (s->bios_decode_reset & PIIX_XBCS_LOWER) {
        memory_region_set_enabled(&s->bios_lower_high,
                                  !!(xbcs & PIIX_XBCS_LOWER));
        memory_region_set_enabled(&s->bios_lower_isa,
                                  !!(xbcs & PIIX_XBCS_LOWER));
    }
    if (s->bios_decode_reset & PIIX_XBCS_EXTENDED) {
        memory_region_set_enabled(&s->bios_extended,
                                  !!(xbcs & PIIX_XBCS_EXTENDED));
    }
    memory_region_transaction_commit();
}

static void piix3_bios_window(PIIXState *s, MemoryRegion *window,
                              MemoryRegion *pci_memory, MemoryRegion *bios,
                              const char *name, uint64_t offset,
                              uint64_t size, hwaddr base, int priority)
{
    memory_region_init_alias(window, OBJECT(s), name, bios, offset, size);
    memory_region_set_readonly(window, true);
    memory_region_add_subregion_overlap(pci_memory, base, window, priority);
}

/*
 * Split only conventional immutable ROM mappings. The original RAMBlock
 * remains the common backing store for every alias and the ROM loader.
 * Leave PAM mappings alone: the northbridge selects PCI or DRAM separately.
 */
void piix3_wire_bios_decode(PIIXState *s, MemoryRegion *pci_memory,
                            MemoryRegion *bios, MemoryRegion *isa_bios)
{
    uint64_t size = memory_region_size(bios);
    const uint64_t bank = 64 * KiB;

    if (!s->strict_bios_decode || s->bios_decode_wired ||
        !memory_region_is_mapped(bios) ||
        !memory_region_is_mapped(isa_bios) ||
        size < bank || size > 512 * KiB || size % bank) {
        return;
    }

    memory_region_transaction_begin();
    memory_region_del_subregion(pci_memory, bios);
    memory_region_del_subregion(pci_memory, isa_bios);

    /* The upper bank, including the CPU reset vector, is unconditional. */
    piix3_bios_window(s, &s->bios_upper_high, pci_memory, bios,
                      "piix3-bios-upper-high", size - bank, bank,
                      0xffff0000ULL, 0);
    piix3_bios_window(s, &s->bios_upper_isa, pci_memory, bios,
                      "piix3-bios-upper-isa", size - bank, bank,
                      0xf0000, 1);
    if (size >= 2 * bank) {
        piix3_bios_window(s, &s->bios_lower_high, pci_memory, bios,
                          "piix3-bios-lower-high", size - 2 * bank, bank,
                          0xfffe0000ULL, 0);
        piix3_bios_window(s, &s->bios_lower_isa, pci_memory, bios,
                          "piix3-bios-lower-isa", size - 2 * bank, bank,
                          0xe0000, 1);
        s->bios_decode_reset |= PIIX_XBCS_LOWER;
    }
    if (size > 2 * bank) {
        piix3_bios_window(s, &s->bios_extended, pci_memory, bios,
                          "piix3-bios-extended", 0, size - 2 * bank,
                          0x100000000ULL - size, 0);
        s->bios_decode_reset |= PIIX_XBCS_EXTENDED;
    }

    /*
     * Board compatibility policy, not the silicon reset value: the
     * existing large BIOS needs its populated banks before early POST.
     * Keep all installed banks accessible on boot and hardware reset.
     */
    s->bios_decode_wired = true;
    s->dev.config[PIIX_XBCS] |= s->bios_decode_reset;
    piix3_update_bios_decode(s);
    memory_region_transaction_commit();
}

static void piix_config_write(PCIDevice *dev, uint32_t address,
                              uint32_t val, int len)
{
    PIIXState *s = PIIX_PCI_DEVICE(dev);
    uint8_t old = dev->config[PIIX_XBCS];

    piix_write_config(dev, address, val, len);
    if ((old ^ dev->config[PIIX_XBCS]) &
        (PIIX_XBCS_LOWER | PIIX_XBCS_EXTENDED)) {
        piix3_update_bios_decode(s);
    }
}

static void piix_reset(DeviceState *dev)
{
    PIIXState *d = PIIX_PCI_DEVICE(dev);
    uint8_t *pci_conf = d->dev.config;
    uint16_t old_levels = piix_mirq0_irq_levels(d);
    bool old_irq0 = d->mirq0_secondary_ide && (d->isa_pin_levels & 1) &&
                    (pci_conf[PIIX_MBIRQ0] & PIIX_MBIRQ0_IRQ0_OUT);

    pci_conf[0x04] = 0x07; /* master, memory and I/O */
    pci_conf[0x05] = 0x00;
    pci_conf[0x06] = 0x00;
    pci_conf[0x07] = 0x02; /* PCI_status_devsel_medium */
    pci_conf[0x4c] = 0x4d;
    pci_conf[0x4e] = 0x03 | d->bios_decode_reset;
    piix3_update_bios_decode(d);
    pci_conf[0x4f] = 0x00;
    pci_conf[0x60] = 0x80;
    pci_conf[0x61] = 0x80;
    pci_conf[0x62] = 0x80;
    pci_conf[0x63] = 0x80;
    pci_conf[0x69] = 0x02;
    pci_conf[0x70] = 0x80;
    pci_conf[0x76] = 0x0c;
    pci_conf[0x77] = 0x0c;
    pci_conf[0x78] = 0x02;
    pci_conf[0x79] = 0x00;
    pci_conf[0x80] = 0x00;
    pci_conf[0x82] = 0x00;
    pci_conf[0xa0] = 0x08;
    pci_conf[0xa2] = 0x00;
    pci_conf[0xa3] = 0x00;
    pci_conf[0xa4] = 0x00;
    pci_conf[0xa5] = 0x00;
    pci_conf[0xa6] = 0x00;
    pci_conf[0xa7] = 0x00;
    pci_conf[0xa8] = 0x0f;
    pci_conf[0xaa] = 0x00;
    pci_conf[0xab] = 0x00;
    pci_conf[0xac] = 0x00;
    pci_conf[0xae] = 0x00;

    if (object_dynamic_cast(OBJECT(dev), TYPE_PIIX3_DEVICE)) {
        piix3_normalize_header(&d->dev);
    }
    if (piix3_strict_config(d)) {
        /*
         * MSTAT's register default is "undefined", but each PIIX3 bit
         * defaults to 0 except the SYSCLK strap, which this board leaves 0.
         */
        pci_set_word(pci_conf + 0x6a, 0);
        piix3_canonicalize_config(&d->dev);
    }

    d->pic_levels = 0;
    if (d->mirq0_secondary_ide) {
        d->mirq0_level = false;
        d->isa_pin_levels = 0;
        piix_mirq0_publish(d, old_levels, old_irq0);
    }
    d->rcr = 0;
    apm_reset(&d->native_apm);
}

static int piix_post_load(void *opaque, int version_id)
{
    PIIXState *s = opaque;

    if (object_dynamic_cast(OBJECT(s), TYPE_PIIX3_DEVICE)) {
        /* Older streams may have writable generic PCI header values. */
        piix3_normalize_header(&s->dev);
        pci_default_write_config(&s->dev, PCI_COMMAND,
                                 pci_get_word(s->dev.config + PCI_COMMAND), 2);
    }

    /*
     * Older streams could contain writes to reserved PIRQRC bits.
     * Canonicalize the register image before rebuilding the routing map.
     */
    for (int i = 0; i < PIIX_NUM_PIRQS; i++) {
        s->dev.config[PIIX_PIRQCA + i] &= 0x8f;
    }
    if (piix3_strict_config(s)) {
        piix3_canonicalize_config(&s->dev);
    }

    /*
     * Because the i8259 has not been deserialized yet, qemu_irq_raise
     * might bring the system to a different state than the saved one;
     * for example, the interrupt could be masked but the i8259 would
     * not know that yet and would trigger an interrupt in the CPU.
     *
     * Here, we update irq levels without raising the interrupt.
     * Interrupt state will be deserialized separately through the i8259.
     */
    piix_rebuild_irq_levels(s);
    piix3_update_bios_decode(s);
    return 0;
}

static int piix4_post_load(void *opaque, int version_id)
{
    PIIXState *s = opaque;

    if (version_id == 2) {
        s->rcr = 0;
    }

    return piix_post_load(opaque, version_id);
}

static int piix3_pre_save(void *opaque)
{
    int i;
    PIIXState *piix3 = opaque;

    for (i = 0; i < ARRAY_SIZE(piix3->pci_irq_levels_vmstate); i++) {
        piix3->pci_irq_levels_vmstate[i] =
            pci_bus_get_irq_level(pci_get_bus(&piix3->dev), i);
    }

    return 0;
}

static bool piix3_rcr_needed(void *opaque)
{
    PIIXState *piix3 = opaque;

    return (piix3->rcr != 0);
}

static const VMStateDescription vmstate_piix3_rcr = {
    .name = "PIIX3/rcr",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = piix3_rcr_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(rcr, PIIXState),
        VMSTATE_END_OF_LIST()
    }
};

static bool piix3_native_apm_active(PIIXState *s)
{
    return s->native_apm_enabled && !s->has_acpi &&
           object_dynamic_cast(OBJECT(s), TYPE_PIIX3_DEVICE);
}

static bool piix3_native_apm_needed(void *opaque)
{
    return piix3_native_apm_active(opaque);
}

static const VMStateDescription vmstate_piix3_native_apm = {
    .name = "PIIX3/native-apm",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = piix3_native_apm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(native_apm, PIIXState, 1, vmstate_apm, APMState),
        VMSTATE_END_OF_LIST()
    }
};

static bool piix3_mirq0_needed(void *opaque)
{
    PIIXState *s = opaque;

    return s->mirq0_secondary_ide;
}

static const VMStateDescription vmstate_piix3_mirq0 = {
    .name = "PIIX3/mirq0",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = piix3_mirq0_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(mirq0_level, PIIXState),
        VMSTATE_UINT16(isa_pin_levels, PIIXState),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_piix3 = {
    .name = "PIIX3",
    .version_id = 3,
    .minimum_version_id = 2,
    .post_load = piix_post_load,
    .pre_save = piix3_pre_save,
    .fields = (const VMStateField[]) {
        VMSTATE_PCI_DEVICE(dev, PIIXState),
        VMSTATE_INT32_ARRAY_V(pci_irq_levels_vmstate, PIIXState,
                              PIIX_NUM_PIRQS, 3),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_piix3_rcr,
        &vmstate_piix3_native_apm,
        &vmstate_piix3_mirq0,
        NULL
    }
};

static const VMStateDescription vmstate_piix4 = {
    .name = "PIIX4",
    .version_id = 3,
    .minimum_version_id = 2,
    .post_load = piix4_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_PCI_DEVICE(dev, PIIXState),
        VMSTATE_UINT8_V(rcr, PIIXState, 3),
        VMSTATE_END_OF_LIST()
    }
};

static void rcr_write(void *opaque, hwaddr addr, uint64_t val, unsigned len)
{
    PIIXState *d = opaque;

    /*
     * Intel 290550-001, section 2.5.4.3: RCPU is a command strobe,
     * not readable state. SRST selects INIT or a board-wide reset
     * (CPURST, PCIRST# and RSTDRV).
     * Preserve the historical behavior on unwired/compatibility boards.
     */
    if (d->strict_reset_control && d->cpu_init &&
        object_dynamic_cast(OBJECT(d), TYPE_PIIX3_DEVICE)) {
        d->rcr = val & 2;
        if (val & 4) {
            if (d->rcr) {
                qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
            } else {
                qemu_irq_pulse(d->cpu_init);
            }
        }
        return;
    }
    if (val & 4) {
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        return;
    }
    d->rcr = val & 2; /* keep System Reset type only */
}

static uint64_t rcr_read(void *opaque, hwaddr addr, unsigned len)
{
    PIIXState *d = opaque;

    return d->rcr;
}

static const MemoryRegionOps rcr_ops = {
    .read = rcr_read,
    .write = rcr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static void pci_piix_realize(PCIDevice *dev, const char *uhci_type,
                             Error **errp)
{
    PIIXState *d = PIIX_PCI_DEVICE(dev);
    PCIBus *pci_bus = pci_get_bus(dev);
    ISABus *isa_bus;
    uint32_t irq;

    isa_bus = isa_bus_new(DEVICE(d), pci_address_space(dev),
                          pci_address_space_io(dev), errp);
    if (!isa_bus) {
        return;
    }

    memory_region_init_io(&d->rcr_mem, OBJECT(dev), &rcr_ops, d,
                          "piix-reset-control", 1);
    memory_region_add_subregion_overlap(pci_address_space_io(dev),
                                        PIIX_RCR_IOPORT, &d->rcr_mem, 1);

    /* PIC */
    if (d->has_pic) {
        qemu_irq *i8259;

        qemu_init_irq_child(OBJECT(dev), "i8259-irq", &d->i8259_irq,
                            piix_request_i8259_irq, d, 0);
        i8259 = i8259_init(isa_bus, &d->i8259_irq);

        for (size_t i = 0; i < ISA_NUM_IRQS; i++) {
            d->isa_irqs_in[i] = i8259[i];
        }

        g_free(i8259);

        qdev_init_gpio_out_named(DEVICE(dev), &d->cpu_intr, "intr", 1);
    }

    if (d->mirq0_secondary_ide) {
        piix_mirq0_init(d, isa_bus);
    } else {
        isa_bus_register_input_irqs(isa_bus, d->isa_irqs_in);
    }

    /* PIT */
    if (d->has_pit) {
        i8254_pit_init(isa_bus, 0x40, 0, NULL);
    }

    if (d->chipset_dma) {
        piix_82c37_dma_init(OBJECT(dev), isa_bus);
    } else {
        i8257_dma_init(OBJECT(dev), isa_bus, false);
    }

    /* RTC */
    qdev_prop_set_int32(DEVICE(&d->rtc), "base_year", 2000);
    if (!qdev_realize(DEVICE(&d->rtc), BUS(isa_bus), errp)) {
        return;
    }
    irq = object_property_get_uint(OBJECT(&d->rtc), "irq", &error_fatal);
    isa_connect_gpio_out(ISA_DEVICE(&d->rtc), 0, irq);

    /* IDE */
    if (d->has_ide) {
        qdev_prop_set_int32(DEVICE(&d->ide), "addr", dev->devfn + 1);
        if (!qdev_realize(DEVICE(&d->ide), BUS(pci_bus), errp)) {
            return;
        }
    } else {
        /*
         * instance_init always creates function 1. Without IDE it is
         * never realized, so drop it: an unrealized child left in the
         * tree aborts qdev_machine_creation_done().
         */
        object_unparent(OBJECT(&d->ide));
    }

    /* USB */
    if (d->has_usb) {
        object_initialize_child(OBJECT(dev), "uhci", &d->uhci, uhci_type);
        qdev_prop_set_int32(DEVICE(&d->uhci), "addr", dev->devfn + 2);
        if (!qdev_realize(DEVICE(&d->uhci), BUS(pci_bus), errp)) {
            return;
        }
    }

    /*
     * Intel 290550-002 sections 2.6.1-2.6.2: PIIX3 owns B2h/B3h
     * even without the later PCI power-management function.
     * Reuse the two byte latches, but do not yet synthesize SMI or STPCLK.
     * Never decode these ports twice with the PIIX4 PM extension.
     */
    if (piix3_native_apm_active(d)) {
        apm_init(dev, &d->native_apm, NULL, NULL);
    }

    /* Power Management */
    if (d->has_acpi) {
        object_initialize_child(OBJECT(d), "pm", &d->pm, TYPE_PIIX4_PM);
        qdev_prop_set_int32(DEVICE(&d->pm), "addr", dev->devfn + 3);
        qdev_prop_set_uint32(DEVICE(&d->pm), "smb_io_base", d->smb_io_base);
        qdev_prop_set_bit(DEVICE(&d->pm), "has-smbus", d->has_smbus);
        qdev_prop_set_bit(DEVICE(&d->pm), "smm-enabled", d->smm_enabled);
        if (!qdev_realize(DEVICE(&d->pm), BUS(pci_bus), errp)) {
            return;
        }
        qdev_connect_gpio_out(DEVICE(&d->pm), 0,
                              isa_bus_get_irq(isa_bus, 9));
    }

    /* PIRQRC[6:4] are reserved on PIIX3 and PIIX4. */
    memset(dev->wmask + PIIX_PIRQCA, 0x8f, PIIX_NUM_PIRQS);
    if (d->mirq0_secondary_ide) {
        dev->wmask[PIIX_MBIRQ0] = 0xef;
    }

    pci_bus_irqs(pci_bus, piix_set_pci_irq, d, PIIX_NUM_PIRQS);
    pci_bus_set_route_irq_fn(pci_bus, piix_route_intx_pin_to_irq);
}

/*
 * The AT interrupt controller is one logical PnP device made up of two
 * PICs. Describe only the standard pair actually present on this bus.
 */
static void piix_build_pic_aml(BusState *bus, Aml *scope)
{
    BusChild *kid;
    bool master = false;
    bool slave = false;
    bool master_aliases = false, slave_aliases = false;
    Aml *dev;
    Aml *crs;

    QTAILQ_FOREACH(kid, &bus->children, sibling) {
        DeviceState *child = DEVICE(kid->child);
        PICCommonState *pic;

        if (!child->realized ||
            !object_dynamic_cast(OBJECT(child), TYPE_PIC_COMMON)) {
            continue;
        }
        pic = PIC_COMMON(child);
        if (pic->master && pic->iobase == 0x20 && pic->elcr_addr == 0x4d0) {
            master = true;
            master_aliases = pic->piix3_aliases;
        } else if (!pic->master && pic->iobase == 0xa0 &&
                   pic->elcr_addr == 0x4d1) {
            slave = true;
            slave_aliases = pic->piix3_aliases;
        }
    }
    if (!master || !slave) {
        return;
    }

    dev = aml_device("PIC");
    aml_append(dev, aml_name_decl("_HID", aml_eisaid("PNP0000")));
    aml_append(dev, aml_name_decl("_STA", aml_int(0x0f)));
    crs = aml_resource_template();
    aml_append(crs, aml_io(AML_DECODE16, 0x20, 0x20, 1, 2));
    aml_append(crs, aml_io(AML_DECODE16, 0xa0, 0xa0, 1, 2));
    for (unsigned int offset = 4; offset < 32; offset += 4) {
        if (master_aliases) {
            aml_append(crs, aml_io(AML_DECODE16, 0x20 + offset,
                                   0x20 + offset, 1, 2));
        }
        if (slave_aliases) {
            aml_append(crs, aml_io(AML_DECODE16, 0xa0 + offset,
                                   0xa0 + offset, 1, 2));
        }
    }
    aml_append(crs, aml_io(AML_DECODE16, 0x4d0, 0x4d0, 1, 2));
    aml_append(crs, aml_irq_no_flags(2));
    aml_append(dev, aml_name_decl("_CRS", crs));
    aml_append(scope, dev);
}

/* Fixed AT motherboard resources, not ISA expansion-card assignments.
 * Use the realized controller inventory, matching the PnP BIOS layout. */
static void piix_build_dma_pit_aml(BusState *bus, Aml *scope)
{
    BusChild *kid;
    bool low = false, high = false, timer = false;
    Aml *dev, *crs;

    QTAILQ_FOREACH(kid, &bus->children, sibling) {
        DeviceState *child = DEVICE(kid->child);
        Object *obj = OBJECT(child);

        if (!child->realized) {
            continue;
        }
        if (object_dynamic_cast(obj, TYPE_PIIX_82C37)) {
            I8257State *dma = I8257(obj);

            if (dma->pageh_base == -1) {
                low |= dma->base == 0 && dma->page_base == 0x80 &&
                       dma->dshift == 0;
                high |= dma->base == 0xc0 && dma->page_base == 0x88 &&
                        dma->dshift == 1;
            }
        } else if (object_dynamic_cast(obj, TYPE_INTEL_8254)) {
            timer |= PIT_COMMON(obj)->iobase == 0x40;
        }
    }

    if (low && high) {
        dev = aml_device("DMA0");
        aml_append(dev, aml_name_decl("_HID", aml_eisaid("PNP0200")));
        aml_append(dev, aml_name_decl("_STA", aml_int(0x0f)));
        crs = aml_resource_template();
        aml_append(crs, aml_io(AML_DECODE16, 0x00, 0x00, 1, 16));
        aml_append(crs, aml_io(AML_DECODE16, 0x81, 0x81, 1, 3));
        aml_append(crs, aml_io(AML_DECODE16, 0x87, 0x87, 1, 1));
        aml_append(crs, aml_io(AML_DECODE16, 0x89, 0x89, 1, 3));
        aml_append(crs, aml_io(AML_DECODE16, 0x8f, 0x8f, 1, 1));
        aml_append(crs, aml_io(AML_DECODE16, 0xc0, 0xc0, 1, 32));
        /* Channel 4 is the cascade, not a peripheral DMA allocation. */
        aml_append(crs, aml_dma(AML_COMPATIBILITY, AML_NOTBUSMASTER,
                                AML_TRANSFER16, 4));
        aml_append(dev, aml_name_decl("_CRS", crs));
        aml_append(scope, dev);
    }
    if (timer) {
        dev = aml_device("TMR");
        aml_append(dev, aml_name_decl("_HID", aml_eisaid("PNP0100")));
        aml_append(dev, aml_name_decl("_STA", aml_int(0x0f)));
        crs = aml_resource_template();
        aml_append(crs, aml_io(AML_DECODE16, 0x40, 0x40, 1, 4));
        aml_append(crs, aml_irq_no_flags(0));
        aml_append(dev, aml_name_decl("_CRS", crs));
        aml_append(scope, dev);
    }
}

static void build_pci_isa_aml(AcpiDevAmlIf *adev, Aml *scope)
{
    Aml *field;
    Aml *sb_scope = aml_scope("\\_SB");
    BusState *bus = qdev_get_child_bus(DEVICE(adev), "isa.0");

    /* PIIX PCI to ISA irq remapping */
    aml_append(scope, aml_operation_region("P40C", AML_PCI_CONFIG,
                                           aml_int(0x60), 0x04));
    /* Fields declarion has to happen *after* operation region */
    field = aml_field("PCI0.S08.P40C", AML_BYTE_ACC, AML_NOLOCK, AML_PRESERVE);
    aml_append(field, aml_named_field("PRQ0", 8));
    aml_append(field, aml_named_field("PRQ1", 8));
    aml_append(field, aml_named_field("PRQ2", 8));
    aml_append(field, aml_named_field("PRQ3", 8));
    aml_append(sb_scope, field);
    aml_append(scope, sb_scope);

    piix_build_pic_aml(bus, scope);
    if (PIIX_PCI_DEVICE(adev)->chipset_dma) {
        piix_build_dma_pit_aml(bus, scope);
    }
    qbus_build_aml(bus, scope);
}

static void pci_piix_init(Object *obj)
{
    PIIXState *d = PIIX_PCI_DEVICE(obj);

    qdev_init_gpio_out_named(DEVICE(obj), d->isa_irqs_in, "isa-irqs",
                             ISA_NUM_IRQS);
    qdev_init_gpio_out_named(DEVICE(obj), &d->cpu_init, "cpu-init", 1);

    object_initialize_child(obj, "rtc", &d->rtc, TYPE_MC146818_RTC);
}

static const Property pci_piix_props[] = {
    DEFINE_PROP_UINT32("smb_io_base", PIIXState, smb_io_base, 0),
    DEFINE_PROP_BOOL("has-acpi", PIIXState, has_acpi, true),
    DEFINE_PROP_BOOL("native-apm", PIIXState, native_apm_enabled, false),
    DEFINE_PROP_BOOL("has-smbus", PIIXState, has_smbus, true),
    DEFINE_PROP_BOOL("has-pic", PIIXState, has_pic, true),
    DEFINE_PROP_BOOL("has-pit", PIIXState, has_pit, true),
    DEFINE_PROP_BOOL("chipset-dma", PIIXState, chipset_dma, false),
    DEFINE_PROP_BOOL("has-usb", PIIXState, has_usb, true),
    DEFINE_PROP_BOOL("has-ide", PIIXState, has_ide, true),
    DEFINE_PROP_BOOL("smm-enabled", PIIXState, smm_enabled, false),
    DEFINE_PROP_BOOL("strict-bios-decode", PIIXState, strict_bios_decode, false),
    DEFINE_PROP_BOOL("strict-reset-control", PIIXState, strict_reset_control, false),
    /* Only PIIX3 implements this register map; PIIX4 ignores the flag. */
    DEFINE_PROP_BOOL("strict-config-regs", PIIXState, strict_config_regs,
                     false),
};

static void pci_piix_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);
    AcpiDevAmlIfClass *adevc = ACPI_DEV_AML_IF_CLASS(klass);

    k->config_write = piix_config_write;
    device_class_set_legacy_reset(dc, piix_reset);
    dc->desc        = "ISA bridge";
    dc->hotpluggable   = false;
    k->vendor_id    = PCI_VENDOR_ID_INTEL;
    k->class_id     = PCI_CLASS_BRIDGE_ISA;
    /*
     * Reason: part of PIIX southbridge, needs to be wired up by e.g.
     * pc_piix.c's pc_init1()
     */
    dc->user_creatable = false;
    device_class_set_props(dc, pci_piix_props);
    adevc->build_dev_aml = build_pci_isa_aml;
}

static const TypeInfo piix_pci_type_info = {
    .name = TYPE_PIIX_PCI_DEVICE,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(PIIXState),
    .instance_init = pci_piix_init,
    .abstract = true,
    .class_init = pci_piix_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { TYPE_ACPI_DEV_AML_IF },
        { },
    },
};

static void piix3_realize(PCIDevice *dev, Error **errp)
{
    ERRP_GUARD();

    piix3_init_header(dev);
    pci_piix_realize(dev, TYPE_PIIX3_USB_UHCI, errp);
    if (*errp) {
        return;
    }
    if (piix3_strict_config(PIIX_PCI_DEVICE(dev))) {
        piix3_init_config_masks(dev);
        piix3_canonicalize_config(dev);
    }
}

static void piix3_init(Object *obj)
{
    PIIXState *d = PIIX_PCI_DEVICE(obj);

    object_initialize_child(obj, "ide", &d->ide, TYPE_PIIX3_IDE);
}

static const Property piix3_pin_props[] = {
    DEFINE_PROP_BOOL("mirq0-secondary-ide", PIIXState,
                     mirq0_secondary_ide, false),
};

static void piix3_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = piix3_realize;
    device_class_set_props(dc, piix3_pin_props);
    /* 82371SB PIIX3 PCI-to-ISA bridge (Step A1) */
    k->device_id = PCI_DEVICE_ID_INTEL_82371SB_0;
    dc->desc = "Intel 82371SB PIIX3 PCI-to-ISA bridge";
    dc->vmsd = &vmstate_piix3;
}

static const TypeInfo piix3_info = {
    .name          = TYPE_PIIX3_DEVICE,
    .parent        = TYPE_PIIX_PCI_DEVICE,
    .instance_init = piix3_init,
    .class_init    = piix3_class_init,
};

static void piix4_realize(PCIDevice *dev, Error **errp)
{
    pci_piix_realize(dev, TYPE_PIIX4_USB_UHCI, errp);
}

static void piix4_init(Object *obj)
{
    PIIXState *s = PIIX_PCI_DEVICE(obj);

    object_initialize_child(obj, "ide", &s->ide, TYPE_PIIX4_IDE);
}

static void piix4_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = piix4_realize;
    k->device_id = PCI_DEVICE_ID_INTEL_82371AB_0;
    dc->desc = "Intel 82371AB PIIX4 PCI-to-ISA bridge";
    dc->vmsd = &vmstate_piix4;
}

static const TypeInfo piix4_info = {
    .name          = TYPE_PIIX4_PCI_DEVICE,
    .parent        = TYPE_PIIX_PCI_DEVICE,
    .instance_init = piix4_init,
    .class_init    = piix4_class_init,
};

static void piix3_register_types(void)
{
    type_register_static(&piix_pci_type_info);
    type_register_static(&piix3_info);
    type_register_static(&piix4_info);
}

type_init(piix3_register_types)
