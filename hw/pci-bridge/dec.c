/*
 * DEC 21154 PCI-to-PCI bridge
 *
 * This is a modernized restoration of QEMU's historical DEC 21154 model.
 * The device is used by the PowerMac3,1 (Sawtooth) machine profile to model
 * the 66 MHz UniNorth PCI bus to 33 MHz KeyLargo/slot PCI bus bridge.
 *
 * Copyright (c) 2006-2007 Fabrice Bellard
 * Copyright (c) 2007 Jocelyn Mayer
 *
 * SPDX-License-Identifier: MIT
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_bridge.h"
#include "hw/pci/pci_bus.h"
#include "hw/pci/pci_ids.h"
#include "hw/pci-bridge/dec.h"
#include "migration/vmstate.h"
#include "qom/object.h"

#define DEC_21154_DEVICE_ID 0x0026
#define DEC_21154_PM_CAP_OFFSET 0xdc
#define DEC_21154_ARBITER_CONTROL 0x42
#define DEC_21154_ARBITER_MASK 0x03ff
#define DEC_21154_ARBITER_RESET 0x0200

static int dec_21154_map_irq(PCIDevice *pci_dev, int irq_num)
{
    return irq_num;
}

/*
 * Intel 21154 datasheet (278108-002), sections 15.1, 15.2.3 and
 * table 36: the 66 MHz capable part advertises medium DEVSEL timing,
 * 32-bit I/O windows and a ten-bit secondary priority register.
 * TCG does not model cycle-level arbitration; preserve the programmed
 * priority groups without inventing timing behavior.
 */
static void dec_21154_init_config(PCIDevice *dev)
{
    pci_word_test_and_clear_mask(dev->config + PCI_STATUS,
                                 PCI_STATUS_DEVSEL_MASK);
    pci_word_test_and_set_mask(dev->config + PCI_STATUS,
                               PCI_STATUS_DEVSEL_MEDIUM);
    pci_set_word(dev->config + PCI_SEC_STATUS,
                 PCI_STATUS_DEVSEL_MEDIUM | PCI_STATUS_66MHZ |
                 PCI_STATUS_FAST_BACK);

    dev->config[PCI_IO_BASE] = PCI_IO_RANGE_TYPE_32;
    dev->config[PCI_IO_LIMIT] = PCI_IO_RANGE_TYPE_32;
    pci_set_word(dev->wmask + PCI_IO_BASE_UPPER16, UINT16_MAX);
    pci_set_word(dev->wmask + PCI_IO_LIMIT_UPPER16, UINT16_MAX);

    pci_set_word(dev->wmask + DEC_21154_ARBITER_CONTROL,
                 DEC_21154_ARBITER_MASK);
    pci_set_word(dev->config + DEC_21154_ARBITER_CONTROL,
                 DEC_21154_ARBITER_RESET);

    /* The unassigned vendor-register ranges are reserved, not RAM. */
    memset(dev->wmask + 0x44, 0, 0x64 - 0x44);
    memset(dev->wmask + 0x6b, 0, DEC_21154_PM_CAP_OFFSET - 0x6b);
    memset(dev->wmask + 0xe4, 0, PCI_CONFIG_SPACE_SIZE - 0xe4);
}

static void dec_21154_reset(DeviceState *qdev)
{
    PCIDevice *dev = PCI_DEVICE(qdev);

    pci_bridge_reset(qdev);
    pci_set_word(dev->config + PCI_IO_BASE_UPPER16, 0);
    pci_set_word(dev->config + PCI_IO_LIMIT_UPPER16, 0);
    pci_set_word(dev->config + DEC_21154_ARBITER_CONTROL,
                 DEC_21154_ARBITER_RESET);
    pci_set_word(dev->config + PCI_SEC_STATUS,
                 PCI_STATUS_DEVSEL_MEDIUM | PCI_STATUS_66MHZ |
                 PCI_STATUS_FAST_BACK);
    memset(dev->config + 0x44, 0, 0x64 - 0x44);
    memset(dev->config + 0x6b, 0, DEC_21154_PM_CAP_OFFSET - 0x6b);
    memset(dev->config + 0xe4, 0, PCI_CONFIG_SPACE_SIZE - 0xe4);

    /* Remove the old bridge windows before the PCI core clears the
     * remaining command bits and resets bus mastering. */
    pci_word_test_and_clear_mask(dev->config + PCI_COMMAND,
                                 PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    pci_bridge_update_mappings(PCI_BRIDGE(dev));
}

static void dec_21154_realize(PCIDevice *dev, Error **errp)
{
    pci_bridge_initfn(dev, TYPE_PCI_BUS);
    dec_21154_init_config(dev);

    /*
     * DEC 21154 rev-05 implements PCI Power Management 1.0 at 0xdc.
     * QEMU's PCI core tracks D-state transitions here; DEC-specific clock,
     * arbiter and board-level power wiring remain separate work.
     */
    if (pci_pm_init(dev, DEC_21154_PM_CAP_OFFSET, errp) < 0) {
        return;
    }
    pci_set_word(dev->config + DEC_21154_PM_CAP_OFFSET + PCI_PM_PMC,
                 PCI_PM_CAP_VER_1_0);
    pci_set_word(dev->wmask + DEC_21154_PM_CAP_OFFSET + PCI_PM_CTRL,
                 PCI_PM_CTRL_STATE_MASK);
}

static void dec_21154_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = dec_21154_realize;
    k->exit = pci_bridge_exitfn;
    k->vendor_id = PCI_VENDOR_ID_DEC;
    k->device_id = DEC_21154_DEVICE_ID;
    k->revision = 0x05;
    k->config_write = pci_bridge_write_config;

    dc->desc = "DEC 21154 PCI-PCI bridge";
    device_class_set_legacy_reset(dc, dec_21154_reset);
    dc->vmsd = &vmstate_pci_device;
    set_bit(DEVICE_CATEGORY_BRIDGE, dc->categories);
}

static const TypeInfo dec_21154_info = {
    .name = TYPE_DEC_21154_P2P_BRIDGE,
    .parent = TYPE_PCI_BRIDGE,
    .instance_size = sizeof(PCIBridge),
    .class_init = dec_21154_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

PCIBus *pci_dec_21154_init(PCIBus *parent_bus, int devfn)
{
    PCIDevice *dev;
    PCIBridge *br;

    dev = pci_new_multifunction(devfn, TYPE_DEC_21154_P2P_BRIDGE);
    br = PCI_BRIDGE(dev);
    pci_bridge_map_irq(br, "DEC 21154 PCI-PCI bridge", dec_21154_map_irq);
    pci_realize_and_unref(dev, parent_bus, &error_fatal);

    return pci_bridge_get_sec_bus(br);
}

static void dec_21154_register_types(void)
{
    type_register_static(&dec_21154_info);
}

type_init(dec_21154_register_types)
