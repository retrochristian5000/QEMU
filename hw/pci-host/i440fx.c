/*
 * QEMU i440FX PCI Bridge Emulation
 *
 * Copyright (c) 2006 Fabrice Bellard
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
#include "qemu/range.h"
#include "hw/i386/pc.h"
#include "hw/core/boards.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_host.h"
#include "hw/pci-host/i440fx.h"
#include "hw/pci-host/i82442fx.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "qapi/visitor.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "qom/object.h"

/*
 * I440FX chipset data sheet.
 * https://wiki.qemu.org/File:29054901.pdf
 */

OBJECT_DECLARE_SIMPLE_TYPE(I440FXState, I440FX_PCI_HOST_BRIDGE)

struct I440FXState {
    PCIHostState parent_obj;

    MemoryRegion *system_memory;
    MemoryRegion *io_memory;
    MemoryRegion *pci_address_space;
    MemoryRegion *ram_memory;
    Range pci_hole;
    uint64_t below_4g_mem_size;
    uint64_t above_4g_mem_size;
    uint64_t pci_hole64_size;
    bool pci_hole64_fix;
    bool strict_confadd;
    bool pam_spaces_initialized;
    AddressSpace pam_ram_as;
    AddressSpace pam_pci_as;

    char *pci_type;
};

#define I440FX_PMCCFG_LO 0x50
#define I440FX_PMCCFG_HI 0x51
#define I440FX_PMCCFG_ELME 0x40 /* PC8: RAS6#/RAS7# enabled */
#define I440FX_PMCCFG_IOQD 0x04 /* A7# high: four-entry queue */
#define I440FX_PMCCFG_LO_RW 0x70
#define I440FX_PMCCFG_HI_RW 0x80
#define I440FX_HFS_60   0x01
#define I440FX_HFS_66   0x02
#define I440FX_DETURBO  0x52
#define I440FX_DBC      0x53
#define I440FX_AXC      0x54
#define I440FX_AXC_MASK 0x82
#define I440FX_DRT      0x55
#define I440FX_DRAMC    0x57
#define I440FX_DRAMC_MASK 0x77
#define I440FX_DRAMC_DRR  0x07
#define I440FX_DRAMC_DRR_DISABLED 0
#define I440FX_DRAMC_DRR_NORMAL   1
#define I440FX_DRAMC_DRR_FAST     7
#define I440FX_DRAMT    0x58
#define I440FX_PAM      0x59
#define I440FX_PAM_SIZE 7
#define I440FX_DRB      0x60
#define I440FX_DRB_COUNT 8
#define I440FX_FDHC     0x68
#define I440FX_FDHC_HEN 0xc0
#define I440FX_MTT      0x70
#define I440FX_CLT      0x71
#define I440FX_SMRAM    0x72
#define I440FX_ERRCMD   0x90
#define I440FX_ERRSTS   0x91
#define I440FX_ERRCMD_MASK 0x1b
#define I440FX_ERRSTS_W1C  0x11

/* Keep it 2G to comply with older win32 guests */
#define I440FX_PCI_HOST_HOLE64_SIZE_DEFAULT (1ULL << 31)

/* Older coreboot versions (4.0 and older) use the real DRAMC offset
 * as a QEMU-specific RAM-size handoff. Keep it only for compatibility.
 */
#define I440FX_COREBOOT_RAM_SIZE 0x57

/*
 * Intel 290549-001, sections 3.2.8, 3.2.12-14, 3.2.17, 3.2.21-22.
 * These fields provide configuration readback, not cycle-accurate timing.
 */
static void i440fx_reset_timing_config(PCIDevice *dev)
{
    dev->config[PCI_LATENCY_TIMER] = 0x00;
    dev->config[I440FX_DETURBO] = 0;
    dev->config[I440FX_DBC] = 0x80;
    i82442fx_set_dbc(I440FX_PCI_DEVICE(dev)->dbx, 0x80);
    dev->config[I440FX_AXC] = 0;
    dev->config[I440FX_DRAMT] = 0x10;
    dev->config[I440FX_MTT] = 0x00;
    dev->config[I440FX_CLT] = 0x10;
}

/*
 * Intel 290549-001, Table 1. These offsets are reserved on the
 * 82441FX, not generic writable PCI configuration storage.
 * Leave implemented registers (including the legacy coreboot 57h
 * handoff) alone. Do not apply FX masks to related BX or IGD types.
 */
/*
 * Intel 290549-001 sections 3.2.4-3.2.5: PMC is not a generic
 * endpoint. BME and MAE are fixed high; IOAE and INTx disable are
 * reserved. Only parity and SERR enables are writable.
 */
static void i440fx_reset_pci_header(PCIDevice *dev)
{
    pci_set_word(dev->wmask + PCI_COMMAND, 0x0140);
    pci_set_word(dev->w1cmask + PCI_COMMAND, 0);
    pci_set_word(dev->wmask + PCI_STATUS, 0);
    pci_set_word(dev->w1cmask + PCI_STATUS, 0xf900);
    pci_set_word(dev->config + PCI_COMMAND, 0x0006);
    pci_set_word(dev->config + PCI_STATUS, 0x0280);
}

static void i440fx_clear_reserved_config(PCIDevice *dev)
{
    static const struct {
        uint8_t start;
        uint8_t end;
    } reserved[] = {
        { 0x0c, 0x0c },
        { 0x10, 0x4f },
        { 0x69, 0x6f },
        { 0x73, 0x8f },
        { 0x92, 0x92 },
        { 0x94, 0xff },
    };

    for (size_t i = 0; i < ARRAY_SIZE(reserved); i++) {
        unsigned start = reserved[i].start;
        unsigned size = reserved[i].end - start + 1;

        memset(dev->config + start, 0, size);
        memset(dev->wmask + start, 0, size);
        memset(dev->w1cmask + start, 0, size);
    }

    /*
     * Intel 290549-001, section 3.2.18, Tables 2 and 3.
     * PAM0 has only the high-nibble BIOS RE/WE bits; PAM1-6
     * have two RE/WE pairs. Reserved bits are not storage.
     * Also normalize configuration restored from older strict models.
     */
    for (unsigned i = 0; i < I440FX_PAM_SIZE; i++) {
        unsigned reg = I440FX_PAM + i;
        uint8_t mask = i == 0 ? PAM_ATTR_MASK << 4 :
                                (PAM_ATTR_MASK << 4) | PAM_ATTR_MASK;

        dev->config[reg] &= mask;
        dev->wmask[reg] = mask;
        dev->w1cmask[reg] = 0;
    }
}

