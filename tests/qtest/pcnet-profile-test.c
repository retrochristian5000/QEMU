/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "hw/net/mii.h"

#define PCNET_CONFIG 0x80002000U
#define PCNET_IO 0xc000

static void config_write(QTestState *qts, unsigned reg, uint32_t value)
{
    qtest_outl(qts, 0xcf8, PCNET_CONFIG | reg);
    qtest_outl(qts, 0xcfc, value);
}

static uint32_t config_read(QTestState *qts, unsigned reg)
{
    qtest_outl(qts, 0xcf8, PCNET_CONFIG | reg);
    return qtest_inl(qts, 0xcfc);
}

static void csr_write(QTestState *qts, unsigned reg, uint16_t value)
{
    qtest_outw(qts, PCNET_IO + 0x12, reg);
    qtest_outw(qts, PCNET_IO + 0x10, value);
}

static uint16_t csr_read(QTestState *qts, unsigned reg)
{
    qtest_outw(qts, PCNET_IO + 0x12, reg);
    return qtest_inw(qts, PCNET_IO + 0x10);
}

static void test_am79c970a(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    bool explicit = profile != 0;
    const char *models[] = {
        "pcnet-generic", "am79c970a-pci", "pcnet-pci-ii-kt2", "pcnet",
    };
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device %s,id=nic0,addr=4,romfile=",
                                 models[profile]);
    QDict *reply = qtest_qmp(qts, "{'execute':'qom-get',"
                                "'arguments':{'path':'/machine/peripheral/nic0',"
                                "'property':'busnr'}}");

    g_assert_true(qdict_haskey(reply, "return"));
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, 0);
    qobject_unref(reply);

    g_assert_cmphex(config_read(qts, 0), ==, 0x20001022);
    config_write(qts, 0x10, UINT32_MAX);
    g_assert_cmphex(config_read(qts, 0x10), ==, 0xffffffe1);
    config_write(qts, 0x14, UINT32_MAX);
    g_assert_cmphex(config_read(qts, 0x14), ==, 0xffffffe0);
    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 0x14, 0xe0000000);
    config_write(qts, 4, 1);

    /* PCI PCnet retains the extended register selector. */
    qtest_outw(qts, PCNET_IO + 0x12, 0xffff);
    g_assert_cmphex(qtest_inw(qts, PCNET_IO + 0x12), ==, 0x7f);
    g_assert_cmphex(csr_read(qts, 88), ==, 0x1003);
    g_assert_cmphex(csr_read(qts, 89), ==, 0x0262);
    g_assert_cmphex(csr_read(qts, 100), ==, explicit ? 0x0600 : 0x0200);
    if (explicit) {
        config_write(qts, 0x40, UINT32_MAX);
        g_assert_cmphex(config_read(qts, 0x40), ==, 0);
        csr_write(qts, 100, 0x1234);
        g_assert_cmphex(csr_read(qts, 100), ==, 0x1234);
        qtest_inw(qts, PCNET_IO + 0x14);
        g_assert_cmphex(csr_read(qts, 100), ==, 0x0600);

        csr_write(qts, 47, 0x000f);
        g_assert_cmphex(csr_read(qts, 47), ==, 0);
        csr_write(qts, 46, 0);
        /* Disable receiver and transmitter; exercise only the counter. */
        csr_write(qts, 15, 3);
        csr_write(qts, 0, 2);
        qtest_clock_step(qts, 300);
        g_assert_cmpuint(csr_read(qts, 46), ==, 10);
        qtest_clock_step(qts, 300);
        g_assert_cmpuint(csr_read(qts, 46), ==, 20);
        csr_write(qts, 0, 4);
    }
    qtest_quit(qts);
}

static void test_pci_ii_kt2_aprom(gconstpointer opaque)
{
    const char *model = opaque;
    const uint8_t mac[] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                "-device %s,addr=4,romfile=,"
                                "mac=52:54:00:12:34:56", model);
    uint8_t prom[16];
    uint16_t sum = 0;

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);

    for (unsigned i = 0; i < sizeof(prom); i++) {
        prom[i] = qtest_inb(qts, PCNET_IO + i);
        if (i != 12 && i != 13) {
            sum += prom[i];
        }
    }
    g_assert_cmpmem(prom, sizeof(mac), mac, sizeof(mac));
    g_assert_cmphex(prom[9], ==, 0x11);
    g_assert_cmphex(prom[14], ==, 0x57);
    g_assert_cmphex(prom[15], ==, 0x57);
    g_assert_cmphex(prom[12] | (prom[13] << 8), ==, sum);

    qtest_inw(qts, PCNET_IO + 0x14);
    for (unsigned i = 0; i < 3; i++) {
        g_assert_cmphex(csr_read(qts, 12 + i), ==,
                        mac[2 * i] | (mac[2 * i + 1] << 8));
    }
    qtest_quit(qts);
}

/*
 * A periodic descriptor poll must signal completion without another
 * CSR access, and TXSTRT must not change the driver's interrupt mask.
 */
static void test_am79c970a_tx_poll(gconstpointer opaque)
{
    bool start_irq = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                               "-device am79c970a-pci,addr=4,romfile=");
    const uint32_t init = 0x100000;
    const uint32_t ring = 0x101000;
    const uint32_t packet = 0x102000;
    uint8_t initblk[24] = { 0 };
    uint8_t frame[60] = { 0 };
    uint8_t irq = 11;
    uint16_t csr4 = start_irq ? 0x0111 : 0x0115;

    /* Route all four PIIX PIRQs to IRQ11. */
    qtest_outl(qts, 0xcf8, 0x80000860);
    qtest_outl(qts, 0xcfc, 0x0b0b0b0b);
    qtest_irq_intercept_in(qts, "ioapic");
    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5); /* I/O and PCI bus master */

    /* Style 0 initialization block: receive disabled, one TX descriptor. */
    initblk[0] = 1;
    qtest_memwrite(qts, init, initblk, sizeof(initblk));
    qtest_writel(qts, init + 20, ring);
    memset(frame, 0xff, 6);
    frame[6] = 2;
    frame[12] = 0x08;
    qtest_memwrite(qts, packet, frame, sizeof(frame));
    qtest_writel(qts, ring, packet); /* initially host owned */
    qtest_writew(qts, ring + 4, (uint16_t)-sizeof(frame));
    qtest_writew(qts, ring + 6, 0);

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 46, 0);
    csr_write(qts, 47, 0);
    /* Mask IDON and optionally TINT, so TXSTRT is tested independently. */
    csr_write(qts, 3, start_irq ? 0x0300 : 0x0100);
    csr_write(qts, 4, csr4);
    csr_write(qts, 0, 0x0043); /* INIT, STRT, IENA */
    csr_write(qts, 0, 0x0140); /* acknowledge IDON, preserve IENA */
    g_assert_false(qtest_get_irq(qts, irq));

    /* OWN, STP and ENP; do not issue transmit demand. */
    qtest_writel(qts, ring, packet | 0x83000000);
    qtest_clock_step(qts, 65536 * 30);
    /* Inspect DMA writeback and interrupt before touching NIC registers. */
    g_assert_cmphex(qtest_readl(qts, ring) & 0xc0000000, ==, 0);
    g_assert_true(qtest_get_irq(qts, irq));
    g_assert_cmphex(csr_read(qts, 0) & 0x0280, ==, 0x0280);
    g_assert_cmphex(csr_read(qts, 4) & 0x000c, ==, (csr4 & 4) | 8);

    csr_write(qts, 0, 0x0240); /* acknowledge TINT */
    g_assert_cmpint(qtest_get_irq(qts, irq), ==, start_irq);
    csr_write(qts, 4, csr4 | 8); /* W1C TXSTRT */
    g_assert_false(qtest_get_irq(qts, irq));
    qtest_quit(qts);
}

/* No register reads may rescue a stalled descriptor timer in this test. */
static void test_poll_lifecycle(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    const char *model = scenario & 4 ? "am79c970a-pci" : "pcnet-generic";
    unsigned action = scenario & 3;
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=", model);
    const uint32_t init = 0x100000, ring = 0x101000, packet = 0x102000;
    const int64_t period = 65536 * 30;
    uint8_t frame[60] = { 0 };

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    qtest_memwrite(qts, init, (uint8_t[24]) { 1 }, 24);
    qtest_writel(qts, init + 20, ring);
    memset(frame, 0xff, 6);
    frame[6] = 2;
    frame[12] = 8;
    qtest_memwrite(qts, packet, frame, sizeof(frame));
    qtest_writel(qts, ring, packet);
    qtest_writew(qts, ring + 4, (uint16_t)-sizeof(frame));
    qtest_writew(qts, ring + 6, 0);

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 46, 0);
    csr_write(qts, 47, 0);
    csr_write(qts, 0, 3);

    if (action == 0) {
        csr_write(qts, 5, 1);       /* Suspend. */
    } else if (action == 1) {
        csr_write(qts, 4, 0x1115);  /* Disable polling. */
    }

    qtest_writel(qts, ring, packet | 0x83000000);
    if (action == 2) {
        qtest_inw(qts, PCNET_IO + 0x14); /* Software reset. */
        qtest_clock_step(qts, 2 * period);
        g_assert_cmphex(qtest_readl(qts, ring), ==, packet | 0x83000000);
        g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 4);
    } else {
        qtest_clock_step(qts, 2 * period);
        g_assert_cmphex(qtest_readl(qts, ring), ==, packet | 0x83000000);

        if (action == 0) {
            csr_write(qts, 5, 0);
        } else {
            csr_write(qts, 4, 0x0115);
        }

        qtest_clock_step(qts, 2 * period);
        g_assert_cmphex(qtest_readl(qts, ring) & 0xc0000000, ==, 0);
        g_assert_cmphex(csr_read(qts, 0) & 0x0200, ==, 0x0200);
    }

    qtest_quit(qts);
}

/*
 * Exercise a DOS NDIS-style stop/restart without a guest driver binary.
 * Only the documented CSR0/CSR15 state transitions are asserted.
 */
static void test_dos_stop_restart(gconstpointer opaque)
{
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 4);

    /* Enable both engines, then stop before changing the mode. */
    csr_write(qts, 15, 0);
    csr_write(qts, 0, 2);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 0x0032);
    csr_write(qts, 0, 4);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 4);

    /* A subsequent start with DTX set must not resurrect TXON. */
    csr_write(qts, 15, 2);
    csr_write(qts, 0, 2);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 0x0022);
    csr_write(qts, 0, 4);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 4);

    /* DRX and DTX together must leave both engines disabled. */
    csr_write(qts, 15, 3);
    csr_write(qts, 0, 2);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 2);
    csr_write(qts, 0, 4);
    csr_write(qts, 15, 0);
    csr_write(qts, 0, 2);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 0x0032);
    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 0) & 0x0037, ==, 4);
    qtest_quit(qts);
}

