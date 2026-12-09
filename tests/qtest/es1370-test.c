/*
 * QTest testcase for ES1370
 *
 * Copyright (c) 2014 SUSE LINUX Products GmbH
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/module.h"
#include "libqos/qgraph.h"
#include "libqos/pci.h"
#include "libqos/malloc.h"
#include "qobject/qdict.h"

typedef struct QES1370 QES1370;

struct QES1370 {
    QOSGraphObject obj;
    QPCIDevice dev;
};

static void *es1370_get_driver(void *obj, const char *interface)
{
    QES1370 *es1370 = obj;

    if (!g_strcmp0(interface, "pci-device")) {
        return &es1370->dev;
    }

    fprintf(stderr, "%s not present in es1370\n", interface);
    g_assert_not_reached();
}

static void *es1370_create(void *pci_bus, QGuestAllocator *alloc, void *addr)
{
    QES1370 *es1370 = g_new0(QES1370, 1);
    QPCIBus *bus = pci_bus;

    qpci_device_init(&es1370->dev, bus, addr);
    es1370->obj.get_driver = es1370_get_driver;

    return &es1370->obj;
}

static void es1370_wait_irq(QPCIDevice *dev, QPCIBar bar, uint32_t bit)
{
    for (unsigned int i = 0; i < 1000; i++) {
        if (qpci_io_readl(dev, bar, 4) & bit) {
            return;
        }
        qtest_clock_step(dev->bus->qts, 1000000);
    }
    g_assert_not_reached();
}

static void es1370_dma_boundaries(void *obj, void *data,
                                  QGuestAllocator *alloc)
{
    QES1370 *es = obj;
    QPCIDevice *dev = &es->dev;
    QTestState *qts = dev->bus->qts;
    uint64_t addr = guest_alloc(alloc, 4096);
    uint8_t buf[16];
    QPCIBar bar;

    qpci_device_enable(dev);
    bar = qpci_iomap(dev, 0, NULL);
    g_assert_cmphex(qpci_config_readl(dev, 0), ==, 0x50001274);

    /* DAC1 can start in the reset format (unsigned 8-bit mono, 5512 Hz). */
    memset(buf, 0x80, sizeof(buf));
    qtest_memwrite(qts, addr, buf, sizeof(buf));
    qpci_io_writel(dev, bar, 0x0c, 0xc);
    qpci_io_writel(dev, bar, 0x30, addr);
    qpci_io_writel(dev, bar, 0x34, 0);
    qpci_io_writel(dev, bar, 0x24, 0);
    qpci_io_writel(dev, bar, 0x20, 0x100);
    qpci_io_writel(dev, bar, 0, 0x41);
    es1370_wait_irq(dev, bar, 4);
    qpci_io_writel(dev, bar, 0, 1);
    qpci_io_writel(dev, bar, 0x20, 0);

    /*
     * Four-byte ADC ring, initially three samples per interrupt.
     * ADC_STOP must prevent DMA even with ADC_EN set.
     */
    memset(buf, 0x5a, sizeof(buf));
    qtest_memwrite(qts, addr, buf, sizeof(buf));
    qpci_io_writel(dev, bar, 0x0c, 0xd);
    qpci_io_writel(dev, bar, 0x30, addr);
    qpci_io_writel(dev, bar, 0x34, 0);
    qpci_io_writel(dev, bar, 0x2c, 2);
    qpci_io_writel(dev, bar, 0x20, 0x400);
    qpci_io_writel(dev, bar, 0, 0x801e0011);
    qtest_clock_step(qts, 100000000);
    g_assert_cmphex(qpci_io_readl(dev, bar, 4) & 1, ==, 0);
    qtest_memread(qts, addr, buf, sizeof(buf));
    for (unsigned int i = 0; i < sizeof(buf); i++) {
        g_assert_cmphex(buf[i], ==, 0x5a);
    }

    qpci_io_writel(dev, bar, 0, 0x001e0011);
    es1370_wait_irq(dev, bar, 1);
    qpci_io_writel(dev, bar, 0x2c, 3);
    qpci_io_writel(dev, bar, 0x20, 0);
    qpci_io_writel(dev, bar, 0x20, 0x400);
    es1370_wait_irq(dev, bar, 1);
    qpci_io_writel(dev, bar, 0, 1);
    qtest_memread(qts, addr, buf, sizeof(buf));
    for (unsigned int i = 4; i < sizeof(buf); i++) {
        g_assert_cmphex(buf[i], ==, 0x5a);
    }

    /* A system reset must discard programmed frame addresses/counts. */
    qtest_system_reset(qts);
    qpci_device_enable(dev);
    bar = qpci_iomap(dev, 0, NULL);
    g_assert_cmphex(qpci_io_readl(dev, bar, 0), ==, 1);
    g_assert_cmphex(qpci_io_readl(dev, bar, 0x20), ==, 0);
    qpci_io_writel(dev, bar, 0x0c, 0xc);
    for (unsigned int i = 0x30; i <= 0x3c; i += 4) {
        g_assert_cmphex(qpci_io_readl(dev, bar, i), ==, 0);
    }
    qpci_io_writel(dev, bar, 0x0c, 0xd);
    g_assert_cmphex(qpci_io_readl(dev, bar, 0x30), ==, 0);
    g_assert_cmphex(qpci_io_readl(dev, bar, 0x34), ==, 0);
    qpci_iounmap(dev, bar);
    guest_free(alloc, addr);
}