static bool i440fx_is_native(PCIDevice *dev)
{
    return object_get_class(OBJECT(dev)) ==
           object_class_by_name(TYPE_I440FX_PCI_DEVICE);
}

/* Intel 290549-001, section 3.2.23. Keep the FX policy separate
 * from derivatives and compatibility profiles. */
static bool i440fx_strict_smram(PCII440FXState *s)
{
    return s->strict_smram && i440fx_is_native(PCI_DEVICE(s));
}

static bool i440fx_strict_dram_config(PCII440FXState *s)
{
    return s->strict_dram_config && i440fx_is_native(PCI_DEVICE(s));
}

/* Micron 4 Meg x 4 FPM (B1/A1) and EDO (E8/E9) datasheets.
 * The 2K and 4K refresh variants have distinct address geometries. */
static const struct {
    const char *name;
    uint8_t row_bits, col_bits, dq_bits, type;
} i440fx_dram_chips[] = {
    { "mt4c4m4b1", 11, 11, 4, 0 },
    { "mt4c4m4a1", 12, 10, 4, 0 },
    { "mt4c4m4e8", 11, 11, 4, 1 },
    { "mt4c4m4e9", 12, 10, 4, 1 },
};

/*
 * Intel 290549-001, sections 3.2.15-17 and 3.2.19.
 * DRT selects FPM, EDO, BEDO or empty independently for each row.
 * Expose configured row types only when installed RAM is representable.
 * DRB stays fixed until programmable row decoding is implemented.
 */
static bool i440fx_dram_layout(PCII440FXState *s, uint64_t ram,
                              uint8_t *drb, uint16_t *drt)
{
    unsigned boundary = 0;
    uint64_t chip_row = 0;
    unsigned chip_type = 0;
    uint16_t row_types = s->dram_row_types;

    if (s->dram_chip) {
        if (row_types) {
            return false;
        }
        for (unsigned i = 0; i < ARRAY_SIZE(i440fx_dram_chips); i++) {
            if (!strcmp(s->dram_chip, i440fx_dram_chips[i].name)) {
                unsigned bits = i440fx_dram_chips[i].row_bits +
                                i440fx_dram_chips[i].col_bits;
                unsigned dq = i440fx_dram_chips[i].dq_bits;
                uint64_t chip_bytes = (1ULL << bits) * dq / 8;

                /* One fully populated 64-bit data row, excluding ECC. */
                chip_row = chip_bytes * (64 / dq);
                chip_type = i440fx_dram_chips[i].type;
                break;
            }
        }
        if (!chip_row || ram % chip_row ||
            ram / chip_row > I440FX_DRB_COUNT) {
            return false;
        }
    }

    if (!ram || ram > GiB || ram % (8 * MiB)) {
        return false;
    }

    *drt = 0;
    for (unsigned i = 0; i < I440FX_DRB_COUNT; i++) {
        uint64_t row = chip_row ? chip_row : 128 * MiB;

        if (!chip_row) {
            while (row > ram && row > 8 * MiB) {
                row /= 2;
            }
        }
        unsigned type = chip_row && ram ? chip_type :
                        (row_types >> (2 * i)) & 3;

        if (ram) {
            if (type == 3) {
                return false;
            }
            *drt |= type << (2 * i);
            ram -= row;
            boundary += row / (8 * MiB);
        } else {
            if (type) {
                return false;
            }
            *drt |= 3u << (2 * i);
        }
        drb[i] = boundary;
    }
    return ram == 0;
}

/*
 * Intel 290549-001, sections 2.1.8 and 3.2.11.
 * PC8 is strapped high on this eight-row virtual board, so the
 * multiplexed outputs select RAS6#/RAS7#, not MAB[1:0].
 * A7# is electrically high at reset (IOQD=1); PC[3:2] selects HFS.
 * These are board constants, not guest-controlled pins. IOQD describes
 * the selected strap, not an implementation of bus queue timing.
 * Preserve software-controlled bits and clear reserved bits.
 */
static void i440fx_apply_board_straps(PCIDevice *dev)
{
    PCII440FXState *s = I440FX_PCI_DEVICE(dev);

    dev->config[I440FX_PMCCFG_LO] =
        (dev->config[I440FX_PMCCFG_LO] & I440FX_PMCCFG_LO_RW) |
        I440FX_PMCCFG_IOQD;
    dev->config[I440FX_PMCCFG_HI] =
        (dev->config[I440FX_PMCCFG_HI] & I440FX_PMCCFG_HI_RW) |
        I440FX_PMCCFG_ELME |
        (s->host_bus_66mhz ? I440FX_HFS_66 : I440FX_HFS_60);
}

/* Reserved rate encodings have undefined hardware behavior. Retain their
 * config readback, diagnose them, and do not invent memory corruption.
 * Refresh timing/arbitration itself is not yet simulated.
 */
static void i440fx_dramc_changed(PCIDevice *dev, uint8_t old)
{
    uint8_t rate = dev->config[I440FX_DRAMC] & I440FX_DRAMC_DRR;

    if (rate == (old & I440FX_DRAMC_DRR)) {
        return;
    }
    if (rate != I440FX_DRAMC_DRR_DISABLED &&
        rate != I440FX_DRAMC_DRR_NORMAL &&
        rate != I440FX_DRAMC_DRR_FAST) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "i440FX: reserved DRAMC refresh rate %u\n", rate);
    }
}