static void shared_csr_write(QTestState *qts, unsigned io,
                             unsigned reg, uint16_t val)
{
    qtest_outw(qts, io + 0x12, reg);
    qtest_outw(qts, io + 0x10, val);
}

static uint16_t shared_csr_read(QTestState *qts, unsigned io, unsigned reg)
{
    qtest_outw(qts, io + 0x12, reg);
    return qtest_inw(qts, io + 0x10);
}

static void test_pcnet_irq10_shared(gconstpointer opaque)
{
    bool same_pirq = GPOINTER_TO_INT(opaque);
    unsigned slots[4] = { 4, 5, 6, 7 };
    GString *args = g_string_new("-M pc -nodefaults");
    QTestState *qts;

    for (unsigned i = 0; i < 4; i++) {
        if (same_pirq) {
            slots[i] = 4 + 4 * i;
        }
        g_string_append_printf(args, " -device pcnet,addr=%x,romfile=",
                               slots[i]);
    }
    qts = qtest_init(args->str);
    g_string_free(args, true);
    qtest_irq_intercept_in(qts, "ioapic");

    /* IRQ10 and IRQ11 use level-triggered PCI signaling. */
    qtest_outb(qts, 0x4d1, qtest_inb(qts, 0x4d1) | 0x0c);
    qtest_outl(qts, 0xcf8, 0x80000860);
    qtest_outl(qts, 0xcfc, 0x0a0a0a0a);
    for (unsigned i = 0; i < 4; i++) {
        unsigned cfg = 0x80000000U | (slots[i] << 11);
        unsigned io = PCNET_IO + 0x20 * i;

        qtest_outl(qts, 0xcf8, cfg | 0x10);
        qtest_outl(qts, 0xcfc, io | 1);
        qtest_outl(qts, 0xcf8, cfg | 4);
        qtest_outl(qts, 0xcfc, 1);
        shared_csr_write(qts, io, 0, 0x0040);
        shared_csr_write(qts, io, 4, 0x0195);
        g_assert_true(qtest_get_irq(qts, 10));
        g_assert_cmphex(shared_csr_read(qts, io, 4) & 0xc0, ==, 0x40);
        g_assert_cmphex(shared_csr_read(qts, io, 0) & 0xc0, ==, 0xc0);
        g_assert_true(qtest_get_irq(qts, 10));
    }

    /* Rewriting routing must not drop pending requests. Slot 4 uses PIRQD. */
    qtest_outl(qts, 0xcf8, 0x80000860);
    qtest_outl(qts, 0xcfc, 0x0a0a0a0a);
    g_assert_true(qtest_get_irq(qts, 10));
    qtest_outl(qts, 0xcfc, 0x0b0a0a0a);
    g_assert_true(qtest_get_irq(qts, 11));
    g_assert_cmpint(qtest_get_irq(qts, 10), ==, !same_pirq);
    qtest_outl(qts, 0xcfc, 0x0a0a0a0a);
    g_assert_false(qtest_get_irq(qts, 11));
    g_assert_true(qtest_get_irq(qts, 10));

    /* Acknowledge three peers. PCnet at slot 4 must still hold IRQ10. */
    for (unsigned i = 1; i < 4; i++) {
        unsigned io = PCNET_IO + 0x20 * i;

        shared_csr_write(qts, io, 4, 0x0155);
        g_assert_cmphex(shared_csr_read(qts, io, 4) & 0x40, ==, 0);
        g_assert_true(qtest_get_irq(qts, 10));
    }

    /* Masking is not acknowledgement; enabling restores the level. */
    shared_csr_write(qts, PCNET_IO, 0, 0);
    g_assert_false(qtest_get_irq(qts, 10));
    g_assert_cmphex(shared_csr_read(qts, PCNET_IO, 4) & 0x40, ==, 0x40);
    shared_csr_write(qts, PCNET_IO, 0, 0x0040);
    g_assert_true(qtest_get_irq(qts, 10));
    shared_csr_write(qts, PCNET_IO, 4, 0x0155);
    g_assert_false(qtest_get_irq(qts, 10));
    g_assert_cmphex(shared_csr_read(qts, PCNET_IO, 0) & 0x80, ==, 0);
    qtest_quit(qts);
}

static void test_ring_conversion(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device %s,addr=4,romfile=", models[profile]);

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);

    for (unsigned int exponent = 0; exponent <= 9; exponent++) {
        csr_write(qts, 92, (exponent << 12) | 0x0555);
        g_assert_cmphex(csr_read(qts, 92), ==,
                        (uint16_t)(0u - (1u << exponent)));
    }
    csr_write(qts, 92, 0xf000);
    g_assert_cmphex(csr_read(qts, 92), ==, 0xfe00);

    /* STOP and software reset do not change the converted value. */
    csr_write(qts, 15, 3);
    csr_write(qts, 0, 2);
    csr_write(qts, 92, 0x1000);
    csr_write(qts, 0, 4);
    g_assert_cmphex(csr_read(qts, 92), ==, 0xfe00);
    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 92), ==, 0xfe00);
    qtest_quit(qts);
}

static void test_bus_timing_registers(gconstpointer opaque)
{
    bool explicit = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device %s,addr=4,romfile=",
                                 explicit ? "am79c970a-pci" : "pcnet-generic");
    uint16_t timeout_default = explicit ? 0x0600 : 0x0200;

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(csr_read(qts, 82), ==, 0);
    g_assert_cmphex(csr_read(qts, 100), ==, timeout_default);
    csr_write(qts, 82, 510);
    csr_write(qts, 100, 256);
    g_assert_cmpuint(csr_read(qts, 82), ==, 510);
    g_assert_cmpuint(csr_read(qts, 100), ==, 256);

    csr_write(qts, 15, 3);
    csr_write(qts, 0, 2);
    csr_write(qts, 82, 42);
    csr_write(qts, 100, 42);
    csr_write(qts, 0, 4);
    g_assert_cmpuint(csr_read(qts, 82), ==, 510);
    g_assert_cmpuint(csr_read(qts, 100), ==, 256);

    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 82), ==, 0);
    g_assert_cmphex(csr_read(qts, 100), ==, timeout_default);
    qtest_quit(qts);
}

static void test_csr80(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    const uint16_t expected[] = { 0x1410, 0x245a, 0x2410 };
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device %s,addr=4,romfile=",
                                 models[profile]);

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(csr_read(qts, 80), ==, 0x1410);
    csr_write(qts, 80, 0xe45a);
    g_assert_cmphex(csr_read(qts, 80), ==, expected[profile]);

    /* Running writes must not change the threshold configuration. */
    csr_write(qts, 15, 3);
    csr_write(qts, 0, 2);
    csr_write(qts, 80, 0x1805);
    g_assert_cmphex(csr_read(qts, 80), ==, expected[profile]);

    /* Suspend permits configuration on the explicit silicon profiles. */
    csr_write(qts, 5, 1);
    csr_write(qts, 80, 0x1805);
    g_assert_cmphex(csr_read(qts, 80), ==,
                    profile == 1 ? 0x1805 :
                    profile == 2 ? 0x1810 : 0x1410);

    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 80), ==, 0x1410);
    qtest_quit(qts);
}

static void bcr_write(QTestState *qts, unsigned reg, uint16_t value)
{
    qtest_outw(qts, PCNET_IO + 0x12, reg);
    qtest_outw(qts, PCNET_IO + 0x16, value);
}

static uint16_t bcr_read(QTestState *qts, unsigned reg)
{
    qtest_outw(qts, PCNET_IO + 0x12, reg);
    return qtest_inw(qts, PCNET_IO + 0x16);
}

/* BCR19: EEN=0x10, CS=4, SK=2, DI/DO=1. */
static void pcnet_eeprom_shift(QTestState *qts, unsigned value, unsigned bits)
{
    for (unsigned i = bits; i > 0; i--) {
        uint16_t pins = 0x14 | ((value >> (i - 1)) & 1);

        bcr_write(qts, 19, pins);
        bcr_write(qts, 19, pins | 2);
    }
}

static void pcnet_eeprom_command(QTestState *qts, unsigned command)
{
    bcr_write(qts, 19, 0x10);
    bcr_write(qts, 19, 0x14);
    pcnet_eeprom_shift(qts, command, 9);
}

static uint16_t pcnet_eeprom_word(QTestState *qts, unsigned addr)
{
    uint16_t word = 0;

    pcnet_eeprom_command(qts, 0x180 | addr);
    g_assert_cmphex(bcr_read(qts, 19) & 1, ==, 0);
    for (unsigned i = 0; i < 16; i++) {
        bcr_write(qts, 19, 0x14);
        bcr_write(qts, 19, 0x16);
        word = (word << 1) | (bcr_read(qts, 19) & 1);
    }
    bcr_write(qts, 19, 0x10);
    return word;
}

