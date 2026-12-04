/*
 * QTest testcase for eepro100 NIC
 *
 * Copyright (c) 2013-2014 SUSE LINUX Products GmbH
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/module.h"
#include "libqos/qgraph.h"
#include "libqos/pci.h"
#include "hw/pci/pci_regs.h"

typedef struct QEEPRO100 QEEPRO100;

struct QEEPRO100 {
    QOSGraphObject obj;
    QPCIDevice dev;
};

static const char *models[] = {
    "i82550",
    "i82551",
    "i82557a",
    "i82557b",
    "i82557c",
    "i82558a",
    "i82558b",
    "i82559a",
    "i82559b",
    "i82559c",
    "i82559er",
    "i82562",
    "i82801",
};

static void *eepro100_get_driver(void *obj, const char *interface)
{
    QEEPRO100 *eepro100 = obj;

    if (!g_strcmp0(interface, "pci-device")) {
        return &eepro100->dev;
    }

    fprintf(stderr, "%s not present in eepro100\n", interface);
    g_assert_not_reached();
}

static void *eepro100_create(void *pci_bus, QGuestAllocator *alloc, void *addr)
{
    QEEPRO100 *eepro100 = g_new0(QEEPRO100, 1);
    QPCIBus *bus = pci_bus;

    qpci_device_init(&eepro100->dev, bus, addr);
    eepro100->obj.get_driver = eepro100_get_driver;

    return &eepro100->obj;
}

static void test_power_data(void *obj, void *arg, QGuestAllocator *alloc)
{
    QEEPRO100 *nic = obj;
    QPCIDevice *dev = &nic->dev;
    const uint8_t *expected = arg;
    const unsigned pm = 0xdc;
    unsigned select;

    g_assert_cmphex(qpci_config_readb(dev, pm), ==, PCI_CAP_ID_PM);
    for (select = 0; select < 16; select++) {
        uint16_t ctrl = select << 9;
        uint16_t scale = expected && select <= 8 ? 2 << 13 : 0;
        uint8_t data = expected && select < 8 ? expected[select] : 0;

        qpci_config_writew(dev, pm + PCI_PM_CTRL, ctrl);
        g_assert_cmphex(qpci_config_readw(dev, pm + PCI_PM_CTRL) &
                        (PCI_PM_CTRL_DATA_SEL_MASK |
                         PCI_PM_CTRL_DATA_SCALE_MASK), ==,
                        (expected ? ctrl : 0) | scale);
        g_assert_cmphex(qpci_config_readb(dev, pm + 6),
                        ==, data);
        g_assert_cmphex((qpci_config_readl(dev, pm + PCI_PM_CTRL) >> 16) & 0xff,
                        ==, data);
        g_assert_cmphex(qpci_config_readb(dev, pm + 7), ==, 0);
        qpci_config_writeb(dev, pm + 6, 0xff);
        g_assert_cmphex(qpci_config_readb(dev, pm + 6),
                        ==, data);
    }
    qpci_config_writew(dev, pm + PCI_PM_CTRL, 0);
}

static void eepro100_register_nodes(void)
{
    static uint8_t step_b[] = { 58, 40, 40, 40, 58, 40, 40, 40 };
    static uint8_t step_c[] = { 60, 42, 42, 42, 60, 42, 42, 42 };
    static uint8_t er[] = { 60, 42, 42, 42, 58, 40, 40, 40 };
    QOSGraphTestOptions power_b = { .arg = step_b };
    QOSGraphTestOptions power_c = { .arg = step_c };
    QOSGraphTestOptions power_er = { .arg = er };
    int i;
    QOSGraphEdgeOptions opts = {
        .extra_device_opts = "addr=04.0",
    };

    add_qpci_address(&opts, &(QPCIAddress) { .devfn = QPCI_DEVFN(4, 0) });
    for (i = 0; i < ARRAY_SIZE(models); i++) {
        qos_node_create_driver(models[i], eepro100_create);
        qos_node_consumes(models[i], "pci-bus", &opts);
        qos_node_produces(models[i], "pci-device");
    }
    qos_add_test("power-data", "i82558b", test_power_data, NULL);
    qos_add_test("power-data", "i82559b", test_power_data, &power_b);
    qos_add_test("power-data", "i82559c", test_power_data, &power_c);
    qos_add_test("power-data", "i82559er", test_power_data, &power_er);
}

libqos_init(eepro100_register_nodes);