static void i440fx_reset_dram_config(PCIDevice *dev)
{
    uint8_t drb[I440FX_DRB_COUNT];
    uint16_t drt;

    i440fx_apply_board_straps(dev);
    dev->config[I440FX_DRAMC] = I440FX_DRAMC_DRR_NORMAL;
    dev->config[I440FX_DRAMT] = 0x10;
    PCII440FXState *s = I440FX_PCI_DEVICE(dev);
    if (i440fx_dram_layout(s, MACHINE(qdev_get_machine())->ram_size,
                           drb, &drt)) {
        memcpy(dev->config + I440FX_DRB, drb, sizeof(drb));
        pci_set_word(dev->config + I440FX_DRT, drt);
    } else {
        /* Virtual RAM sizes outside the physical FX layout retain legacy DRB. */
        pci_set_word(dev->config + I440FX_DRT, 0);
    }
}

static bool i440fx_strict_fixed_dram_hole(PCII440FXState *s)
{
    return s->strict_fixed_dram_hole && i440fx_is_native(PCI_DEVICE(s));
}

/* Intel 290549-001, section 3.2.20. Reserved HEN=3 selects no hole. */
static void i440fx_update_fixed_dram_hole(PCII440FXState *s)
{
    unsigned hen = (PCI_DEVICE(s)->config[I440FX_FDHC] & I440FX_FDHC_HEN) >> 6;

    for (unsigned i = 0; i < ARRAY_SIZE(s->fixed_dram_hole); i++) {
        memory_region_set_enabled(&s->fixed_dram_hole[i], hen == i + 1);
    }
}

static uint8_t i440fx_smram_normalize(uint8_t old, uint8_t value)
{
    value &= SMRAM_D_OPEN | SMRAM_D_CLS | SMRAM_D_LCK | SMRAM_G_SMRAME;
    value |= SMRAM_C_BASE_SEG;
    if ((old | value) & SMRAM_D_LCK) {
        value |= SMRAM_D_LCK;
        value &= ~SMRAM_D_OPEN;
    }
    return value;
}

static bool i440fx_error_reporting(PCII440FXState *s)
{
    return s->strict_error_reporting && i440fx_is_native(PCI_DEVICE(s));
}

static void i440fx_signal_serr(PCII440FXState *s, unsigned enable)
{
    PCIDevice *dev = PCI_DEVICE(s);

    if (!(pci_get_word(dev->config + PCI_COMMAND) & PCI_COMMAND_SERR) ||
        !(dev->config[I440FX_ERRCMD] & enable)) {
        return;
    }
    pci_word_test_and_set_mask(dev->config + PCI_STATUS,
                               PCI_STATUS_SIG_SYSTEM_ERROR);
    /* Logical assertion represents the active-low PCI SERR# pulse. */
    qemu_irq_pulse(s->serr_out);
}

/*
 * DBX has already detected an error and supplied the row and severity.
 * GPIOs 0-7 are correctable errors, 8-15 uncorrectable errors.
 * Preserve the first row until software clears that class's flag.
 */
static void i440fx_dbx_error(void *opaque, int n, int level)
{
    PCII440FXState *s = opaque;
    PCIDevice *dev = PCI_DEVICE(s);
    unsigned flag = n < 8 ? 1 : 0x10;
    unsigned shift = n < 8 ? 1 : 5;
    uint8_t *status = &dev->config[I440FX_ERRSTS];

    if (!level || !i440fx_error_reporting(s) || (*status & flag)) {
        return;
    }
    *status = (*status & ~(7 << shift)) | ((n & 7) << shift) | flag;
    i440fx_signal_serr(s, n < 8 ? 1 : 2);
}

/* Already detected host-initiated PCI target abort or PERR# event. */
static void i440fx_pci_error(void *opaque, int n, int level)
{
    PCII440FXState *s = opaque;
    PCIDevice *dev = PCI_DEVICE(s);

    if (!level || !i440fx_error_reporting(s)) {
        return;
    }
    if (n == 0) {
        pci_word_test_and_set_mask(dev->config + PCI_STATUS,
                                   PCI_STATUS_REC_TARGET_ABORT);
        i440fx_signal_serr(s, 0x10);
    } else {
        if (pci_get_word(dev->config + PCI_COMMAND) & PCI_COMMAND_PARITY) {
            pci_word_test_and_set_mask(dev->config + PCI_STATUS,
                                       PCI_STATUS_PARITY);
        }
        i440fx_signal_serr(s, 0x08);
    }
}

static void i440fx_reset_errors(PCIDevice *dev)
{
    dev->config[I440FX_ERRCMD] = 0;
    dev->config[I440FX_ERRSTS] = 0;
    pci_word_test_and_clear_mask(dev->config + PCI_COMMAND,
                                 PCI_COMMAND_SERR | PCI_COMMAND_PARITY);
    pci_word_test_and_clear_mask(dev->config + PCI_STATUS,
        PCI_STATUS_SIG_SYSTEM_ERROR | PCI_STATUS_REC_TARGET_ABORT |
        PCI_STATUS_PARITY);
}

static void i440fx_reset(DeviceState *dev)
{
    PCII440FXState *s = I440FX_PCI_DEVICE(dev);

    if (s->strict_timing_config && i440fx_is_native(PCI_DEVICE(dev))) {
        i440fx_reset_timing_config(PCI_DEVICE(dev));
    }
    if (s->strict_reserved_config && i440fx_is_native(PCI_DEVICE(dev))) {
        i440fx_clear_reserved_config(PCI_DEVICE(dev));
        i440fx_reset_pci_header(PCI_DEVICE(dev));
    }
    if (i440fx_strict_dram_config(s)) {
        i440fx_reset_dram_config(PCI_DEVICE(dev));
    }
    if (i440fx_error_reporting(s)) {
        i440fx_reset_errors(PCI_DEVICE(dev));
    }
    if (i440fx_strict_fixed_dram_hole(s)) {
        PCI_DEVICE(dev)->config[I440FX_FDHC] = 0;
        i440fx_update_memory_mappings(s, PCI_DEVICE(dev)->config[I440FX_SMRAM]);
    }
    if (i440fx_strict_smram(s)) {
        PCI_DEVICE(dev)->config[I440FX_SMRAM] = SMRAM_C_BASE_SEG;
        i440fx_update_memory_mappings(s, SMRAM_C_BASE_SEG);
    }
    if (s->strict_shadow_reset && i440fx_is_native(PCI_DEVICE(dev))) {
        PCIDevice *pd = PCI_DEVICE(dev);

        /* 82441FX datasheet 3.2.18 and 3.2.23: a chipset reset
         * restores PCI forwarding for the option ROM/BIOS windows
         * and closes SMRAM. Apply both register and mapping state. */
        memset(pd->config + I440FX_PAM, 0, I440FX_PAM_SIZE);
        pd->config[I440FX_SMRAM] = 0x02;
        i440fx_update_memory_mappings(s, pd->config[I440FX_SMRAM]);
    }
}