static void test_pcnet_eeprom(gconstpointer opaque)
{
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                "-device %s,addr=4,romfile=,"
                                "mac=52:54:00:12:34:56", model);
    unsigned sum = 0;

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(bcr_read(qts, 19) & 0xe000, ==, 0xa000);
    g_assert_cmphex(pcnet_eeprom_word(qts, 0), ==, 0x5452);
    g_assert_cmphex(pcnet_eeprom_word(qts, 1), ==, 0x1200);
    g_assert_cmphex(pcnet_eeprom_word(qts, 2), ==, 0x5634);
    for (unsigned i = 0; i < 18; i++) {
        uint16_t word = pcnet_eeprom_word(qts, i);

        sum += (word & 0xff) + (word >> 8);
    }
    g_assert_cmphex(sum & 0xff, ==, 0xff);

    /* APROM writes affect the shadow, not the serial EEPROM. */
    bcr_write(qts, 2, 0x0102);
    qtest_outb(qts, PCNET_IO, 0x60);
    g_assert_cmphex(qtest_inb(qts, PCNET_IO), ==, 0x60);
    g_assert_cmphex(pcnet_eeprom_word(qts, 0), ==, 0x5452);
    bcr_write(qts, 19, 0x4000);
    g_assert_cmphex(bcr_read(qts, 19) & 0xe000, ==, 0xa000);
    g_assert_cmphex(qtest_inb(qts, PCNET_IO), ==, 0x52);

    /* A software reset preserves EEPROM contents and validity. */
    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(bcr_read(qts, 19) & 0xe000, ==, 0xa000);
    g_assert_cmphex(pcnet_eeprom_word(qts, 0), ==, 0x5452);

    /* Write a spare erased word using the existing Microwire engine. */
    pcnet_eeprom_command(qts, 0x130);
    bcr_write(qts, 19, 0x10);
    pcnet_eeprom_command(qts, 0x152);
    pcnet_eeprom_shift(qts, 0x1234, 16);
    bcr_write(qts, 19, 0x10);
    g_assert_cmphex(pcnet_eeprom_word(qts, 18), ==, 0x1234);

    /* A bad configuration checksum invalidates PVALID, not APROM. */
    pcnet_eeprom_command(qts, 0x1c0);
    bcr_write(qts, 19, 0x10);
    bcr_write(qts, 19, 0x4000);
    g_assert_cmphex(bcr_read(qts, 19) & 0xe000, ==, 0x2000);
    g_assert_cmphex(qtest_inb(qts, PCNET_IO), ==, 0x52);

    pcnet_eeprom_command(qts, 0x140);
    pcnet_eeprom_shift(qts, 0x5452, 16);
    bcr_write(qts, 19, 0x10);
    pcnet_eeprom_command(qts, 0x100);
    bcr_write(qts, 19, 0x10);
    bcr_write(qts, 19, 0x4000);
    g_assert_cmphex(bcr_read(qts, 19) & 0xe000, ==, 0xa000);
    qtest_quit(qts);
}


static uint16_t phy_read(QTestState *qts, unsigned phy, unsigned reg)
{
    bcr_write(qts, 33, (phy << 5) | reg);
    return bcr_read(qts, 34);
}

static void test_am79c971(gconstpointer opaque)
{
    bool external = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device am79c971-pci,addr=4,romfile=,"
                                 "external-phy=%s", external ? "on" : "off");

    g_assert_cmphex(config_read(qts, 0), ==, 0x20001022);
    g_assert_cmphex(config_read(qts, 8) & 0xff, ==, 0x21);
    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(csr_read(qts, 88), ==, 0x3003);
    g_assert_cmphex(csr_read(qts, 89), ==, 0x1262);
    g_assert_cmphex(bcr_read(qts, 35), ==, 0x1022);
    g_assert_cmphex(bcr_read(qts, 32) & 0x4000, ==,
                    external ? 0x4000 : 0);
    bcr_write(qts, 33, 0xffff);
    g_assert_cmphex(bcr_read(qts, 33), ==, 0x03ff);
    g_assert_cmphex(phy_read(qts, 31, MII_BMSR) &
                    (MII_BMSR_10T_MODES | MII_BMSR_100TX_MODES), ==,
                    MII_BMSR_10T_MODES);
    g_assert_cmphex(phy_read(qts, 1, MII_BMSR), ==, 0xffff);
    if (external) {
        g_assert_cmphex(phy_read(qts, 0, MII_PHYID1), ==, DP83840_PHYID1);
        g_assert_cmphex(phy_read(qts, 0, MII_PHYID2), ==, DP83840_PHYID2);
        g_assert_cmphex(phy_read(qts, 0, MII_BMSR) &
                        MII_BMSR_100TX_MODES, ==, MII_BMSR_100TX_MODES);
        bcr_write(qts, 33, MII_BMCR);
        bcr_write(qts, 34, MII_BMCR_SPEED100 | MII_BMCR_FD);
        g_assert_cmphex(phy_read(qts, 0, MII_BMCR), ==,
                        MII_BMCR_SPEED100 | MII_BMCR_FD);
        bcr_write(qts, 34, MII_BMCR_RESET);
        g_assert_cmphex(phy_read(qts, 0, MII_BMCR), ==, MII_BMCR_AUTOEN);
    } else {
        g_assert_cmphex(phy_read(qts, 0, MII_BMSR), ==, 0xffff);
    }
    qtest_quit(qts);
}

static void test_csr122(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=", models[profile]);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    uint8_t frame[60] = { 0 }, received[68], sentinel[68];
    unsigned pad = profile ? 2 : 0;
    unsigned i;

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    g_assert_cmphex(csr_read(qts, 122), ==, 0);

    /* Style 0, one descriptor per ring, promiscuous internal loopback. */
    memset(sentinel, 0xa5, sizeof(sentinel));
    for (i = 0; i < sizeof(frame); i++) {
        frame[i] = i;
    }
    memset(frame, 0xff, 6);
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0x80 }, 24);
    qtest_writel(qts, init + 16, rx);
    qtest_writel(qts, init + 20, tx);
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));
    qtest_memwrite(qts, rxbuf, sentinel, sizeof(sentinel));
    qtest_writel(qts, rx, rxbuf | 0x80000000);
    qtest_writew(qts, rx + 4, (uint16_t)-128);
    qtest_writew(qts, rx + 6, 0);
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-sizeof(frame));
    qtest_writew(qts, tx + 6, 0);

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    /* CSR122 is writable while running on both explicit profiles. */
    csr_write(qts, 122, 0xffff);
    g_assert_cmphex(csr_read(qts, 122), ==, !!profile);
    qtest_writel(qts, tx, txbuf | 0x83000000);
    csr_write(qts, 0, 8);
    g_assert_cmphex(qtest_readl(qts, rx) & 0xc3000000, ==, 0x03000000);
    g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xfff, ==, 64);
    qtest_memread(qts, rxbuf, received, sizeof(received));
    if (pad) {
        g_assert_cmphex(received[0], ==, 0);
        g_assert_cmphex(received[1], ==, 0);
    }
    g_assert_cmpmem(received + pad, sizeof(frame), frame, sizeof(frame));
    g_assert_cmphex(received[64 + pad], ==, 0xa5);

    csr_write(qts, 0, 4);
    g_assert_cmphex(csr_read(qts, 122), ==, !!profile);
    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 122), ==, 0);
    qtest_quit(qts);
}

/* DHCP-sized Ethernet frames remain opaque; verify RX address status. */
static void test_dhcp_address_match(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    const char *model = scenario & 4 ? "am79c971-pci" : "am79c970a-pci";
    unsigned kind = scenario & 3;
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=", model);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    const uint8_t mac[6] = { 2, 0, 0, 0, 0, 1 };
    const uint16_t expected[] = { 0x10, 0x40, 0, 0x10 };
    uint8_t frame[342] = { 0 }, received[342];

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    bcr_write(qts, 20, 2);
    qtest_memwrite(qts, init, (uint8_t[28]) {
        0x44, kind == 3 ? 0 : 0x80
    }, 28);
    qtest_memwrite(qts, init + 4, mac, sizeof(mac));
    qtest_writel(qts, init + 20, rx);
    qtest_writel(qts, init + 24, tx);

    memcpy(frame, mac, sizeof(mac));
    if (kind == 0 || kind == 3) {
        memset(frame, 0xff, 6);
    } else if (kind == 2) {
        frame[5] = 2;
    }
    frame[6] = 2;
    frame[11] = 3;
    frame[12] = 8;
    frame[14] = 0x45;
    frame[16] = 1;
    frame[17] = 72;
    frame[23] = 17;
    frame[34 + 1] = 67;
    frame[34 + 3] = 68;
    frame[34 + 4] = 1;
    frame[34 + 5] = 52;
    frame[42] = 2;
    frame[43] = 1;
    frame[44] = 6;
    memcpy(frame + 42 + 28, mac, sizeof(mac));
    memcpy(frame + 42 + 236, (uint8_t[]) { 99, 130, 83, 99,
                                          53, 1, 2, 255 }, 8);
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));
    qtest_memwrite(qts, rx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, rx, rxbuf);
    qtest_writew(qts, rx + 4, (uint16_t)-512);
    qtest_writew(qts, rx + 6, 0x8000);
    qtest_memwrite(qts, tx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-sizeof(frame));

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writew(qts, tx + 6, 0x8300);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xc370, ==,
                    0x0300 | expected[kind]);
    g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xfff, ==, sizeof(frame) + 4);
    qtest_memread(qts, rxbuf, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), frame, sizeof(frame));
    qtest_quit(qts);
}

/*
 * DSL-era PPPoE is ordinary Ethernet to PCnet. Preserve discovery
 * and session frames, including the standard 1492-byte IP MTU.
 */
static void test_pppoe_frame(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    const char *model = scenario & 4 ? "am79c971-pci" : "am79c970a-pci";
    unsigned kind = scenario & 3;
    bool control = scenario & 8;
    bool broadcast = !control && !kind;
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=", model);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    const uint8_t mac[6] = { 2, 0, 0, 0, 0, 1 };
    uint8_t frame[1514] = { 0 }, received[1518];
    unsigned len = control || !kind ? 60 : 1512 + kind;
    unsigned ip_len = len - 22;
    unsigned ppp_len = ip_len + 2;
    uint32_t sum = 0;

    memcpy(frame, mac, sizeof(mac));
    frame[6] = 2;
    frame[11] = 3;
    frame[12] = 0x88;
    frame[13] = control || !kind ? 0x63 : 0x64;
    frame[14] = 0x11;
    if (control) {
        /* RFC 2516 unicast discovery and termination messages. */
        static const uint8_t codes[] = { 0x07, 0x19, 0x65, 0xa7 };

        frame[15] = codes[kind];
        if (kind >= 2) {
            frame[17] = 1;
        }
        if (kind != 3) {
            frame[19] = 4;
            frame[20] = 0x01;
            frame[21] = 0x01; /* Empty Service-Name tag. */
        }
        if (kind == 0) {
            frame[19] = 12;
            frame[24] = 0x01;
            frame[25] = 0x02; /* AC-Name tag. */
            frame[27] = 4;
            memcpy(frame + 28, "test", 4);
        }
    } else if (!kind) {
        /* PADI with a zero-length Service-Name tag and Ethernet padding. */
        memset(frame, 0xff, 6);
        frame[15] = 0x09;
        frame[19] = 4;
        frame[20] = 0x01;
        frame[21] = 0x01;
    } else {
        /* PPP session carrying an IPv4 UDP datagram with no UDP checksum. */
        frame[17] = 1;
        frame[18] = ppp_len >> 8;
        frame[19] = ppp_len;
        frame[21] = 0x21;
        frame[22] = 0x45;
        frame[24] = ip_len >> 8;
        frame[25] = ip_len;
        frame[30] = 64;
        frame[31] = 17;
        memcpy(frame + 34, (uint8_t[]) { 192, 0, 2, 1 }, 4);
        memcpy(frame + 38, (uint8_t[]) { 192, 0, 2, 2 }, 4);
        for (unsigned i = 22; i < 42; i += 2) {
            sum += (frame[i] << 8) | frame[i + 1];
        }
        sum = (sum & 0xffff) + (sum >> 16);
        sum = (sum & 0xffff) + (sum >> 16);
        frame[32] = (~sum >> 8) & 0xff;
        frame[33] = ~sum & 0xff;
        frame[42] = 0x12;
        frame[43] = 0x34;
        frame[44] = 0x12;
        frame[45] = 0x35;
        frame[46] = (ip_len - 20) >> 8;
        frame[47] = ip_len - 20;
        for (unsigned i = 50; i < len; i++) {
            frame[i] = i & 0xff;
        }
    }

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    bcr_write(qts, 20, 2);
    qtest_memwrite(qts, init, (uint8_t[28]) { 0x44, 0 }, 28);
    qtest_memwrite(qts, init + 4, mac, sizeof(mac));
    qtest_writel(qts, init + 20, rx);
    qtest_writel(qts, init + 24, tx);
    qtest_memwrite(qts, txbuf, frame, len);
    qtest_memwrite(qts, rx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, rx, rxbuf);
    qtest_writew(qts, rx + 4, (uint16_t)-sizeof(received));
    qtest_writew(qts, rx + 6, 0x8000);
    qtest_memwrite(qts, tx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-len);
    csr_write(qts, 4, 0x0915 | 0x0400);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writew(qts, tx + 6, 0x8300);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readw(qts, tx + 6) & 0xc000, ==, 0);
    g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xc370, ==,
                    0x0300 | (broadcast ? 0x10 : 0x40));
    g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xfff, ==, len + 4);
    qtest_memread(qts, rxbuf, received, len);
    g_assert_cmpmem(received, len, frame, len);
    qtest_quit(qts);
}