static void es1370_uart_check_output(QTestState *qts, const char *expected)
{
    QDict *reply = qtest_qmp_assert_success_ref(qts,
        "{'execute':'ringbuf-read','arguments':"
        "{'device':'midi','size':16,'format':'base64'}}");

    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, expected);
    qobject_unref(reply);
}

static void es1370_uart_test(void *obj, void *data, QGuestAllocator *alloc)
{
    QES1370 *es = obj;
    QPCIDevice *dev = &es->dev;
    QTestState *qts = dev->bus->qts;
    QPCIBar bar;

    qpci_device_enable(dev);
    bar = qpci_iomap(dev, 0, NULL);
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 0);
    qpci_io_writeb(dev, bar, 8, 0x55);
    qtest_clock_step(qts, 320000);
    es1370_uart_check_output(qts, "");
    qpci_io_writel(dev, bar, 0, 9);
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 2);
    qpci_io_writeb(dev, bar, 9, 0x20);
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 6);
    g_assert_cmphex(qpci_io_readl(dev, bar, 4) & 0x80000008, ==,
                    0x80000008);
    qpci_io_writeb(dev, bar, 8, 0x90);
    qpci_io_writeb(dev, bar, 8, 0xff); /* Busy: no second frame. */
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 0);
    g_assert_cmphex(qpci_io_readl(dev, bar, 4) & 0x80000008, ==, 0);
    qtest_clock_step(qts, 319999);
    es1370_uart_check_output(qts, "");
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 0);
    qtest_clock_step(qts, 1);
    es1370_uart_check_output(qts, "kA==");
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 6);
    qpci_io_writeb(dev, bar, 9, 0);
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 2);
    g_assert_cmphex(qpci_io_readl(dev, bar, 4) & 0x80000008, ==, 0);

    qpci_io_writeb(dev, bar, 8, 0x3c);
    qpci_io_writeb(dev, bar, 9, 3);
    qtest_clock_step(qts, 320000);
    es1370_uart_check_output(qts, "");
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 2);
    qpci_io_writeb(dev, bar, 8, 0x7f);
    qpci_io_writel(dev, bar, 0, 1);
    qtest_clock_step(qts, 320000);
    es1370_uart_check_output(qts, "");
    g_assert_cmphex(qpci_io_readb(dev, bar, 9), ==, 0);
    qpci_iounmap(dev, bar);
}

static void es1370_register_nodes(void)
{
    QOSGraphEdgeOptions opts = {
        .extra_device_opts = "addr=04.0,audiodev=audio0,midi-chardev=midi",
        .before_cmd_line = "-audiodev driver=none,id=audio0 "
                           "-chardev ringbuf,id=midi,size=4096",
    };
    add_qpci_address(&opts, &(QPCIAddress) { .devfn = QPCI_DEVFN(4, 0) });

    qos_node_create_driver("ES1370", es1370_create);
    qos_node_consumes("ES1370", "pci-bus", &opts);
    qos_node_produces("ES1370", "pci-device");
    qos_add_test("dma-boundaries", "ES1370", es1370_dma_boundaries, NULL);
    qos_add_test("uart", "ES1370", es1370_uart_test, NULL);
}

libqos_init(es1370_register_nodes);