static void i440fx_realize(PCIDevice *dev, Error **errp)
{
    PCII440FXState *s = I440FX_PCI_DEVICE(dev);

    if (s->dram_row_types || s->dram_chip) {
        uint8_t drb[I440FX_DRB_COUNT];
        uint16_t drt;

        if (!i440fx_strict_dram_config(s) ||
            !i440fx_dram_layout(s, MACHINE(qdev_get_machine())->ram_size,
                                drb, &drt)) {
            if (s->dram_chip) {
                error_setg(errp, "i440FX: invalid DRAM chip profile or RAM "
                           "capacity (requires strict FX and no row override)");
            } else {
                error_setg(errp, "i440FX: invalid DRAM row types for installed RAM "
                           "or chipset profile");
            }
            return;
        }
    }

    dev->config[I440FX_SMRAM] = 0x02;
    if (i440fx_error_reporting(s)) {
        dev->wmask[I440FX_ERRCMD] = I440FX_ERRCMD_MASK;
        dev->wmask[I440FX_ERRSTS] = 0;
        dev->w1cmask[I440FX_ERRSTS] = I440FX_ERRSTS_W1C;
        /* Status is device-generated; command bits gate reporting. */
        dev->wmask[PCI_COMMAND] |= PCI_COMMAND_PARITY;
        dev->wmask[PCI_COMMAND + 1] |= PCI_COMMAND_SERR >> 8;
        pci_word_test_and_set_mask(dev->w1cmask + PCI_STATUS,
            PCI_STATUS_SIG_SYSTEM_ERROR | PCI_STATUS_REC_TARGET_ABORT |
            PCI_STATUS_PARITY);
        qdev_init_gpio_in_named(DEVICE(dev), i440fx_dbx_error,
                                "dbx-error", 16);
        qdev_init_gpio_in_named(DEVICE(dev), i440fx_pci_error,
                                "pci-error", 2);
        qdev_init_gpio_out_named(DEVICE(dev), &s->serr_out, "serr", 1);
        i440fx_reset_errors(dev);
    }
    if (i440fx_strict_dram_config(s)) {
        uint8_t drb[I440FX_DRB_COUNT];
        uint16_t drt;

        s->skip_legacy_coreboot_ram_size = true;
        dev->wmask[I440FX_DRT] = 0xff;
        dev->wmask[I440FX_DRT + 1] = 0xff;
        dev->wmask[I440FX_PMCCFG_LO] = I440FX_PMCCFG_LO_RW;
        dev->wmask[I440FX_PMCCFG_HI] = I440FX_PMCCFG_HI_RW;
        dev->wmask[I440FX_DRAMC] = I440FX_DRAMC_MASK;
        dev->wmask[I440FX_DRAMT] = 0x7f;
        if (i440fx_dram_layout(s, MACHINE(qdev_get_machine())->ram_size,
                              drb, &drt)) {
            memset(dev->wmask + I440FX_DRB, 0, I440FX_DRB_COUNT);
        }
        i440fx_reset_dram_config(dev);
    }
    if (i440fx_strict_fixed_dram_hole(s)) {
        dev->config[I440FX_FDHC] = 0;
        dev->wmask[I440FX_FDHC] = I440FX_FDHC_HEN;
    }
    if (s->strict_timing_config && i440fx_is_native(dev)) {
        dev->wmask[PCI_LATENCY_TIMER] = 0xf8;
        dev->wmask[I440FX_DETURBO] = 0xff;
        dev->wmask[I440FX_DBC] = 0xff;
        dev->wmask[I440FX_AXC] = I440FX_AXC_MASK;
        dev->w1cmask[I440FX_AXC] = 0;
        dev->wmask[I440FX_DRAMT] = 0x7f;
        dev->wmask[I440FX_MTT] = 0xf8;
        dev->wmask[I440FX_CLT] = 0x1f;
        i440fx_reset_timing_config(dev);
    }
    if (s->strict_reserved_config && i440fx_is_native(dev)) {
        i440fx_clear_reserved_config(dev);
        i440fx_reset_pci_header(dev);
    }

    /* Keep the legacy/versioned and derivative topology unchanged. */
    if (s->strict_timing_config && i440fx_is_native(dev)) {
        DeviceState *dbx = qdev_new(TYPE_I82442FX);

        object_property_add_child(OBJECT(s), "dbx", OBJECT(dbx));
        if (!qdev_realize_and_unref(dbx, NULL, errp)) {
            object_unparent(OBJECT(dbx));
            return;
        }
        s->dbx = dbx;
        i82442fx_set_dbc(dbx, dev->config[I440FX_DBC]);
        if (i440fx_error_reporting(s)) {
            for (unsigned int i = 0; i < 16; i++) {
                qdev_connect_gpio_out_named(dbx, "error", i,
                    qdev_get_gpio_in_named(DEVICE(s), "dbx-error", i));
            }
        }
    }

    if (object_property_get_bool(qdev_get_machine(), "iommu", NULL)) {
        warn_report("i440fx doesn't support emulated iommu");
    }
}