static void test_rx_descriptor_chain(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=", models[profile]);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    enum { RING_SIZE = 4, BUF_SIZE = 384 };
    uint8_t frame[1514], received[BUF_SIZE];
    const size_t sizes[] = { 60, sizeof(frame) };

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0x80 }, 24);
    qtest_writel(qts, init + 16, rx | (2U << 29));
    qtest_writel(qts, init + 20, tx);

    for (unsigned int i = 0; i < sizeof(frame); i++) {
        frame[i] = i;
    }
    memset(frame, 0xff, 6);
    frame[12] = 0x08;
    frame[13] = 0x00;
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-sizeof(frame));
    qtest_writew(qts, tx + 6, 0);

    for (unsigned int pass = 0; pass < ARRAY_SIZE(sizes); pass++) {
        size_t size = sizes[pass];
        unsigned int start = pass ? 1 : 0;
        unsigned int used = (size + 4 + BUF_SIZE - 1) / BUF_SIZE;

        for (unsigned int i = 0; i < RING_SIZE; i++) {
            qtest_writel(qts, rx + i * 8,
                         (rxbuf + i * BUF_SIZE) | 0x80000000);
            qtest_writew(qts, rx + i * 8 + 4, (uint16_t)-BUF_SIZE);
            qtest_writew(qts, rx + i * 8 + 6, 0);
        }

        if (!pass) {
            csr_write(qts, 1, init & 0xffff);
            csr_write(qts, 2, init >> 16);
            csr_write(qts, 0, 3);
        }
        qtest_writew(qts, tx + 4, (uint16_t)-size);
        qtest_writel(qts, tx, txbuf | 0x83000000);
        csr_write(qts, 0, 8);

        for (unsigned int i = 0; i < used; i++) {
            unsigned int slot = (start + i) % RING_SIZE;
            uint32_t desc = rx + slot * 8;
            size_t offset = i * BUF_SIZE;
            size_t payload = MIN(size - offset, BUF_SIZE);
            uint32_t flags = (i == 0 ? 0x02000000 : 0) |
                             (i == used - 1 ? 0x01000000 : 0);

            g_assert_cmphex(qtest_readl(qts, desc) & 0xc3000000, ==, flags);
            qtest_memread(qts, rxbuf + slot * BUF_SIZE, received, payload);
            g_assert_cmpmem(received, payload, frame + offset, payload);
            if (i == used - 1) {
                g_assert_cmphex(qtest_readw(qts, desc + 6) & 0xfff,
                                ==, size + 4);
            }
        }
        g_assert_cmphex(csr_read(qts, 0) & 0x0400, ==, 0x0400);
        csr_write(qts, 0, 0x0400);
    }

    qtest_quit(qts);
}

/*
 * NetBEUI-shaped 802.3/LLC frames through the DOS descriptor format.
 * The destination is the NetBIOS group, not broadcast or PROM mode.
 */
static void test_netbeui_frame(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    bool strip = scenario & 1;
    bool accept = !(scenario & 2);
    bool ethernet_ii = scenario & 4;
    bool boundary = scenario & 8;
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                               "-device pcnet,addr=4,romfile=");
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    uint8_t frame[60] = { 3, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 1,
                          0, 43, 0xf0, 0xf0, 0x03 };
    uint8_t received[80], sentinel[80];
    unsigned length = boundary ? 60 : 57;
    unsigned expected = strip && !ethernet_ii && !boundary ? 57 : 64;

    if (ethernet_ii) {
        frame[12] = 0x08;
        frame[13] = 0x00;
    } else if (boundary) {
        frame[13] = 46;
    }
    for (unsigned i = 17; i < length; i++) {
        frame[i] = i;
    }

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    /* LOOP and INTL; no promiscuous reception. */
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0 }, 24);
    /* Reflected Ethernet CRC for 03:00:00:00:00:01 gives hash 47. */
    qtest_writew(qts, init + 12, accept ? 0x8000 : 0);
    qtest_writel(qts, init + 16, rx);
    qtest_writel(qts, init + 20, tx);

    memset(sentinel, 0xa5, sizeof(sentinel));
    qtest_memwrite(qts, rxbuf, sentinel, sizeof(sentinel));
    qtest_writel(qts, rx, rxbuf | 0x80000000U);
    qtest_writew(qts, rx + 4, (uint16_t)-sizeof(received));
    qtest_writew(qts, rx + 6, 0);
    qtest_memwrite(qts, txbuf, frame, length);
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-length);
    qtest_writew(qts, tx + 6, 0);

    csr_write(qts, 4, 0x0915 | (strip ? 0x0400 : 0));
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writel(qts, tx, txbuf | 0x83000000U);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0);
    qtest_memread(qts, rxbuf, received, sizeof(received));
    if (accept) {
        g_assert_cmphex(qtest_readl(qts, rx) & 0xc3000000, ==, 0x03000000);
        g_assert_cmpuint(qtest_readw(qts, rx + 6) & 0xfff, ==, expected);
        g_assert_cmpmem(received, length, frame, length);
        if (expected == 64) {
            g_assert_cmpmem(received + length, 60 - length,
                            frame + length, 60 - length);
        }
        g_assert_cmpmem(received + expected, sizeof(received) - expected,
                        sentinel + expected, sizeof(sentinel) - expected);
        g_assert_cmphex(csr_read(qts, 0) & 0x0400, ==, 0x0400);
    } else {
        g_assert_cmphex(qtest_readl(qts, rx), ==, rxbuf | 0x80000000U);
        g_assert_cmpmem(received, sizeof(received), sentinel, sizeof(sentinel));
        g_assert_cmphex(csr_read(qts, 0) & 0x0400, ==, 0);
    }
    qtest_quit(qts);
}

/* Opaque binary payload, odd frame length, and a sparse receive ring. */
static void test_binary_payload(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=", models[profile]);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    enum { RING_SIZE = 4, BUF_SIZE = 128, FIRST_FRAGMENT = 31 };
    uint8_t frame[97], received[BUF_SIZE], sentinel[BUF_SIZE];

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0x80 }, 24);
    qtest_writel(qts, init + 16, rx | (2U << 29));
    qtest_writel(qts, init + 20, tx | (1U << 29));

    for (unsigned int i = 0; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)(i * 53);
    }
    memset(frame, 0xff, 6);
    frame[12] = 8;
    frame[13] = 0;
    /* TLS-shaped bytes are opaque to PCnet, not a real TLS session. */
    memcpy(frame + 54, (uint8_t[]) { 0x17, 0x03, 0x03, 0, 38 }, 5);
    qtest_memwrite(qts, txbuf, frame, FIRST_FRAGMENT);
    qtest_memwrite(qts, txbuf + BUF_SIZE, frame + FIRST_FRAGMENT,
                   sizeof(frame) - FIRST_FRAGMENT);

    memset(sentinel, 0xa5, sizeof(sentinel));
    for (unsigned int i = 0; i < RING_SIZE; i++) {
        uint32_t addr = rxbuf + i * BUF_SIZE;

        qtest_memwrite(qts, addr, sentinel, sizeof(sentinel));
        qtest_writel(qts, rx + i * 8, addr |
                     (i == RING_SIZE - 1 ? 0x80000000U : 0));
        qtest_writew(qts, rx + i * 8 + 4, (uint16_t)-BUF_SIZE);
        qtest_writew(qts, rx + i * 8 + 6, 0);
    }

    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-FIRST_FRAGMENT);
    qtest_writew(qts, tx + 6, 0);
    qtest_writel(qts, tx + 8, txbuf + BUF_SIZE);
    qtest_writew(qts, tx + 12,
                 (uint16_t)-(sizeof(frame) - FIRST_FRAGMENT));
    qtest_writew(qts, tx + 14, 0);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);

    /* The final receive descriptor is the only NIC-owned buffer. */
    qtest_writel(qts, tx + 8, (txbuf + BUF_SIZE) | 0x81000000U);
    qtest_writel(qts, tx, txbuf | 0x82000000U);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0);
    g_assert_cmphex(qtest_readl(qts, tx + 8) & 0xc0000000, ==, 0);
    for (unsigned int i = 0; i < RING_SIZE - 1; i++) {
        g_assert_cmphex(qtest_readl(qts, rx + i * 8), ==,
                        rxbuf + i * BUF_SIZE);
        qtest_memread(qts, rxbuf + i * BUF_SIZE, received, sizeof(received));
        g_assert_cmpmem(received, sizeof(received), sentinel, sizeof(sentinel));
    }
    g_assert_cmphex(qtest_readl(qts, rx + 24) & 0xc3000000, ==, 0x03000000);
    g_assert_cmphex(qtest_readw(qts, rx + 30) & 0xfff, ==, sizeof(frame) + 4);
    qtest_memread(qts, rxbuf + 3 * BUF_SIZE, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(frame), frame, sizeof(frame));
    g_assert_cmpmem(received + sizeof(frame) + 4,
                    BUF_SIZE - sizeof(frame) - 4, sentinel,
                    BUF_SIZE - sizeof(frame) - 4);
    g_assert_cmphex(csr_read(qts, 0) & 0x1600, ==, 0x0600);
    qtest_quit(qts);
}

/*
 * Historical record-shaped bytes are opaque to the NIC. Split the
 * five-byte record header across both TX and RX descriptor chains.
 */
static void test_legacy_tls_payload(gconstpointer opaque)
{
    unsigned version = GPOINTER_TO_UINT(opaque);
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                               "-device pcnet,addr=4,romfile=");
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    enum { TX_SPLIT = 55, RX_SPLIT = 57, STRIDE = 128 };
    uint8_t frame[97], received[101], tail[STRIDE];
    const uint8_t fcs[][4] = {
        { 0x7b, 0xd0, 0x36, 0xd4 },
        { 0xda, 0x40, 0x21, 0x3c },
    };

    for (unsigned i = 0; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)(i * 53);
    }
    memset(frame, 0xff, 6);
    frame[12] = 8;
    frame[13] = 0;
    memcpy(frame + 54, (uint8_t[]) { 0x17, 3, version, 0, 38 }, 5);

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0x80 }, 24);
    qtest_writel(qts, init + 16, rx | (1U << 29));
    qtest_writel(qts, init + 20, tx | (1U << 29));
    qtest_memwrite(qts, txbuf, frame, TX_SPLIT);
    qtest_memwrite(qts, txbuf + STRIDE, frame + TX_SPLIT,
                   sizeof(frame) - TX_SPLIT);
    memset(tail, 0xa5, sizeof(tail));
    for (unsigned i = 0; i < 2; i++) {
        qtest_memwrite(qts, rxbuf + i * STRIDE, tail, sizeof(tail));
        qtest_writel(qts, rx + i * 8, (rxbuf + i * STRIDE) | 0x80000000U);
        qtest_writew(qts, rx + i * 8 + 4, (uint16_t)-RX_SPLIT);
        qtest_writew(qts, rx + i * 8 + 6, 0);
    }
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-TX_SPLIT);
    qtest_writew(qts, tx + 6, 0);
    qtest_writel(qts, tx + 8, txbuf + STRIDE);
    qtest_writew(qts, tx + 12, (uint16_t)-(sizeof(frame) - TX_SPLIT));
    qtest_writew(qts, tx + 14, 0);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writel(qts, tx + 8, (txbuf + STRIDE) | 0x81000000U);
    qtest_writel(qts, tx, txbuf | 0x82000000U);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0);
    g_assert_cmphex(qtest_readl(qts, tx + 8) & 0xc0000000, ==, 0);
    g_assert_cmphex(qtest_readl(qts, rx) & 0xc3000000, ==, 0x02000000);
    g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xc3000000, ==, 0x01000000);
    g_assert_cmpuint(qtest_readw(qts, rx + 14) & 0xfff, ==, sizeof(received));
    qtest_memread(qts, rxbuf, received, RX_SPLIT);
    qtest_memread(qts, rxbuf + STRIDE, received + RX_SPLIT,
                  sizeof(received) - RX_SPLIT);
    g_assert_cmpmem(received, sizeof(frame), frame, sizeof(frame));
    g_assert_cmpmem(received + sizeof(frame), 4, fcs[version], 4);
    qtest_memread(qts, rxbuf + STRIDE + sizeof(received) - RX_SPLIT,
                  tail, 1);
    g_assert_cmphex(tail[0], ==, 0xa5);
    g_assert_cmphex(csr_read(qts, 0) & 0x1600, ==, 0x0600);
    qtest_quit(qts);
}

/* Complete 1x1 GIF89a fixture; the NIC must treat it as opaque data. */
static void test_gif_payload(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    bool supplied = scenario != 0;
    bool corrupt = scenario == 2;
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                               "-device pcnet,addr=4,romfile=");
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    static const uint8_t gif[] = {
        0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00,
        0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0x21,
        0xf9, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00,
        0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44,
        0x01, 0x00, 0x3b,
    };
    static const uint8_t fcs[] = {
        0x66, 0x26, 0xc6, 0x81
    };
    enum { PREFIX = 54, SPLIT = 57, STRIDE = 128 };
    uint8_t frame[PREFIX + sizeof(gif) + sizeof(fcs)] = { 0 };
    uint8_t received[sizeof(frame)], tail[STRIDE];
    unsigned tx_len = sizeof(frame) - (supplied ? 0 : sizeof(fcs));

    memset(frame, 0xff, 6);
    frame[6] = 2;
    frame[12] = 8;
    memcpy(frame + PREFIX, gif, sizeof(gif));
    memcpy(frame + PREFIX + sizeof(gif), fcs, sizeof(fcs));
    if (corrupt) {
        frame[sizeof(frame) - 1] ^= 1;
    }

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    qtest_memwrite(qts, init, (uint8_t[24]) {
        0x44 | (supplied ? 8 : 0), 0x80
    }, 24);
    qtest_writel(qts, init + 16, rx | (1U << 29));
    qtest_writel(qts, init + 20, tx);
    qtest_memwrite(qts, txbuf, frame, tx_len);
    memset(tail, 0xa5, sizeof(tail));
    for (unsigned i = 0; i < 2; i++) {
        qtest_memwrite(qts, rxbuf + i * STRIDE, tail, sizeof(tail));
        qtest_writel(qts, rx + i * 8, (rxbuf + i * STRIDE) | 0x80000000U);
        qtest_writew(qts, rx + i * 8 + 4, (uint16_t)-SPLIT);
        qtest_writew(qts, rx + i * 8 + 6, 0);
    }
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-tx_len);
    qtest_writew(qts, tx + 6, 0);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writel(qts, tx, txbuf | 0x83000000U);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0);
    g_assert_cmphex(qtest_readl(qts, rx) & 0xcb000000, ==, 0x02000000);
    g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xcb000000, ==,
                    corrupt ? 0x49000000 : 0x01000000);
    g_assert_cmpuint(qtest_readw(qts, rx + 14) & 0xfff, ==, sizeof(frame));
    qtest_memread(qts, rxbuf, received, SPLIT);
    qtest_memread(qts, rxbuf + STRIDE, received + SPLIT,
                  sizeof(received) - SPLIT);
    g_assert_cmpmem(received, sizeof(received), frame, sizeof(frame));
    qtest_memread(qts, rxbuf + STRIDE + sizeof(received) - SPLIT,
                  tail, 1);
    g_assert_cmphex(tail[0], ==, 0xa5);
    g_assert_cmphex(csr_read(qts, 0) & 0x1600, ==, 0x0600);
    qtest_quit(qts);
}

/* An overflow must not be reported as a successful packet transfer. */
static void test_frame_overflow(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    bool tx_overflow = scenario & 4;
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=",
                                 models[scenario & 3]);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    uint8_t frame[4093], received[128], sentinel[128];
    unsigned int size = tx_overflow ? sizeof(frame) : 97;

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0x80 }, 24);
    qtest_writel(qts, init + 16, rx);
    qtest_writel(qts, init + 20, tx);

    for (unsigned int i = 0; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)(i * 53);
    }
    memset(frame, 0xff, 6);
    frame[12] = 8;
    frame[13] = 0;
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));

    memset(sentinel, 0xa5, sizeof(sentinel));
    qtest_memwrite(qts, rxbuf, sentinel, sizeof(sentinel));
    qtest_writel(qts, rx, rxbuf | 0x80000000U);
    qtest_writew(qts, rx + 4, (uint16_t)-(tx_overflow ? 128 : 64));
    qtest_writew(qts, rx + 6, 0);
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-size);
    qtest_writew(qts, tx + 6, 0);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writel(qts, tx, txbuf | 0x83000000U);
    csr_write(qts, 0, 8);

    if (tx_overflow) {
        g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0x40000000);
        g_assert_cmphex(qtest_readw(qts, tx + 6) & 0x8000, ==, 0x8000);
        g_assert_cmphex(qtest_readl(qts, rx), ==, rxbuf | 0x80000000U);
        qtest_memread(qts, rxbuf, received, sizeof(received));
        g_assert_cmpmem(received, sizeof(received), sentinel, sizeof(sentinel));
        g_assert_cmphex(csr_read(qts, 0) & 0x0600, ==, 0x0200);
    } else {
        /* ERR, OFLO, BUFF and STP; no ENP or OWN. */
        g_assert_cmphex(qtest_readl(qts, rx) & 0xff000000, ==, 0x56000000);
        g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xfff, ==, 0);
        qtest_memread(qts, rxbuf, received, sizeof(received));
        g_assert_cmpmem(received, 64, frame, 64);
        g_assert_cmpmem(received + 64, 64, sentinel, 64);
        g_assert_cmphex(csr_read(qts, 0) & 0x0600, ==, 0x0600);
    }

    /* Reuse the rings for a valid frame without resetting the device. */
    csr_write(qts, 0, 0x0600);
    qtest_writel(qts, rx, rxbuf | 0x80000000U);
    qtest_writew(qts, rx + 4, (uint16_t)-128);
    qtest_writew(qts, rx + 6, 0);
    qtest_writew(qts, tx + 4, (uint16_t)-97);
    qtest_writew(qts, tx + 6, 0);
    qtest_writel(qts, tx, txbuf | 0x83000000U);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0);
    g_assert_cmphex(qtest_readl(qts, rx) & 0xc3000000, ==, 0x03000000);
    g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xfff, ==, 101);
    qtest_memread(qts, rxbuf, received, 97);
    g_assert_cmpmem(received, 97, frame, 97);
    g_assert_cmphex(csr_read(qts, 0) & 0x0634, ==, 0x0630);
    qtest_quit(qts);
}

/*
 * Standard MTU and one-byte-over boundary.  Mask IDON and TINT
 * to test BABL independently of normal transmit completion.
 */