void i440fx_update_memory_mappings(PCII440FXState *d, uint8_t smram)
{
    int i;
    PCIDevice *pd = PCI_DEVICE(d);

    memory_region_transaction_begin();
    for (i = 0; i < ARRAY_SIZE(d->pam_regions); i++) {
        pam_update(&d->pam_regions[i], i,
                   pd->config[I440FX_PAM + DIV_ROUND_UP(i, 2)]);
    }
    bool open = smram & SMRAM_D_OPEN;

    if (i440fx_strict_smram(d)) {
        /* Disabled SMRAM always forwards the aperture to PCI.
         * D_OPEN and D_CLS together are an invalid hardware setting;
         * use the closed normal-CPU mapping for that combination. */
        open = open && (smram & SMRAM_G_SMRAME) &&
               !(smram & (SMRAM_D_LCK | SMRAM_D_CLS));
    }
    memory_region_set_enabled(&d->smram_region, !open);
    /* D_CLS requires distinguishing instruction fetches from data cycles
     * within SMM. The shared SMM address space does not yet model that. */
    memory_region_set_enabled(&d->smram,
                              smram & SMRAM_G_SMRAME);
    if (i440fx_strict_fixed_dram_hole(d)) {
        i440fx_update_fixed_dram_hole(d);
    }
    memory_region_transaction_commit();
}


static void i440fx_write_config(PCIDevice *dev,
                                uint32_t address, uint32_t val, int len)
{
    PCII440FXState *d = I440FX_PCI_DEVICE(dev);

    uint8_t old_smram = dev->config[I440FX_SMRAM];
    uint8_t old_dramc = dev->config[I440FX_DRAMC];
    bool smram_written = range_covers_byte(address, len, I440FX_SMRAM);

    pci_default_write_config(dev, address, val, len);
    if (d->dbx && range_covers_byte(address, len, I440FX_DBC)) {
        i82442fx_set_dbc(d->dbx, dev->config[I440FX_DBC]);
    }
    if (i440fx_strict_dram_config(d) &&
        range_covers_byte(address, len, I440FX_DRAMC)) {
        i440fx_dramc_changed(dev, old_dramc);
    }
    if (smram_written && i440fx_strict_smram(d)) {
        dev->config[I440FX_SMRAM] =
            i440fx_smram_normalize(old_smram, dev->config[I440FX_SMRAM]);
    }
    if (ranges_overlap(address, len, I440FX_PAM, I440FX_PAM_SIZE) ||
        smram_written ||
        (i440fx_strict_fixed_dram_hole(d) &&
         range_covers_byte(address, len, I440FX_FDHC))) {
        i440fx_update_memory_mappings(d, dev->config[I440FX_SMRAM]);
    }
}

static int i440fx_post_load(void *opaque, int version_id)
{
    PCII440FXState *d = opaque;
    PCIDevice *dev = PCI_DEVICE(d);

    if (d->strict_reserved_config && i440fx_is_native(dev)) {
        i440fx_clear_reserved_config(dev);
        /* Preserve implemented enables and latched errors on migration. */
        pci_set_word(dev->config + PCI_COMMAND,
                     (pci_get_word(dev->config + PCI_COMMAND) & 0x0140) |
                     0x0006);
        pci_set_word(dev->config + PCI_STATUS,
                     (pci_get_word(dev->config + PCI_STATUS) & 0xf900) |
                     0x0280);
    }
    if (d->strict_timing_config && i440fx_is_native(dev)) {
        /* Older strict profiles could retain reserved MTT bits. */
        dev->config[PCI_LATENCY_TIMER] &= dev->wmask[PCI_LATENCY_TIMER];
        dev->config[I440FX_MTT] &= dev->wmask[I440FX_MTT];
        dev->config[I440FX_AXC] &= I440FX_AXC_MASK;
    }
    if (i440fx_error_reporting(d)) {
        /* Config space carries the migrated flags; never replay a pulse. */
        dev->config[I440FX_ERRCMD] &= I440FX_ERRCMD_MASK;
    }
    if (i440fx_strict_dram_config(d)) {
        i440fx_apply_board_straps(dev);
        dev->config[I440FX_DRAMC] &= I440FX_DRAMC_MASK;
        dev->config[I440FX_DRAMT] &= 0x7f;
    }
    if (i440fx_strict_smram(d)) {
        uint8_t smram = dev->config[I440FX_SMRAM];

        dev->config[I440FX_SMRAM] = i440fx_smram_normalize(smram, smram);
    }
    i82442fx_set_dbc(d->dbx, dev->config[I440FX_DBC]);
    i440fx_update_memory_mappings(d, dev->config[I440FX_SMRAM]);
    return 0;
}

static const VMStateDescription vmstate_i440fx = {
    .name = "I440FX",
    .version_id = 3,
    .minimum_version_id = 3,
    .post_load = i440fx_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_PCI_DEVICE(parent_obj, PCII440FXState),
        /* Used to be smm_enabled, which was basically always zero because
         * SeaBIOS hardly uses SMM.  SMRAM is now handled by CPU code.
         */
        VMSTATE_UNUSED(1),
        VMSTATE_END_OF_LIST()
    }
};

static void i440fx_pcihost_get_pci_hole_start(Object *obj, Visitor *v,
                                              const char *name, void *opaque,
                                              Error **errp)
{
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(obj);
    uint64_t val64;
    uint32_t value;

    val64 = range_is_empty(&s->pci_hole) ? 0 : range_lob(&s->pci_hole);
    value = val64;
    assert(value == val64);
    visit_type_uint32(v, name, &value, errp);
}

static void i440fx_pcihost_get_pci_hole_end(Object *obj, Visitor *v,
                                            const char *name, void *opaque,
                                            Error **errp)
{
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(obj);
    uint64_t val64;
    uint32_t value;

    val64 = range_is_empty(&s->pci_hole) ? 0 : range_upb(&s->pci_hole) + 1;
    value = val64;
    assert(value == val64);
    visit_type_uint32(v, name, &value, errp);
}