static void test_pcnet_mtu_babble(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    bool wide = scenario & 1;
    bool no_fcs = scenario & 2;
    bool masked = scenario & 4;
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                               "-device pcnet,addr=4,romfile=");
    const uint32_t init = 0x100000, tx = 0x101000, txbuf = 0x102000;
    const unsigned limit = no_fcs ? 1518 : 1514;
    uint8_t frame[1519] = { 0 };
    uint8_t initblk[28] = { 1 }; /* DRX */
    uint16_t irq_mask = 0x0300 | (masked ? 0x4000 : 0);

    if (no_fcs) {
        initblk[0] |= 8; /* DXMTFCS */
    }
    memset(frame, 0xff, 6);
    frame[6] = 2;
    frame[12] = 8;
    for (unsigned i = 14; i < sizeof(frame); i++) {
        frame[i] = i;
    }

    qtest_irq_intercept_in(qts, "ioapic");
    qtest_outl(qts, 0xcf8, 0x80000860);
    qtest_outl(qts, 0xcfc, 0x0a0a0a0a);
    qtest_outb(qts, 0x4d1, qtest_inb(qts, 0x4d1) | 4);
    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    bcr_write(qts, 20, wide ? 2 : 0);
    qtest_memwrite(qts, init, initblk, wide ? 28 : 24);
    qtest_writel(qts, init + (wide ? 24 : 20), tx);
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));
    qtest_memwrite(qts, tx, (uint8_t[16]) { 0 }, 16);
    csr_write(qts, 3, irq_mask);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 0x0043);
    csr_write(qts, 0, 0x0140);
    g_assert_false(qtest_get_irq(qts, 10));

    /* Normal, oversized, then normal again on the same descriptor. */
    for (unsigned pass = 0; pass < 3; pass++) {
        bool oversized = pass == 1;
        unsigned len = limit + oversized;

        qtest_writew(qts, tx + 4, (uint16_t)-len);
        if (wide) {
            qtest_writel(qts, tx, txbuf);
            qtest_writel(qts, tx + 8, 0);
            qtest_writew(qts, tx + 6, 0x8300);
        } else {
            qtest_writew(qts, tx + 6, 0);
            qtest_writel(qts, tx, txbuf | 0x83000000U);
        }
        csr_write(qts, 0, 0x0048);
        if (wide) {
            g_assert_cmphex(qtest_readw(qts, tx + 6) & 0xc000, ==, 0);
        } else {
            g_assert_cmphex(qtest_readl(qts, tx) & 0xc0000000, ==, 0);
        }
        g_assert_cmphex(csr_read(qts, 0) & 0xc200, ==,
                        oversized ? 0xc200 : 0x0200);
        g_assert_cmpint(qtest_get_irq(qts, 10), ==, oversized && !masked);

        /* Clearing TINT alone must not acknowledge BABL. */
        csr_write(qts, 0, 0x0240);
        g_assert_cmphex(csr_read(qts, 0) & 0xc000, ==,
                        oversized ? 0xc000 : 0);
        if (oversized && masked) {
            csr_write(qts, 3, irq_mask & ~0x4000);
            g_assert_true(qtest_get_irq(qts, 10));
            csr_write(qts, 3, irq_mask);
            g_assert_false(qtest_get_irq(qts, 10));
        }
        csr_write(qts, 0, 0x4040);
        g_assert_cmphex(csr_read(qts, 0) & 0xc000, ==, 0);
        g_assert_false(qtest_get_irq(qts, 10));
    }
    qtest_quit(qts);
}

/* Failed payload DMA must not complete a frame successfully. */
static void test_payload_dma_error(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    bool tx_error = scenario & 4;
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=",
                                 models[scenario & 3]);
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    /* Outside installed RAM and the configured PCI BARs. */
    const uint32_t unmapped = 0x40000000;
    static const char script[] = "function sample() { return 42; }\r\n";
    uint8_t frame[97] = { 0 }, received[128], sentinel[128];

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    bcr_write(qts, 20, 2);
    qtest_memwrite(qts, init, (uint8_t[28]) { 0x44, 0x80 }, 28);
    qtest_writel(qts, init + 20, rx);
    qtest_writel(qts, init + 24, tx);

    memset(frame, 0xff, 6);
    frame[12] = 8;
    memcpy(frame + 54, script, sizeof(script) - 1);
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));
    memset(sentinel, 0xa5, sizeof(sentinel));
    qtest_memwrite(qts, rxbuf, sentinel, sizeof(sentinel));

    qtest_memwrite(qts, rx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, rx, tx_error ? rxbuf : unmapped);
    qtest_writew(qts, rx + 4, (uint16_t)-128);
    qtest_writew(qts, rx + 6, 0x8000);
    qtest_memwrite(qts, tx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, tx, tx_error ? unmapped : txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-sizeof(frame));

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writew(qts, tx + 6, 0x8300);
    csr_write(qts, 0, 8);

    g_assert_cmphex(csr_read(qts, 0) & 0x0800, ==, 0x0800);
    if (tx_error) {
        g_assert_cmphex(qtest_readw(qts, tx + 6) & 0xc000, ==, 0x4000);
        g_assert_cmphex(qtest_readl(qts, tx + 8) & 0x80000000U,
                        ==, 0x80000000U);
        g_assert_cmphex(qtest_readw(qts, rx + 6), ==, 0x8000);
    } else {
        g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xc700, ==, 0x4600);
        g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xfff, ==, 0);
    }
    qtest_memread(qts, rxbuf, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), sentinel, sizeof(sentinel));

    /* Correct the DMA addresses and retry without a controller reset. */
    csr_write(qts, 0, 0x0e00);
    qtest_writel(qts, rx, rxbuf);
    qtest_writel(qts, rx + 8, 0);
    qtest_writew(qts, rx + 6, 0x8000);
    qtest_writel(qts, tx, txbuf);
    qtest_writel(qts, tx + 8, 0);
    qtest_writew(qts, tx + 6, 0x8300);
    csr_write(qts, 0, 8);

    g_assert_cmphex(csr_read(qts, 0) & 0x0e00, ==, 0x0600);
    g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xc300, ==, 0x0300);
    g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xfff, ==, sizeof(frame) + 4);
    qtest_memread(qts, rxbuf, received, sizeof(frame));
    g_assert_cmpmem(received, sizeof(frame), frame, sizeof(frame));
    qtest_quit(qts);
}

/*
 * A failed initialization-block fetch must not be mistaken for
 * successful NDIS adapter initialization, even with INIT|STRT.
 */
static void test_pcnet_init_dma_error(gconstpointer opaque)
{
    unsigned scenario = GPOINTER_TO_UINT(opaque);
    bool wide = scenario & 1;
    bool masked = scenario & 2;
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                               "-device pcnet,addr=4,romfile=,"
                               "mac=52:54:00:12:34:56");
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t unmapped = 0x40000000;
    uint8_t initblk[28] = { 0 };
    uint8_t sentinel[32], actual[32];

    qtest_irq_intercept_in(qts, "ioapic");
    qtest_outl(qts, 0xcf8, 0x80000860);
    qtest_outl(qts, 0xcfc, 0x0a0a0a0a);
    qtest_outb(qts, 0x4d1, qtest_inb(qts, 0x4d1) | 4);
    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    bcr_write(qts, 20, wide ? 2 : 0);
    csr_write(qts, 3, masked ? 0x0800 : 0);

    memset(sentinel, 0xa5, sizeof(sentinel));
    qtest_memwrite(qts, rx, sentinel, sizeof(sentinel));
    qtest_memwrite(qts, tx, sentinel, sizeof(sentinel));
    csr_write(qts, 1, unmapped & 0xffff);
    csr_write(qts, 2, unmapped >> 16);
    csr_write(qts, 0, 0x0043);
    g_assert_cmpint(qtest_get_irq(qts, 10), ==, !masked);
    g_assert_cmphex(csr_read(qts, 0) & 0x8977, ==, 0x8844);
    g_assert_cmphex(csr_read(qts, 12), ==, 0x5452);
    g_assert_cmphex(csr_read(qts, 13), ==, 0x1200);
    g_assert_cmphex(csr_read(qts, 14), ==, 0x5634);
    qtest_memread(qts, rx, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), sentinel, sizeof(sentinel));
    qtest_memread(qts, tx, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), sentinel, sizeof(sentinel));

    /* Clearing the error and supplying a valid block allows a new INIT. */
    csr_write(qts, 0, 0x0840);
    g_assert_false(qtest_get_irq(qts, 10));
    csr_write(qts, 3, 0);
    initblk[0] = 3; /* DTX and DRX: no descriptor DMA during recovery. */
    qtest_memwrite(qts, init, initblk, wide ? 28 : 24);
    qtest_writel(qts, init + (wide ? 20 : 16), rx);
    qtest_writel(qts, init + (wide ? 24 : 20), tx);
    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 0x0043);
    g_assert_cmphex(csr_read(qts, 0) & 0x8977, ==, 0x0143);
    g_assert_true(qtest_get_irq(qts, 10));
    csr_write(qts, 0, 0x0140);
    g_assert_false(qtest_get_irq(qts, 10));
    qtest_quit(qts);
}

/* Exercise DMA layout and completion in the two 32-bit PCnet styles. */
static void test_dma_32bit(gconstpointer opaque)
{
    unsigned style = GPOINTER_TO_UINT(opaque);
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                                "-device pcnet-generic,addr=4,romfile=");
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t rxbuf = 0x103000, txbuf = 0x104000;
    const unsigned addr_off = style == 3 ? 8 : 0;
    const unsigned result_off = style == 3 ? 0 : 8;
    uint8_t frame[1514], received[sizeof(frame)];

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    bcr_write(qts, 20, style);
    qtest_memwrite(qts, init, (uint8_t[28]) { 0x44, 0x80 }, 28);
    qtest_writel(qts, init + 20, rx);
    qtest_writel(qts, init + 24, tx);

    for (unsigned int i = 0; i < sizeof(frame); i++) {
        frame[i] = i;
    }
    memset(frame, 0xff, 6);
    frame[12] = 0x08;
    frame[13] = 0;
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));

    qtest_memwrite(qts, rx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, rx + addr_off, rxbuf);
    qtest_writew(qts, rx + 4, (uint16_t)-1536);
    qtest_writew(qts, rx + 6, 0x8000);

    qtest_memwrite(qts, tx, (uint8_t[16]) { 0 }, 16);
    qtest_writel(qts, tx + addr_off, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-sizeof(frame));

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 0, 3);
    qtest_writew(qts, tx + 6, 0x8300);
    csr_write(qts, 0, 8);

    g_assert_cmphex(qtest_readw(qts, tx + 6) & 0xc000, ==, 0);
    g_assert_cmphex(qtest_readw(qts, rx + 6) & 0xc300, ==, 0x0300);
    g_assert_cmphex(qtest_readl(qts, rx + result_off) & 0xfff, ==,
                    sizeof(frame) + 4);
    g_assert_cmphex(qtest_readl(qts, rx + addr_off), ==, rxbuf);
    g_assert_cmphex(qtest_readl(qts, tx + addr_off), ==, txbuf);
    qtest_memread(qts, rxbuf, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), frame, sizeof(frame));
    g_assert_cmphex(csr_read(qts, 0) & 0x0600, ==, 0x0600);
    qtest_quit(qts);
}

static void test_csr112(gconstpointer opaque)
{
    bool fast = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-device %s,addr=4,romfile=",
                                 fast ? "am79c971-pci" : "am79c970a-pci");
    const uint32_t init = 0x100000, rx = 0x101000, tx = 0x102000;
    const uint32_t txbuf = 0x104000;
    uint8_t frame[60] = { 0 };
    unsigned i;

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 5);
    g_assert_cmphex(csr_read(qts, 112), ==, 0);
    csr_write(qts, 112, 0xffff);
    g_assert_cmphex(csr_read(qts, 112), ==, 0);

    /* One host-owned RX descriptor: internal loopback must miss. */
    memset(frame, 0xff, 6);
    qtest_memwrite(qts, init, (uint8_t[24]) { 0x44, 0x80 }, 24);
    qtest_writel(qts, init + 16, rx);
    qtest_writel(qts, init + 20, tx);
    qtest_memwrite(qts, txbuf, frame, sizeof(frame));
    qtest_writel(qts, rx, 0x103000);
    qtest_writew(qts, rx + 4, (uint16_t)-128);
    qtest_writew(qts, rx + 6, 0);
    qtest_writel(qts, tx, txbuf);
    qtest_writew(qts, tx + 4, (uint16_t)-sizeof(frame));
    qtest_writew(qts, tx + 6, 0);

    csr_write(qts, 1, init & 0xffff);
    csr_write(qts, 2, init >> 16);
    csr_write(qts, 3, 0x1300); /* Mask MISS, TINT and IDON. */
    csr_write(qts, 0, 0x0043);
    qtest_writel(qts, tx, txbuf | 0x83000000);
    csr_write(qts, 0, 0x0048);
    g_assert_cmphex(csr_read(qts, 112), ==, 1);
    g_assert_cmphex(csr_read(qts, 0) & 0x1080, ==, 0x1000);
    csr_write(qts, 112, 0xffff);
    g_assert_cmphex(csr_read(qts, 112), ==, 1);
    csr_write(qts, 0, 0x1040); /* Acknowledge MISS, not the counter. */
    g_assert_cmphex(csr_read(qts, 112), ==, 1);

    /* Real rollover through received frames, without a test-only register. */
    if (g_test_slow()) {
        for (i = 1; i < 65536; i++) {
            qtest_writel(qts, tx, txbuf | 0x83000000);
            csr_write(qts, 0, 0x0048);
        }
        g_assert_cmphex(csr_read(qts, 112), ==, 0);
        g_assert_cmphex(csr_read(qts, 4) & 0x0300, ==, 0x0300);
        g_assert_cmphex(csr_read(qts, 0) & 0x0080, ==, 0);
        csr_write(qts, 4, 0x0015); /* Unmask without clearing MFCO. */
        g_assert_cmphex(csr_read(qts, 0) & 0x0080, ==, 0x0080);
        csr_write(qts, 4, 0x0215); /* W1C MFCO. */
        g_assert_cmphex(csr_read(qts, 4) & 0x0200, ==, 0);
        g_assert_cmphex(csr_read(qts, 0) & 0x0080, ==, 0);
        qtest_writel(qts, tx, txbuf | 0x83000000);
        csr_write(qts, 0, 0x0048);
        g_assert_cmphex(csr_read(qts, 112), ==, 1);
    }

    csr_write(qts, 5, 1);
    csr_write(qts, 112, 0x1234);
    g_assert_cmphex(csr_read(qts, 112), ==, 1);
    csr_write(qts, 0, 4);
    g_assert_cmphex(csr_read(qts, 112), ==, 0);
    g_assert_cmphex(csr_read(qts, 4) & 0x0200, ==, 0);
    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 112), ==, 0);
    qtest_quit(qts);
}

static void test_csr124(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    const char *models[] = { "pcnet-generic", "am79c970a-pci", "am79c971-pci" };
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device %s,addr=4,romfile=",
                                 models[profile]);

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(csr_read(qts, 124), ==, 0);
    csr_write(qts, 124, 0xffff);
    g_assert_cmphex(csr_read(qts, 124), ==, profile == 2 ? 8 : 0);

    if (profile == 1) {
        /* First CSR4 write may unlock RPA; reserved bits are ignored. */
        csr_write(qts, 4, 0x8115);
        g_assert_cmphex(csr_read(qts, 4) & 0x8000, ==, 0x8000);
        csr_write(qts, 124, 0xffff);
        g_assert_cmphex(csr_read(qts, 124), ==, 8);
        csr_write(qts, 4, 0x0115);
        csr_write(qts, 124, 0);
        g_assert_cmphex(csr_read(qts, 124), ==, 8);
        csr_write(qts, 4, 0x8115);
        g_assert_cmphex(csr_read(qts, 4) & 0x8000, ==, 0);
    }

    csr_write(qts, 15, 3);
    csr_write(qts, 0, 2);
    csr_write(qts, 124, 0);
    g_assert_cmphex(csr_read(qts, 124), ==, profile ? 8 : 0);
    csr_write(qts, 0, 4);
    g_assert_cmphex(csr_read(qts, 124), ==, profile ? 8 : 0);
    if (profile == 2) {
        csr_write(qts, 124, 0);
        g_assert_cmphex(csr_read(qts, 124), ==, 0);
        csr_write(qts, 124, 8);
    }

    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(csr_read(qts, 124), ==, 0);
    if (profile == 1) {
        /* A zero on the first write permanently closes the access gate. */
        csr_write(qts, 4, 0x0115);
        csr_write(qts, 4, 0x8115);
        csr_write(qts, 124, 8);
        g_assert_cmphex(csr_read(qts, 124), ==, 0);
        qtest_inw(qts, PCNET_IO + 0x14);
        csr_write(qts, 4, 0x8115);
        csr_write(qts, 124, 8);
        g_assert_cmphex(csr_read(qts, 124), ==, 8);
    }
    qtest_quit(qts);
}