/*
 * The 64bit PCI hole start is set by the Guest firmware
 * as the address of the first 64bit PCI MEM resource.
 * If no PCI device has resources on the 64bit area,
 * the 64bit PCI hole will start after "over 4G RAM" and the
 * reserved space for memory hotplug if any.
 */
static uint64_t i440fx_pcihost_get_pci_hole64_start_value(Object *obj)
{
    PCIHostState *h = PCI_HOST_BRIDGE(obj);
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(obj);
    Range w64;
    uint64_t value;

    pci_bus_get_w64_range(h->bus, &w64);
    value = range_is_empty(&w64) ? 0 : range_lob(&w64);
    if (!value && s->pci_hole64_fix) {
        value = pc_pci_hole64_start();
    }
    return value;
}

static void i440fx_pcihost_get_pci_hole64_start(Object *obj, Visitor *v,
                                                const char *name,
                                                void *opaque, Error **errp)
{
    PCIHostState *h = PCI_HOST_BRIDGE(obj);
    uint64_t hole64_start;

    if (!h->bus) {
        error_setg(errp, "PCI host bridge not realized");
        return;
    }
    hole64_start = i440fx_pcihost_get_pci_hole64_start_value(obj);
    visit_type_uint64(v, name, &hole64_start, errp);
}

/*
 * The 64bit PCI hole end is set by the Guest firmware
 * as the address of the last 64bit PCI MEM resource.
 * Then it is expanded to the PCI_HOST_PROP_PCI_HOLE64_SIZE
 * that can be configured by the user.
 */
static void i440fx_pcihost_get_pci_hole64_end(Object *obj, Visitor *v,
                                              const char *name, void *opaque,
                                              Error **errp)
{
    PCIHostState *h = PCI_HOST_BRIDGE(obj);
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(obj);
    uint64_t hole64_start;
    Range w64;
    uint64_t value, hole64_end;

    if (!h->bus) {
        error_setg(errp, "PCI host bridge not realized");
        return;
    }
    hole64_start = i440fx_pcihost_get_pci_hole64_start_value(obj);
    pci_bus_get_w64_range(h->bus, &w64);
    value = range_is_empty(&w64) ? 0 : range_upb(&w64) + 1;
    hole64_end = ROUND_UP(hole64_start + s->pci_hole64_size, 1ULL << 30);
    if (s->pci_hole64_fix && value < hole64_end) {
        value = hole64_end;
    }
    visit_type_uint64(v, name, &value, errp);
}

/*
 * Intel 290549-001, sections 3.1.1 and 3.2.1: CONFADD selects a
 * dword. The low two configuration-byte bits come only from CONFDATA.
 */
#define I440FX_CONFADD_MASK 0x80fffffcU

static bool i440fx_strict_confadd(I440FXState *s)
{
    return s->strict_confadd &&
           !g_strcmp0(s->pci_type, TYPE_I440FX_PCI_DEVICE);
}

static uint64_t i440fx_conf_read(void *opaque, hwaddr addr, unsigned len)
{
    PCIHostState *phb = opaque;
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(phb);

    if (!i440fx_strict_confadd(s)) {
        return pci_host_conf_le_ops.read(opaque, addr, len);
    }
    if (addr || len != 4) {
        return UINT32_MAX;
    }
    return phb->config_reg & I440FX_CONFADD_MASK;
}

static void i440fx_conf_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned len)
{
    PCIHostState *phb = opaque;
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(phb);

    if (i440fx_strict_confadd(s)) {
        val &= I440FX_CONFADD_MASK;
    }
    pci_host_conf_le_ops.write(opaque, addr, val, len);
}

static uint64_t i440fx_data_read(void *opaque, hwaddr addr, unsigned len)
{
    PCIHostState *phb = opaque;
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(phb);

    if (!i440fx_strict_confadd(s)) {
        return pci_host_data_le_ops.read(opaque, addr, len);
    }
    if (!(phb->config_reg & (1U << 31))) {
        return UINT32_MAX;
    }
    return pci_data_read(phb->bus,
                         (phb->config_reg & I440FX_CONFADD_MASK) | (addr & 3),
                         len);
}

static void i440fx_data_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned len)
{
    PCIHostState *phb = opaque;
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(phb);

    if (!i440fx_strict_confadd(s)) {
        pci_host_data_le_ops.write(opaque, addr, val, len);
        return;
    }
    if (phb->config_reg & (1U << 31)) {
        pci_data_write(phb->bus,
                       (phb->config_reg & I440FX_CONFADD_MASK) | (addr & 3),
                       val, len);
    }
}