static void test_pci_board_identity(gconstpointer opaque)
{
    bool configured = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-device am79c971-pci,addr=4,romfile=,%s",
                                 configured ?
                                 "subsystem-vendor-id=0x1234,subsystem-id=0x5678" :
                                 "subsystem-vendor-id=0,subsystem-id=0");
    uint16_t svid = configured ? 0x1234 : 0;
    uint16_t sid = configured ? 0x5678 : 0;
    uint32_t ids = ((uint32_t)sid << 16) | svid;

    g_assert_cmphex(config_read(qts, 0), ==, 0x20001022);
    g_assert_cmphex(config_read(qts, 0x08), ==, 0x02000021);
    g_assert_cmphex(config_read(qts, 0x2c), ==, ids);
    config_write(qts, 0x2c, UINT32_MAX);
    g_assert_cmphex(config_read(qts, 0x2c), ==, ids);

    config_write(qts, 0x10, PCNET_IO | 1);
    config_write(qts, 4, 1);
    g_assert_cmphex(bcr_read(qts, 23), ==, svid);
    g_assert_cmphex(bcr_read(qts, 24), ==, sid);
    bcr_write(qts, 23, 0xffff);
    bcr_write(qts, 24, 0xffff);
    g_assert_cmphex(bcr_read(qts, 23), ==, svid);
    g_assert_cmphex(bcr_read(qts, 24), ==, sid);
    g_assert_cmphex(config_read(qts, 0x2c), ==, ids);

    /* Software reset must not alter EEPROM-provisioned board identity. */
    qtest_inw(qts, PCNET_IO + 0x14);
    g_assert_cmphex(bcr_read(qts, 23), ==, svid);
    g_assert_cmphex(bcr_read(qts, 24), ==, sid);
    g_assert_cmphex(config_read(qts, 0x2c), ==, ids);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_data_func("/pcnet/profile/am79c971-mii", GINT_TO_POINTER(1),
                        test_am79c971);
    qtest_add_data_func("/pcnet/profile/am79c971-internal", GINT_TO_POINTER(0),
                        test_am79c971);
    qtest_add_data_func("/pcnet/profile/legacy", GUINT_TO_POINTER(0),
                        test_am79c970a);
    qtest_add_data_func("/pcnet/profile/am79c970a", GUINT_TO_POINTER(1),
                        test_am79c970a);
    qtest_add_data_func("/pcnet/profile/pci-ii-kt2", GUINT_TO_POINTER(2),
                        test_am79c970a);
    qtest_add_data_func("/pcnet/profile/pcnet", GUINT_TO_POINTER(3),
                        test_am79c970a);
    qtest_add_data_func("/pcnet/profile/pci-ii-kt2-aprom",
                        "pcnet-pci-ii-kt2", test_pci_ii_kt2_aprom);
    qtest_add_data_func("/pcnet/profile/pcnet-aprom",
                        "pcnet", test_pci_ii_kt2_aprom);
    qtest_add_data_func("/pcnet/eeprom/pcnet", "pcnet",
                        test_pcnet_eeprom);
    qtest_add_data_func("/pcnet/eeprom/kt2", "pcnet-pci-ii-kt2",
                        test_pcnet_eeprom);
    qtest_add_data_func("/pcnet/irq/shared-irq10", GINT_TO_POINTER(0),
                        test_pcnet_irq10_shared);
    qtest_add_data_func("/pcnet/irq/shared-pirq", GINT_TO_POINTER(1),
                        test_pcnet_irq10_shared);
    qtest_add_data_func("/pcnet/dos/stop-restart", "pcnet",
                        test_dos_stop_restart);
    qtest_add_data_func("/pcnet/dos/kt2-stop-restart", "pcnet-pci-ii-kt2",
                        test_dos_stop_restart);
    qtest_add_data_func("/pcnet/dos/pci2-stop-restart", "am79c970a-pci",
                        test_dos_stop_restart);
    qtest_add_data_func("/pcnet/profile/tx-poll-tint", GINT_TO_POINTER(0),
                        test_am79c970a_tx_poll);
    qtest_add_data_func("/pcnet/profile/tx-poll-txstrt", GINT_TO_POINTER(1),
                        test_am79c970a_tx_poll);
    qtest_add_data_func("/pcnet/lifecycle/legacy-suspend", GUINT_TO_POINTER(0),
                        test_poll_lifecycle);
    qtest_add_data_func("/pcnet/lifecycle/legacy-dpoll", GUINT_TO_POINTER(1),
                        test_poll_lifecycle);
    qtest_add_data_func("/pcnet/lifecycle/legacy-reset", GUINT_TO_POINTER(2),
                        test_poll_lifecycle);
    qtest_add_data_func("/pcnet/lifecycle/pci2-suspend", GUINT_TO_POINTER(4),
                        test_poll_lifecycle);
    qtest_add_data_func("/pcnet/lifecycle/pci2-dpoll", GUINT_TO_POINTER(5),
                        test_poll_lifecycle);
    qtest_add_data_func("/pcnet/lifecycle/pci2-reset", GUINT_TO_POINTER(6),
                        test_poll_lifecycle);
    qtest_add_data_func("/pcnet/registers/legacy-rcon", GUINT_TO_POINTER(0),
                        test_ring_conversion);
    qtest_add_data_func("/pcnet/registers/pci2-rcon", GUINT_TO_POINTER(1),
                        test_ring_conversion);
    qtest_add_data_func("/pcnet/registers/fast-rcon", GUINT_TO_POINTER(2),
                        test_ring_conversion);
    qtest_add_data_func("/pcnet/registers/legacy-bus-timing", GINT_TO_POINTER(0),
                        test_bus_timing_registers);
    qtest_add_data_func("/pcnet/registers/pci2-bus-timing", GINT_TO_POINTER(1),
                        test_bus_timing_registers);
    qtest_add_data_func("/pcnet/profile/legacy-csr80", GUINT_TO_POINTER(0),
                        test_csr80);
    qtest_add_data_func("/pcnet/profile/am79c970a-csr80", GUINT_TO_POINTER(1),
                        test_csr80);
    qtest_add_data_func("/pcnet/profile/am79c971-csr80", GUINT_TO_POINTER(2),
                        test_csr80);
    qtest_add_data_func("/pcnet/dma-error/legacy-rx", GUINT_TO_POINTER(0),
                        test_payload_dma_error);
    qtest_add_data_func("/pcnet/dma-error/pci2-rx", GUINT_TO_POINTER(1),
                        test_payload_dma_error);
    qtest_add_data_func("/pcnet/dma-error/fast-rx", GUINT_TO_POINTER(2),
                        test_payload_dma_error);
    qtest_add_data_func("/pcnet/dma-error/legacy-tx", GUINT_TO_POINTER(4),
                        test_payload_dma_error);
    qtest_add_data_func("/pcnet/dma-error/pci2-tx", GUINT_TO_POINTER(5),
                        test_payload_dma_error);
    qtest_add_data_func("/pcnet/dma-error/fast-tx", GUINT_TO_POINTER(6),
                        test_payload_dma_error);
    qtest_add_data_func("/pcnet/overflow/legacy-rx", GUINT_TO_POINTER(0),
                        test_frame_overflow);
    qtest_add_data_func("/pcnet/overflow/pci2-rx", GUINT_TO_POINTER(1),
                        test_frame_overflow);
    qtest_add_data_func("/pcnet/overflow/fast-rx", GUINT_TO_POINTER(2),
                        test_frame_overflow);
    qtest_add_data_func("/pcnet/overflow/legacy-tx", GUINT_TO_POINTER(4),
                        test_frame_overflow);
    qtest_add_data_func("/pcnet/overflow/pci2-tx", GUINT_TO_POINTER(5),
                        test_frame_overflow);
    qtest_add_data_func("/pcnet/overflow/fast-tx", GUINT_TO_POINTER(6),
                        test_frame_overflow);
    qtest_add_data_func("/pcnet/netbeui/padded", GUINT_TO_POINTER(0),
                        test_netbeui_frame);
    qtest_add_data_func("/pcnet/netbeui/stripped", GUINT_TO_POINTER(1),
                        test_netbeui_frame);
    qtest_add_data_func("/pcnet/netbeui/filtered", GUINT_TO_POINTER(3),
                        test_netbeui_frame);
    qtest_add_data_func("/pcnet/netbeui/ethernet-ii", GUINT_TO_POINTER(5),
                        test_netbeui_frame);
    qtest_add_data_func("/pcnet/netbeui/length-46", GUINT_TO_POINTER(9),
                        test_netbeui_frame);
    qtest_add_data_func("/pcnet/payload/gif-generated-fcs",
                        GUINT_TO_POINTER(0), test_gif_payload);
    qtest_add_data_func("/pcnet/payload/gif-supplied-fcs",
                        GUINT_TO_POINTER(1), test_gif_payload);
    qtest_add_data_func("/pcnet/payload/gif-bad-fcs",
                        GUINT_TO_POINTER(2), test_gif_payload);
    qtest_add_data_func("/pcnet/payload/ssl3-record", GUINT_TO_POINTER(0),
                        test_legacy_tls_payload);
    qtest_add_data_func("/pcnet/payload/tls10-record", GUINT_TO_POINTER(1),
                        test_legacy_tls_payload);
    qtest_add_data_func("/pcnet/payload/legacy", GUINT_TO_POINTER(0),
                        test_binary_payload);
    qtest_add_data_func("/pcnet/payload/pci2", GUINT_TO_POINTER(1),
                        test_binary_payload);
    qtest_add_data_func("/pcnet/payload/fast", GUINT_TO_POINTER(2),
                        test_binary_payload);
    qtest_add_data_func("/pcnet/mtu/style0", GUINT_TO_POINTER(0),
                        test_pcnet_mtu_babble);
    qtest_add_data_func("/pcnet/mtu/style2", GUINT_TO_POINTER(1),
                        test_pcnet_mtu_babble);
    qtest_add_data_func("/pcnet/mtu/no-fcs", GUINT_TO_POINTER(2),
                        test_pcnet_mtu_babble);
    qtest_add_data_func("/pcnet/mtu/masked", GUINT_TO_POINTER(4),
                        test_pcnet_mtu_babble);
    qtest_add_data_func("/pcnet/init/dma-error-style0", GUINT_TO_POINTER(0),
                        test_pcnet_init_dma_error);
    qtest_add_data_func("/pcnet/init/dma-error-style2", GUINT_TO_POINTER(1),
                        test_pcnet_init_dma_error);
    qtest_add_data_func("/pcnet/init/dma-error-masked-style0",
                        GUINT_TO_POINTER(2), test_pcnet_init_dma_error);
    qtest_add_data_func("/pcnet/init/dma-error-masked-style2",
                        GUINT_TO_POINTER(3), test_pcnet_init_dma_error);
    qtest_add_data_func("/pcnet/dma/style2", GUINT_TO_POINTER(2),
                        test_dma_32bit);
    qtest_add_data_func("/pcnet/dma/style3", GUINT_TO_POINTER(3),
                        test_dma_32bit);
    qtest_add_data_func("/pcnet/dhcp/pci2-prom-broadcast", GUINT_TO_POINTER(0),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/pci2-prom-unicast", GUINT_TO_POINTER(1),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/pci2-prom-foreign", GUINT_TO_POINTER(2),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/pci2-broadcast", GUINT_TO_POINTER(3),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/fast-prom-broadcast", GUINT_TO_POINTER(4),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/fast-prom-unicast", GUINT_TO_POINTER(5),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/fast-prom-foreign", GUINT_TO_POINTER(6),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/dhcp/fast-broadcast", GUINT_TO_POINTER(7),
                        test_dhcp_address_match);
    qtest_add_data_func("/pcnet/pppoe/pci2-discovery", GUINT_TO_POINTER(0),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/pci2-session-1491", GUINT_TO_POINTER(1),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/pci2-session-1492", GUINT_TO_POINTER(2),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-discovery", GUINT_TO_POINTER(4),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-session-1491", GUINT_TO_POINTER(5),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-session-1492", GUINT_TO_POINTER(6),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/pci2-pado", GUINT_TO_POINTER(8),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/pci2-padr", GUINT_TO_POINTER(9),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/pci2-pads", GUINT_TO_POINTER(10),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/pci2-padt", GUINT_TO_POINTER(11),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-pado", GUINT_TO_POINTER(12),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-padr", GUINT_TO_POINTER(13),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-pads", GUINT_TO_POINTER(14),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/pppoe/fast-padt", GUINT_TO_POINTER(15),
                        test_pppoe_frame);
    qtest_add_data_func("/pcnet/profile/legacy-rx-chain", GUINT_TO_POINTER(0),
                        test_rx_descriptor_chain);
    qtest_add_data_func("/pcnet/profile/am79c970a-rx-chain", GUINT_TO_POINTER(1),
                        test_rx_descriptor_chain);
    qtest_add_data_func("/pcnet/profile/am79c971-rx-chain", GUINT_TO_POINTER(2),
                        test_rx_descriptor_chain);
    qtest_add_data_func("/pcnet/profile/legacy-csr122", GUINT_TO_POINTER(0),
                        test_csr122);
    qtest_add_data_func("/pcnet/profile/am79c970a-csr122", GUINT_TO_POINTER(1),
                        test_csr122);
    qtest_add_data_func("/pcnet/profile/am79c971-csr122", GUINT_TO_POINTER(2),
                        test_csr122);
    qtest_add_data_func("/pcnet/profile/am79c970a-csr112", GINT_TO_POINTER(0),
                        test_csr112);
    qtest_add_data_func("/pcnet/profile/am79c971-csr112", GINT_TO_POINTER(1),
                        test_csr112);
    qtest_add_data_func("/pcnet/profile/legacy-csr124", GUINT_TO_POINTER(0),
                        test_csr124);
    qtest_add_data_func("/pcnet/profile/am79c970a-csr124", GUINT_TO_POINTER(1),
                        test_csr124);
    qtest_add_data_func("/pcnet/profile/am79c971-csr124", GUINT_TO_POINTER(2),
                        test_csr124);
    qtest_add_data_func("/pcnet/profile/am79c971-board-default",
                        GINT_TO_POINTER(0), test_pci_board_identity);
    qtest_add_data_func("/pcnet/profile/am79c971-board-configured",
                        GINT_TO_POINTER(1), test_pci_board_identity);
    return g_test_run();
}