static const MemoryRegionOps i440fx_conf_ops = {
    .read = i440fx_conf_read,
    .write = i440fx_conf_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static const MemoryRegionOps i440fx_data_ops = {
    .read = i440fx_data_read,
    .write = i440fx_data_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void i440fx_pcihost_reset(DeviceState *dev)
{
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(dev);

    if (i440fx_strict_confadd(s)) {
        PCI_HOST_BRIDGE(dev)->config_reg = 0;
    }
}

static void i440fx_pcihost_initfn(Object *obj)
{
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(obj);
    PCIHostState *phb = PCI_HOST_BRIDGE(obj);

    memory_region_init_io(&phb->conf_mem, obj, &i440fx_conf_ops, phb,
                          "pci-conf-idx", 4);
    memory_region_init_io(&phb->data_mem, obj, &i440fx_data_ops, phb,
                          "pci-conf-data", 4);

    object_property_add_link(obj, PCI_HOST_PROP_RAM_MEM, TYPE_MEMORY_REGION,
                             (Object **) &s->ram_memory,
                             qdev_prop_allow_set_link_before_realize, 0);

    object_property_add_link(obj, PCI_HOST_PROP_PCI_MEM, TYPE_MEMORY_REGION,
                             (Object **) &s->pci_address_space,
                             qdev_prop_allow_set_link_before_realize, 0);

    object_property_add_link(obj, PCI_HOST_PROP_SYSTEM_MEM, TYPE_MEMORY_REGION,
                             (Object **) &s->system_memory,
                             qdev_prop_allow_set_link_before_realize, 0);

    object_property_add_link(obj, PCI_HOST_PROP_IO_MEM, TYPE_MEMORY_REGION,
                             (Object **) &s->io_memory,
                             qdev_prop_allow_set_link_before_realize, 0);
}

static void i440fx_pcihost_realize(DeviceState *dev, Error **errp)
{
    ERRP_GUARD();
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(dev);
    PCIHostState *phb = PCI_HOST_BRIDGE(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    PCIBus *b;
    PCIDevice *d;
    PCII440FXState *f;
    ObjectClass *pci_class;
    unsigned i;

    /* The memory mapping code below requires the shared FX/BX layout. */
    pci_class = s->pci_type ? object_class_by_name(s->pci_type) : NULL;
    if (!pci_class || object_class_is_abstract(pci_class) ||
        !object_class_dynamic_cast(pci_class, TYPE_I440FX_PCI_DEVICE)) {
        error_setg(errp, "Invalid FX-family PCI host function '%s'",
                   s->pci_type ?: "(unset)");
        return;
    }
    if (!s->io_memory || !s->pci_address_space ||
        !s->ram_memory || !s->system_memory) {
        error_setg(errp, "PCI host requires board RAM, system, PCI and I/O "
                   "memory links");
        return;
    }

    memory_region_add_subregion(s->io_memory, 0xcf8, &phb->conf_mem);
    sysbus_init_ioports(sbd, 0xcf8, 4);

    memory_region_add_subregion(s->io_memory, 0xcfc, &phb->data_mem);
    sysbus_init_ioports(sbd, 0xcfc, 4);

    /* register i440fx 0xcf8 port as coalesced pio */
    memory_region_set_flush_coalesced(&phb->data_mem);
    memory_region_add_coalescing(&phb->conf_mem, 0, 4);

    b = pci_root_bus_new(dev, NULL, s->pci_address_space,
                         s->io_memory, 0, TYPE_PCI_BUS);
    phb->bus = b;

    d = pci_create_simple(b, 0, s->pci_type);
    f = I440FX_PCI_DEVICE(d);

    range_set_bounds(&s->pci_hole, s->below_4g_mem_size,
                     IO_APIC_DEFAULT_ADDRESS - 1);

    /* setup pci memory mapping */
    pc_pci_as_mapping_init(s->system_memory, s->pci_address_space);

    if (i440fx_strict_fixed_dram_hole(f)) {
        static const struct {
            hwaddr base;
            uint64_t size;
        } holes[] = {
            { 512 * KiB, 128 * KiB },
            { 15 * MiB, 1 * MiB },
        };

        for (i = 0; i < ARRAY_SIZE(holes); i++) {
            /* Terminate unmapped PCI accesses rather than exposing DRAM. */
            memory_region_init_io(&f->fixed_dram_hole[i], OBJECT(d),
                                  NULL, NULL, "fdhc-hole", holes[i].size);
            memory_region_init_alias(&f->fixed_dram_pci[i], OBJECT(d),
                                     "fdhc-pci", s->pci_address_space,
                                     holes[i].base, holes[i].size);
            memory_region_add_subregion(&f->fixed_dram_hole[i], 0,
                                        &f->fixed_dram_pci[i]);
            memory_region_set_enabled(&f->fixed_dram_hole[i], false);
            memory_region_add_subregion_overlap(s->system_memory,
                                               holes[i].base,
                                               &f->fixed_dram_hole[i], 1);
        }
    }

    /* if *disabled* show SMRAM to all CPUs */
    memory_region_init_alias(&f->smram_region, OBJECT(d), "smram-region",
                             s->pci_address_space, SMRAM_C_BASE, SMRAM_C_SIZE);
    memory_region_add_subregion_overlap(s->system_memory, SMRAM_C_BASE,
                                        &f->smram_region, 1);
    memory_region_set_enabled(&f->smram_region, true);

    /* smram, as seen by SMM CPUs */
    memory_region_init(&f->smram, OBJECT(d), "smram", 4 * GiB);
    memory_region_set_enabled(&f->smram, true);
    memory_region_init_alias(&f->low_smram, OBJECT(d), "smram-low",
                             s->ram_memory, SMRAM_C_BASE, SMRAM_C_SIZE);
    memory_region_set_enabled(&f->low_smram, true);
    memory_region_add_subregion(&f->smram, SMRAM_C_BASE, &f->low_smram);
    object_property_add_const_link(qdev_get_machine(), "smram",
                                   OBJECT(&f->smram));

    bool forward_reads = f->strict_pam_write_only && i440fx_is_native(d);
    bool forward_writes = f->strict_pam_read_routing && i440fx_is_native(d);

    if (forward_reads || forward_writes) {
        address_space_init(&s->pam_ram_as, s->ram_memory, "pam-dram");
        address_space_init(&s->pam_pci_as, s->pci_address_space, "pam-pci");
        s->pam_spaces_initialized = true;
    }
    for (i = 0; i < ARRAY_SIZE(f->pam_regions); ++i) {
        uint32_t start = i ? PAM_EXPAN_BASE + (i - 1) * PAM_EXPAN_SIZE
                           : PAM_BIOS_BASE;
        uint32_t size = i ? PAM_EXPAN_SIZE : PAM_BIOS_SIZE;

        init_pam_split(&f->pam_regions[i], OBJECT(d), s->ram_memory,
                       s->system_memory, s->pci_address_space, start,
                       size,
                       s->pam_spaces_initialized ? &s->pam_ram_as : NULL,
                       s->pam_spaces_initialized ? &s->pam_pci_as : NULL,
                       forward_reads, forward_writes);
    }

    if (!f->skip_legacy_coreboot_ram_size) {
        ram_addr_t ram_size = s->below_4g_mem_size + s->above_4g_mem_size;

        ram_size = ram_size / (8 * MiB);
        d->config[I440FX_COREBOOT_RAM_SIZE] = MIN(ram_size, 255);
    }

    i440fx_update_memory_mappings(f, d->config[I440FX_SMRAM]);
}

static const Property i440fx_device_props[] = {
    DEFINE_PROP_BOOL("strict-timing-config", PCII440FXState,
                     strict_timing_config, false),
    DEFINE_PROP_BOOL("strict-reserved-config", PCII440FXState,
                     strict_reserved_config, false),
    DEFINE_PROP_BOOL("strict-shadow-reset", PCII440FXState,
                     strict_shadow_reset, false),
    DEFINE_PROP_BOOL("strict-smram", PCII440FXState,
                     strict_smram, false),
    DEFINE_PROP_BOOL("strict-pam-write-only", PCII440FXState,
                     strict_pam_write_only, false),
    DEFINE_PROP_BOOL("strict-pam-read-routing", PCII440FXState,
                     strict_pam_read_routing, false),
    DEFINE_PROP_BOOL("strict-fixed-dram-hole", PCII440FXState,
                     strict_fixed_dram_hole, false),
    DEFINE_PROP_BOOL("strict-dram-config", PCII440FXState,
                     strict_dram_config, false),
    /* Two bits per populated row: FPM=0, EDO=1, BEDO=2. Empty rows
     * must be left zero here; the layout supplies their DRT encoding. */
    DEFINE_PROP_UINT16("dram-row-types", PCII440FXState, dram_row_types, 0),
    DEFINE_PROP_STRING("dram-chip", PCII440FXState, dram_chip),
    DEFINE_PROP_BOOL("host-bus-66mhz", PCII440FXState,
                     host_bus_66mhz, true),
    DEFINE_PROP_BOOL("strict-error-reporting", PCII440FXState,
                     strict_error_reporting, false),
};

static void i440fx_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = i440fx_realize;
    k->config_write = i440fx_write_config;
    k->vendor_id = PCI_VENDOR_ID_INTEL;
    k->device_id = PCI_DEVICE_ID_INTEL_82441;
    k->revision = 0x02;
    k->class_id = PCI_CLASS_BRIDGE_HOST;
    dc->desc = "Intel 82441FX PCI and memory controller";
    device_class_set_props(dc, i440fx_device_props);
    device_class_set_legacy_reset(dc, i440fx_reset);
    dc->vmsd = &vmstate_i440fx;
    /*
     * PCI-facing part of the host bridge, not usable without the
     * host-facing part, which can't be device_add'ed, yet.
     */
    dc->user_creatable = false;
    dc->hotpluggable   = false;
}

static const TypeInfo i440fx_info = {
    .name          = TYPE_I440FX_PCI_DEVICE,
    .parent        = TYPE_PCI_DEVICE,
    .instance_size = sizeof(PCII440FXState),
    .class_init    = i440fx_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static const char *i440fx_pcihost_root_bus_path(PCIHostState *host_bridge,
                                                PCIBus *rootbus)
{
    return "0000:00";
}

static const Property i440fx_props[] = {
    DEFINE_PROP_SIZE(PCI_HOST_PROP_PCI_HOLE64_SIZE, I440FXState,
                     pci_hole64_size, I440FX_PCI_HOST_HOLE64_SIZE_DEFAULT),
    DEFINE_PROP_SIZE(PCI_HOST_BELOW_4G_MEM_SIZE, I440FXState,
                     below_4g_mem_size, 0),
    DEFINE_PROP_SIZE(PCI_HOST_ABOVE_4G_MEM_SIZE, I440FXState,
                     above_4g_mem_size, 0),
    DEFINE_PROP_BOOL("x-pci-hole64-fix", I440FXState, pci_hole64_fix, true),
    DEFINE_PROP_BOOL("strict-confadd", I440FXState, strict_confadd, false),
    DEFINE_PROP_STRING(I440FX_HOST_PROP_PCI_TYPE, I440FXState, pci_type),
};

static void i440fx_pcihost_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIHostBridgeClass *hc = PCI_HOST_BRIDGE_CLASS(klass);

    hc->root_bus_path = i440fx_pcihost_root_bus_path;
    dc->realize = i440fx_pcihost_realize;
    device_class_set_legacy_reset(dc, i440fx_pcihost_reset);
    dc->fw_name = "pci";
    dc->desc = "Intel 440FX conventional PCI host controller";
    device_class_set_props(dc, i440fx_props);
    /* Reason: needs to be wired up by pc_init1 */
    dc->user_creatable = false;

    object_class_property_add(klass, PCI_HOST_PROP_PCI_HOLE_START, "uint32",
                              i440fx_pcihost_get_pci_hole_start,
                              NULL, NULL, NULL);

    object_class_property_add(klass, PCI_HOST_PROP_PCI_HOLE_END, "uint32",
                              i440fx_pcihost_get_pci_hole_end,
                              NULL, NULL, NULL);

    object_class_property_add(klass, PCI_HOST_PROP_PCI_HOLE64_START, "uint64",
                              i440fx_pcihost_get_pci_hole64_start,
                              NULL, NULL, NULL);

    object_class_property_add(klass, PCI_HOST_PROP_PCI_HOLE64_END, "uint64",
                              i440fx_pcihost_get_pci_hole64_end,
                              NULL, NULL, NULL);
}

static void i440fx_pcihost_finalize(Object *obj)
{
    I440FXState *s = I440FX_PCI_HOST_BRIDGE(obj);

    if (s->pam_spaces_initialized) {
        address_space_destroy(&s->pam_pci_as);
        address_space_destroy(&s->pam_ram_as);
    }
}

static const TypeInfo i440fx_pcihost_info = {
    .name          = TYPE_I440FX_PCI_HOST_BRIDGE,
    .parent        = TYPE_PCI_HOST_BRIDGE,
    .instance_size = sizeof(I440FXState),
    .instance_init = i440fx_pcihost_initfn,
    .instance_finalize = i440fx_pcihost_finalize,
    .class_init    = i440fx_pcihost_class_init,
};

static void i440fx_register_types(void)
{
    type_register_static(&i440fx_info);
    type_register_static(&i440fx_pcihost_info);
}

type_init(i440fx_register_types)
