/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "libqos/fw_cfg.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define PIIX3_CONFIG 0x80000800U

static uint32_t config_read(QTestState *s, unsigned offset)
{
    qtest_outl(s, 0xcf8, PIIX3_CONFIG | offset);
    return qtest_inl(s, 0xcfc);
}

static void config_write(QTestState *s, unsigned offset, uint32_t value)
{
    qtest_outl(s, 0xcf8, PIIX3_CONFIG | offset);
    qtest_outl(s, 0xcfc, value);
}

static void test_piix3_header(void)
{
    QTestState *s = qtest_init("-M pc-i440fx,x-south-bridge=piix3 -nodefaults");

    g_assert_cmphex(config_read(s, 0), ==, 0x70008086);
    g_assert_cmphex(config_read(s, 8) >> 8, ==, 0x060100);
    g_assert_cmphex(config_read(s, 0x0c), ==, 0x00800000);
    g_assert_cmphex(config_read(s, 4), ==, 0x02000007);

    /* Decode and bus-master bits cannot be disabled on function zero. */
    config_write(s, 4, 0);
    g_assert_cmphex(config_read(s, 4), ==, 0x02000007);
    config_write(s, 4, UINT32_MAX);
    g_assert_cmphex(config_read(s, 4), ==, 0x0200010f);

    /* Reserved fields cannot acquire fake resources or subsystem IDs. */
    config_write(s, 0x0c, UINT32_MAX);
    g_assert_cmphex(config_read(s, 0x0c), ==, 0x00800000);
    for (unsigned offset = 0x10; offset < 0x4c; offset += 4) {
        config_write(s, offset, UINT32_MAX);
        g_assert_cmphex(config_read(s, offset), ==, 0);
    }

    /* PIRQ controls remain independent of the standard header. */
    config_write(s, 0x60, 0x80800b0a);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x80800b0a);
    config_write(s, 4, 0);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x80800b0a);
    qtest_system_reset(s);
    g_assert_cmphex(config_read(s, 4), ==, 0x02000007);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x80808080);
    qtest_quit(s);
}

/*
 * Intel 290550-001, Table 2 and sections 2.2.8-2.2.24: only documented
 * fields above 4Bh latch; reserved bytes and bits read as zero.
 */
static const struct {
    unsigned offset;
    uint32_t ones;   /* readback after writing all ones */
    uint32_t reset;  /* register defaults */
} piix3_dwords[] = {
    { 0x60, 0x8f8f8f8f, 0x80808080 },  /* PIRQRC[A:D] */
    { 0x64, 0x00000000, 0x00000000 },
    { 0x68, 0x00d1fe00, 0x00000200 },  /* TOM, MSTAT */
    { 0x6c, 0x00000000, 0x00000000 },
    { 0x70, 0x000000ef, 0x00000080 },  /* MBIRQ0; 71h reserved on PIIX3 */
    { 0x74, 0x8f8f0000, 0x0c0c0000 },  /* MBDMA[1:0] */
    { 0x78, 0x0000ffff, 0x00000002 },  /* PCSC */
    { 0x7c, 0x00000000, 0x00000000 },
    { 0x80, 0x000f007f, 0x00000000 },  /* APICBASE, DLC */
    { 0xa0, 0x01ff001f, 0x00000008 },  /* SMICNTL, SMIEN */
    { 0xa4, 0xf000fffb, 0x00000000 },  /* SEE */
    { 0xa8, 0x01ff00ff, 0x0000000f },  /* FTMR, SMIREQ */
    { 0xac, 0x00ff00ff, 0x00000000 },  /* CTLTMR, CTHTMR */
};

static void test_piix3_config_regs(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc-i440fx,x-south-bridge=PIIX3 -nodefaults "
                                "-global PIIX3.strict-config-regs=%s",
                                strict ? "on" : "off");
    /* XBCS bits 7:6 follow the installed BIOS banks on this board. */
    uint32_t bios = config_read(s, 0x4c) & 0x00c00000;

    if (!strict) {
        /* Compatibility mode keeps the historical writable bytes. */
        config_write(s, 0x50, UINT32_MAX);
        g_assert_cmphex(config_read(s, 0x50), ==, UINT32_MAX);
        qtest_quit(s);
        return;
    }

    g_assert_cmphex(config_read(s, 0x4c), ==, 0x0003004d | bios);
    config_write(s, 0x4c, UINT32_MAX);
    /* IORT, reserved 4Dh, XBCS bits 8 and 7:4,2:0. */
    g_assert_cmphex(config_read(s, 0x4c), ==, 0x01f700ff);
    for (unsigned offset = 0x50; offset < 0x60; offset += 4) {
        config_write(s, offset, UINT32_MAX);
        g_assert_cmphex(config_read(s, offset), ==, 0);
    }
    for (size_t i = 0; i < G_N_ELEMENTS(piix3_dwords); i++) {
        config_write(s, piix3_dwords[i].offset, UINT32_MAX);
        g_assert_cmphex(config_read(s, piix3_dwords[i].offset), ==,
                        piix3_dwords[i].ones);
    }
    for (unsigned offset = 0x84; offset < 0xa0; offset += 4) {
        config_write(s, offset, UINT32_MAX);
        g_assert_cmphex(config_read(s, offset), ==, 0);
    }
    for (unsigned offset = 0xb0; offset < 0x100; offset += 4) {
        config_write(s, offset, UINT32_MAX);
        g_assert_cmphex(config_read(s, offset), ==, 0);
    }

    /* MBDMA bit 3 is reserved on PIIX3 and keeps its default. */
    config_write(s, 0x74, 0);
    g_assert_cmphex(config_read(s, 0x74), ==, 0x08080000);

    qtest_system_reset(s);
    g_assert_cmphex(config_read(s, 0x4c), ==, 0x0003004d | bios);
    for (size_t i = 0; i < G_N_ELEMENTS(piix3_dwords); i++) {
        g_assert_cmphex(config_read(s, piix3_dwords[i].offset), ==,
                        piix3_dwords[i].reset);
    }
    qtest_quit(s);
}

#define PIIX3_IDE_CONFIG 0x80000900U

static uint32_t ide_config_read(QTestState *s, unsigned offset)
{
    qtest_outl(s, 0xcf8, PIIX3_IDE_CONFIG | offset);
    return qtest_inl(s, 0xcfc);
}

static void ide_config_write(QTestState *s, unsigned offset, uint32_t value)
{
    qtest_outl(s, 0xcf8, PIIX3_IDE_CONFIG | offset);
    qtest_outl(s, 0xcfc, value);
}

/* Intel 290550-001, Table 3 and sections 2.3.3-2.3.9. */
static void test_piix3_ide_header(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc-i440fx,x-south-bridge=PIIX3 -nodefaults "
                                "-global piix3-ide.strict-header=%s",
                                strict ? "on" : "off");

    g_assert_cmphex(ide_config_read(s, 0), ==, 0x70108086);
    g_assert_cmphex(ide_config_read(s, 4), ==, 0x02800000);
    g_assert_cmphex(ide_config_read(s, 8) >> 8, ==, 0x010180);

    if (!strict) {
        ide_config_write(s, 0x3c, UINT32_MAX);
        g_assert_cmphex(ide_config_read(s, 0x3c) & 0xff, ==, 0xff);
        qtest_quit(s);
        return;
    }

    /* Only IOSE and BME latch; MSE is not implemented and reads 0. */
    ide_config_write(s, 4, 0x0000ffff);
    g_assert_cmphex(ide_config_read(s, 4), ==, 0x02800005);
    /* Abort status bits clear by writing one; nothing else is writable. */
    ide_config_write(s, 4, 0xffff0000);
    g_assert_cmphex(ide_config_read(s, 4), ==, 0x02800000);

    /* Reserved 0Ch, MLT bits 7:4 only, HEDT 00h, reserved 0Fh. */
    ide_config_write(s, 0x0c, UINT32_MAX);
    g_assert_cmphex(ide_config_read(s, 0x0c), ==, 0x0000f000);
    for (unsigned offset = 0x10; offset < 0x20; offset += 4) {
        ide_config_write(s, offset, UINT32_MAX);
        g_assert_cmphex(ide_config_read(s, offset), ==, 0);
    }
    for (unsigned offset = 0x24; offset < 0x40; offset += 4) {
        ide_config_write(s, offset, UINT32_MAX);
        g_assert_cmphex(ide_config_read(s, offset), ==, 0);
    }

    qtest_system_reset(s);
    g_assert_cmphex(ide_config_read(s, 4), ==, 0x02800000);
    g_assert_cmphex(ide_config_read(s, 0x0c), ==, 0);
    g_assert_cmphex(ide_config_read(s, 0x20), ==, 1);
    qtest_quit(s);
}

static void test_piix3_pirq_rewrites(void)
{
    QTestState *s = qtest_init("-M pc-i440fx,x-south-bridge=piix3 -nodefaults");

    /* Disabled routes can change readback without changing delivery. */
    config_write(s, 0x60, 0x8f8b8a89);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x8f8b8a89);

    /* Enable two PIRQs on the same IRQ, then repeat the write. */
    config_write(s, 0x60, 0x8f8b0b0b);
    config_write(s, 0x60, 0x8f8b0b0b);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x8f8b0b0b);

    /* Reserved bits must not alter effective routing or readback. */
    qtest_outl(s, 0xcf8, PIIX3_CONFIG | 0x60);
    qtest_outb(s, 0xcfc, 0x7b);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x8f8b0b0b);

    /* A real route change and then a disable must still take effect. */
    qtest_outl(s, 0xcf8, PIIX3_CONFIG | 0x60);
    qtest_outw(s, 0xcfc, 0x0b0a);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x8f8b0b0a);
    config_write(s, 0x60, 0x80808080);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x80808080);

    qtest_system_reset(s);
    g_assert_cmphex(config_read(s, 0x60), ==, 0x80808080);
    qtest_quit(s);
}

static uint32_t chipset_id(QTestState *s, unsigned devfn)
{
    qtest_outl(s, 0xcf8, 0x80000000U | (devfn << 8));
    return qtest_inl(s, 0xcfc);
}

/*
 * Integrated PIIX3 USB on device 7 must drive PIRQD, not the connector
 * swizzle's PIRQB. Trigger a real UHCI host-controller process interrupt.
 */
static void test_piix3_usb_pirqd(gconstpointer opaque)
{
    bool relocated = GPOINTER_TO_INT(opaque);
    const unsigned slot = relocated ? 7 : 1;
    const uint32_t bridge = 0x80000000U | (slot << 11);
    const uint32_t usb = bridge | (2 << 8);
    const unsigned base = 0xc000;
    QTestState *s = qtest_initf("-M %s,usb=on,acpi=off -nodefaults",
                               relocated ? "pc-vs440fx" : "pc-i440fx");

    qtest_irq_intercept_in(s, "ioapic");
    g_assert_cmphex(chipset_id(s, (slot << 3) | 2), ==, 0x70208086);
    qtest_outl(s, 0xcf8, usb | 0x3c);
    g_assert_cmphex((qtest_inl(s, 0xcfc) >> 8) & 0xff, ==, 4);
    /* Only B -> IRQ10 and D -> IRQ11 enabled, independent and level. */
    qtest_outb(s, 0x4d1, 0x0c);
    qtest_outl(s, 0xcf8, bridge | 0x60);
    qtest_outl(s, 0xcfc, 0x0b800a80);
    qtest_outl(s, 0xcf8, usb | 0x20);
    qtest_outl(s, 0xcfc, base | 1);
    qtest_outl(s, 0xcf8, usb | 4);
    qtest_outw(s, 0xcfc, 5); /* I/O decode and bus mastering */

    /* Active descriptor with invalid PID causes HCPERR; no host USB device
     * or timing-sensitive remote wake is required. All frames use it. */
    for (unsigned i = 0; i < 1024; i++) {
        qtest_writel(s, 0x10000 + i * 4, 0x11000);
    }
    qtest_writel(s, 0x11000, 1);
    qtest_writel(s, 0x11004, 1u << 23);
    qtest_writel(s, 0x11008, 0);
    qtest_writel(s, 0x1100c, 0);
    qtest_outl(s, base + 8, 0x10000);
    qtest_outw(s, base, 1);
    qtest_clock_step(s, 2000000);
    g_assert_true(qtest_inw(s, base + 2) & 0x10);
    g_assert_false(qtest_get_irq(s, 10));
    g_assert_true(qtest_get_irq(s, 11));

    /* Steering an already asserted PIRQD must move the USB request. */
    qtest_outl(s, 0xcf8, bridge | 0x60);
    qtest_outl(s, 0xcfc, 0x0a800b80);
    g_assert_true(qtest_get_irq(s, 10));
    g_assert_false(qtest_get_irq(s, 11));
    qtest_outw(s, base + 2, 0x10);
    g_assert_false(qtest_get_irq(s, 10));
    g_assert_false(qtest_get_irq(s, 11));
    qtest_quit(s);
}

static void test_piix3_board_mbirq0(gconstpointer opaque)
{
    int board = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M %s,acpi=off -nodefaults "
        "-global PIIX3.mirq0-secondary-ide=%s",
        board == 2 ? "pc-generic" : "pc-i440fx", board == 1 ? "on" : "off");
    QFWCFG *fw = pc_fw_cfg_init(s);
    uint8_t value = 0;

    /* The silicon reset state stays disabled; firmware receives board wiring. */
    g_assert_cmphex(config_read(s, 0x70) & 0xff, ==, 0x80);
    g_assert_cmpuint(qfw_cfg_get_file(fw, "etc/piix3-mbirq0", &value, 1),
                     ==, board == 2 ? 0 : 1);
    if (board != 2) {
        g_assert_cmphex(value, ==, board == 1 ? 0x0f : 0xa0);
    }
    pc_fw_cfg_uninit(fw);
    qtest_quit(s);
}

static void test_vs440fx_required_ide_decode(void)
{
    QTestState *s = qtest_init("-M pc-vs440fx -nodefaults "
        "-drive if=ide,index=0,media=cdrom "
        "-drive if=ide,index=2,media=cdrom");
    const uint32_t ide = 0x80003900;

    /* No -global override: a real 82371SB decodes only enabled channels. */
    g_assert_cmphex(qtest_inb(s, 0x1f7), ==, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x177), ==, 0xff);
    qtest_outl(s, 0xcf8, ide | 4);
    qtest_outw(s, 0xcfc, 1);
    g_assert_cmphex(qtest_inb(s, 0x1f7), ==, 0xff);
    qtest_outl(s, 0xcf8, ide | 0x40);
    qtest_outw(s, 0xcfc, 0x8000);
    g_assert_cmphex(qtest_inb(s, 0x1f7), !=, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x177), ==, 0xff);
    qtest_outw(s, 0xcfe, 0x8000);
    g_assert_cmphex(qtest_inb(s, 0x177), !=, 0xff);
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, 0x1f7), ==, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x177), ==, 0xff);
    qtest_quit(s);
}

/* Actual ATAPI secondary INTRQ on a board wired to MIRQ0. */
static void test_piix3_mirq0_secondary(void)
{
    const unsigned bm = 0xc100;
    const unsigned status = 0x177;
    QTestState *s = qtest_init("-M pc-i440fx,acpi=off,usb=off -nodefaults "
        "-global PIIX3.mirq0-secondary-ide=on "
        "-drive if=ide,index=2,media=cdrom");

    qtest_irq_intercept_in(s, "ioapic");
    ide_config_write(s, 0x20, bm | 1);
    ide_config_write(s, 4, 5);
    qtest_outb(s, 0x4d1, 0x88); /* IRQ11 and IRQ15 level-sensitive */
    g_assert_cmphex(config_read(s, 0x70) & 0xff, ==, 0x80);

    qtest_outb(s, 0x176, 0xa0);
    qtest_outb(s, 0x376, 0);
    qtest_inb(s, status);
    qtest_outb(s, bm + 10, 4);
    qtest_outb(s, status, 0xa1); /* IDENTIFY PACKET DEVICE */
    g_assert_cmphex(qtest_inb(s, 0x376) & 0x88, ==, 8);
    g_assert_false(qtest_get_irq(s, 15));
    g_assert_true(qtest_inb(s, bm + 10) & 4);

    /* Enabling and re-steering a held MIRQ0 moves the same interrupt. */
    config_write(s, 0x70, 0x0f);
    g_assert_true(qtest_get_irq(s, 15));
    config_write(s, 0x70, 0x0b);
    g_assert_false(qtest_get_irq(s, 15));
    g_assert_true(qtest_get_irq(s, 11));
    qtest_outb(s, bm + 10, 4);
    g_assert_false(qtest_inb(s, bm + 10) & 4);
    config_write(s, 0x70, 0x2b); /* MIRQ0 now an IRQ0 output */
    g_assert_false(qtest_get_irq(s, 11));
    g_assert_false(qtest_inb(s, bm + 10) & 4);
    qtest_inb(s, status);
    for (unsigned i = 0; i < 256; i++) {
        qtest_inw(s, 0x170);
    }

    /* In output mode an IDE wired to MIRQ0 cannot deliver via IRQ15,
     * nor latch a secondary busmaster interrupt. */
    qtest_outb(s, status, 0xa1);
    g_assert_cmphex(qtest_inb(s, 0x376) & 0x88, ==, 8);
    g_assert_false(qtest_get_irq(s, 11));
    g_assert_false(qtest_get_irq(s, 15));
    g_assert_false(qtest_inb(s, bm + 10) & 4);
    qtest_inb(s, status);
    for (unsigned i = 0; i < 256; i++) {
        qtest_inw(s, 0x170);
    }

    config_write(s, 0x70, 0x0b);
    qtest_outb(s, status, 0xa1);
    g_assert_true(qtest_get_irq(s, 11));
    g_assert_true(qtest_inb(s, bm + 10) & 4);
    qtest_inb(s, status);
    g_assert_false(qtest_get_irq(s, 11));
    for (unsigned i = 0; i < 256; i++) {
        qtest_inw(s, 0x170);
    }
    qtest_system_reset(s);
    g_assert_cmphex(config_read(s, 0x70) & 0xff, ==, 0x80);
    g_assert_false(qtest_get_irq(s, 11));
    qtest_quit(s);
}

static void test_440fx_pairing(gconstpointer opaque)
{
    bool acpi = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc-i440fx,x-south-bridge=piix3,usb=on,acpi=%s "
                               "-nodefaults", acpi ? "on" : "off");

    /* Intel 440FX PMC; the companion DBX has no separate PCI function. */
    g_assert_cmphex(chipset_id(s, 0), ==, 0x12378086);
    g_assert_cmphex(chipset_id(s, 1), ==, UINT32_MAX);

    /* Original 82371SB functions, independent of the ACPI extension. */
    g_assert_cmphex(chipset_id(s, 8), ==, 0x70008086);
    g_assert_cmphex(chipset_id(s, 9), ==, 0x70108086);
    g_assert_cmphex(chipset_id(s, 10), ==, 0x70208086);

    /* QEMU compatibility extension, not a native 82371SB function. */
    g_assert_cmphex(chipset_id(s, 11), ==,
                    acpi ? 0x71138086 : UINT32_MAX);
    qtest_system_reset(s);
    g_assert_cmphex(chipset_id(s, 0), ==, 0x12378086);
    g_assert_cmphex(chipset_id(s, 8), ==, 0x70008086);
    g_assert_cmphex(chipset_id(s, 11), ==,
                    acpi ? 0x71138086 : UINT32_MAX);
    qtest_quit(s);
}

static void test_piix4_apm_reset(void)
{
    QTestState *s = qtest_init("-M pc-i440fx,x-south-bridge=piix3,acpi=on "
                               "-nodefaults -global PIIX3.native-apm=on");

    g_assert_cmphex(chipset_id(s, 11), ==, 0x71138086);
    for (unsigned i = 0; i < 2; i++) {
        g_assert_cmphex(qtest_inb(s, 0xb2), ==, 0);
        g_assert_cmphex(qtest_inb(s, 0xb3), ==, 0);
        qtest_outb(s, 0xb3, 0xa5);
        g_assert_cmphex(qtest_inb(s, 0xb2), ==, 0);
        qtest_outb(s, 0xb2, 0x5a);
        g_assert_cmphex(qtest_inb(s, 0xb2), ==, 0x5a);
        g_assert_cmphex(qtest_inb(s, 0xb3), ==, 0xa5);
        qtest_system_reset(s);
    }
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0xb3), ==, 0);
    qtest_quit(s);
}

static void test_piix_pm_timer_rearm(void)
{
    enum { PM_BASE = 0xb000, PM_STS = PM_BASE, PM_EN = PM_BASE + 2,
           PM_TMR = PM_BASE + 8, TMR_BIT = 1 };
    const uint64_t edge = (UINT64_C(0x800000) * 1000000000) / 3579545;
    QTestState *s = qtest_init("-M pc-i440fx,x-south-bridge=piix3,acpi=on "
                               "-nodefaults -global PIIX4_PM.strict-pm-timer=on");

    /* PIIX4-compatible ACPI function 3 on the i440FX machine. */
    g_assert_cmphex(chipset_id(s, 11), ==, 0x71138086);
    qtest_outl(s, 0xcf8, 0x80000b40);
    qtest_outl(s, 0xcfc, PM_BASE | 1);
    qtest_outl(s, 0xcf8, 0x80000b80);
    qtest_outb(s, 0xcfc, 1);

    g_assert_cmphex(qtest_inw(s, PM_STS) & TMR_BIT, ==, 0);
    qtest_outw(s, PM_EN, TMR_BIT);
    qtest_clock_set(s, edge / 2);
    for (unsigned i = 0; i < 16; i++) {
        qtest_outw(s, PM_EN, TMR_BIT);
    }
    qtest_clock_set(s, edge - 2);
    g_assert_cmphex(qtest_inw(s, PM_STS) & TMR_BIT, ==, 0);
    g_assert_cmphex(qtest_inl(s, PM_TMR), ==, 0x7fffff);
    qtest_clock_set(s, edge + 2);
    g_assert_cmphex(qtest_inw(s, PM_STS) & TMR_BIT, ==, TMR_BIT);
    g_assert_cmphex(qtest_inl(s, PM_TMR), ==, 0x800000);

    /* Clearing status arms the next edge; disabling cancels delivery. */
    qtest_outw(s, PM_STS, TMR_BIT);
    qtest_outw(s, PM_EN, 0);
    qtest_outw(s, PM_EN, 0);
    qtest_clock_set(s, edge + 100);
    g_assert_cmphex(qtest_inw(s, PM_STS) & TMR_BIT, ==, 0);
    qtest_outw(s, PM_EN, TMR_BIT);
    qtest_clock_set(s, 2 * edge - 2);
    g_assert_cmphex(qtest_inw(s, PM_STS) & TMR_BIT, ==, 0);
    qtest_clock_set(s, 2 * edge + 2);
    g_assert_cmphex(qtest_inw(s, PM_STS) & TMR_BIT, ==, TMR_BIT);
    g_assert_cmphex(qtest_inl(s, PM_TMR), ==, 0);

    qtest_quit(s);
}

/*
 * A firmware power event must not interrupt legacy optical I/O as SCI.
 * After ACPI enable it becomes visible without consuming the ATAPI IRQ.
 */
static void test_piix_sci_atapi_handoff(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    enum { PM_STS = 0xb000, PM_EN = 0xb002, PM_CNT = 0xb004,
           PWRBTN = 0x100, TMR_BIT = 1 };
    const uint64_t edge = (UINT64_C(0x800000) * 1000000000) / 3579545;
    QTestState *s = qtest_initf(
        "-M pc-i440fx,acpi=on,smm=on -nodefaults -global "
        "PIIX4_PM.strict-sci-mode=%s -drive if=ide,index=2,media=cdrom",
        strict ? "on" : "off");

    qtest_irq_intercept_in(s, "ioapic");
    qtest_outl(s, 0xcf8, 0x80000b40);
    qtest_outl(s, 0xcfc, PM_STS | 1);
    qtest_outl(s, 0xcf8, 0x80000b80);
    qtest_outb(s, 0xcfc, 1);
    ide_config_write(s, 4, 5);
    qtest_outb(s, 0xb2, 0xf0);
    g_assert_cmphex(qtest_inw(s, PM_CNT) & 1, ==, 0);
    qtest_outw(s, PM_EN, PWRBTN);

    qtest_outb(s, 0x176, 0xa0);
    qtest_outb(s, 0x376, 0);
    qtest_inb(s, 0x177);
    qtest_outb(s, 0x177, 0xa1);
    g_assert_true(qtest_get_irq(s, 15));

    qtest_qmp_assert_success(s, "{'execute':'system_powerdown'}");
    /* Powerdown notification is handled in the main loop. */
    for (unsigned i = 0; i < 1000; i++) {
        if (qtest_inw(s, PM_STS) & PWRBTN) {
            break;
        }
    }
    g_assert_cmphex(qtest_inw(s, PM_STS) & PWRBTN, ==, PWRBTN);
    g_assert_cmpint(qtest_get_irq(s, 9), ==, !strict);
    g_assert_true(qtest_get_irq(s, 15));

    qtest_outb(s, 0xb2, 0xf1);
    g_assert_true(qtest_get_irq(s, 9));
    g_assert_true(qtest_get_irq(s, 15));
    qtest_outb(s, 0xb2, 0xf0);
    g_assert_cmpint(qtest_get_irq(s, 9), ==, !strict);
    qtest_outw(s, PM_CNT, 1);
    g_assert_true(qtest_get_irq(s, 9));
    qtest_outw(s, PM_CNT, 0);
    g_assert_cmpint(qtest_get_irq(s, 9), ==, !strict);

    qtest_outw(s, PM_STS, PWRBTN);
    g_assert_false(qtest_get_irq(s, 9));
    g_assert_true(qtest_get_irq(s, 15));
    qtest_inb(s, 0x177);
    g_assert_false(qtest_get_irq(s, 15));
    for (unsigned i = 0; i < 256; i++) {
        qtest_inw(s, 0x170);
    }

    /* Intel's timer exception must still signal while SCI_EN is zero. */
    qtest_outw(s, PM_EN, TMR_BIT);
    qtest_clock_set(s, edge + 2);
    g_assert_true(qtest_get_irq(s, 9));
    qtest_outw(s, PM_STS, TMR_BIT);
    g_assert_false(qtest_get_irq(s, 9));
    qtest_quit(s);
}

static void test_piix_sci_acpi_only(void)
{
    QTestState *s = qtest_init(
        "-M pc-i440fx,acpi=on,smm=off -nodefaults");

    qtest_outl(s, 0xcf8, 0x80000b40);
    qtest_outl(s, 0xcfc, 0xb001);
    qtest_outl(s, 0xcf8, 0x80000b80);
    qtest_outb(s, 0xcfc, 1);
    g_assert_cmphex(qtest_inw(s, 0xb004) & 1, ==, 1);
    qtest_outw(s, 0xb004, 0);
    g_assert_cmphex(qtest_inw(s, 0xb004) & 1, ==, 1);
    qtest_outb(s, 0xb2, 0xf0);
    g_assert_cmphex(qtest_inw(s, 0xb004) & 1, ==, 1);
    qtest_quit(s);
}

static void test_pc_alias(void)
{
    QTestState *s = qtest_init("-machine none");
    QDict *reply = qtest_qmp_assert_success_ref(s,
                                               "{'execute':'query-machines'}");
    QList *machines = qdict_get_qlist(reply, "return");
    unsigned aliases = 0;
    unsigned defaults = 0;
    unsigned legacy = 0;

    for (const QListEntry *e = qlist_first(machines); e; e = qlist_next(e)) {
        QDict *info = qobject_to(QDict, qlist_entry_obj(e));
        const char *name = qdict_get_str(info, "name");
        const char *alias = qdict_get_try_str(info, "alias");
        bool is_default = qdict_haskey(info, "is-default") &&
                          qdict_get_bool(info, "is-default");

        /* pc must resolve to a concrete machine, not duplicate its type. */
        g_assert_cmpstr(name, !=, "pc");
        if (!strcmp(name, "pc-hardware")) {
            legacy++;
            g_assert_false(is_default);
            g_assert_null(alias);
            g_assert_true(qdict_get_bool(info, "deprecated"));
        }
        if (alias && !strcmp(alias, "pc")) {
            aliases++;
            g_assert_true(is_default);
            g_assert_cmpstr(name, ==, "pc-i440fx");
        }
        if (is_default) {
            defaults++;
            g_assert_cmpstr(name, ==, "pc-i440fx");
        }
    }
    g_assert_cmpuint(aliases, ==, 1);
    g_assert_cmpuint(defaults, ==, 1);
    g_assert_cmpuint(legacy, ==, 1);
    qobject_unref(reply);
    qtest_quit(s);
}

static void test_fx_machine_name(gconstpointer opaque)
{
    const char *name = opaque;
    QTestState *s = qtest_initf("-M %s,x-south-bridge=piix3,acpi=off "
                               "-nodefaults", name);

    g_assert_cmphex(chipset_id(s, 0), ==, 0x12378086);
    g_assert_cmphex(chipset_id(s, 8), ==, 0x70008086);
    g_assert_cmphex(chipset_id(s, 9), ==, 0x70108086);
    g_assert_cmphex(chipset_id(s, 11), ==, UINT32_MAX);
    qtest_quit(s);
}

static void test_piix3_native_apm(gconstpointer opaque)
{
    bool enabled = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc-i440fx,x-south-bridge=piix3,acpi=off "
                               "-nodefaults -global PIIX3.native-apm=%s",
                               enabled ? "on" : "off");

    g_assert_cmphex(chipset_id(s, 8), ==, 0x70008086);
    g_assert_cmphex(chipset_id(s, 11), ==, UINT32_MAX);
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, enabled ? 0 : 0xff);
    g_assert_cmphex(qtest_inb(s, 0xb3), ==, enabled ? 0 : 0xff);

    qtest_outb(s, 0xb2, 0x5a);
    qtest_outb(s, 0xb3, 0xa5);
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, enabled ? 0x5a : 0xff);
    g_assert_cmphex(qtest_inb(s, 0xb3), ==, enabled ? 0xa5 : 0xff);
    qtest_outb(s, 0xb2, 0xc3);
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, enabled ? 0xc3 : 0xff);
    g_assert_cmphex(qtest_inb(s, 0xb3), ==, enabled ? 0xa5 : 0xff);

    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, enabled ? 0 : 0xff);
    g_assert_cmphex(qtest_inb(s, 0xb3), ==, enabled ? 0 : 0xff);
    g_assert_cmphex(chipset_id(s, 11), ==, UINT32_MAX);
    qtest_quit(s);
}

static void test_piix3_apm_pic_isolation(void)
{
    QTestState *s = qtest_init("-M pc-i440fx,x-south-bridge=piix3,acpi=off "
                               "-nodefaults -global PIIX3.native-apm=on");

    /* The native APM latches must not alias either PIC's mask register. */
    qtest_outb(s, 0x21, 0xff);
    qtest_outb(s, 0xa1, 0xfe);
    qtest_outb(s, 0xb2, 0x5a);
    qtest_outb(s, 0xb3, 0xa5);
    g_assert_cmphex(qtest_inb(s, 0x21), ==, 0xff);
    g_assert_cmphex(qtest_inb(s, 0xa1), ==, 0xfe);

    /* Unmask the cascade without disturbing the APM state. */
    qtest_outb(s, 0x21, 0xfb);
    g_assert_cmphex(qtest_inb(s, 0x21), ==, 0xfb);
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, 0x5a);
    g_assert_cmphex(qtest_inb(s, 0xb3), ==, 0xa5);
    qtest_quit(s);
}

static void test_vs440fx_defaults(void)
{
    QTestState *s = qtest_init("-M pc-vs440fx,usb=on -nodefaults");
    QDict *reply = qtest_qmp_assert_success_ref(s,
                         "{'execute':'query-memory-size-summary'}");
    QDict *memory = qdict_get_qdict(reply, "return");

    g_assert_cmpuint(qdict_get_int(memory, "base-memory"), ==, 64 * 1024 * 1024);
    qobject_unref(reply);

    g_assert_cmphex(chipset_id(s, 0), ==, 0x12378086);
    g_assert_cmphex(chipset_id(s, 8), ==, UINT32_MAX);
    g_assert_cmphex(chipset_id(s, 0x38), ==, 0x70008086);
    g_assert_cmphex(chipset_id(s, 0x39), ==, 0x70108086);
    g_assert_cmphex(chipset_id(s, 0x3a), ==, 0x70208086);
    g_assert_cmphex(chipset_id(s, 0x3b), ==, UINT32_MAX);
    qtest_outb(s, 0xb2, 0x5a);
    g_assert_cmphex(qtest_inb(s, 0xb2), ==, 0x5a);
    qtest_quit(s);
}

static void test_vs440fx_slots(void)
{
    QTestState *s = qtest_init("-M pc-vs440fx -nodefaults "
                               "-device edu -device edu -device edu "
                               "-device edu");
    static const unsigned slots[] = { 0x0b, 0x0f, 0x11, 0x13 };

    for (unsigned pass = 0; pass < 2; pass++) {
        unsigned next = 0;
        for (unsigned dev = 1; dev < 32; dev++) {
            if (dev == 7) {
                g_assert_cmphex(chipset_id(s, dev << 3), ==, 0x70008086);
            } else if (next < G_N_ELEMENTS(slots) && dev == slots[next]) {
                g_assert_cmphex(chipset_id(s, dev << 3), ==, 0x11e81234);
                next++;
            } else {
                g_assert_cmphex(chipset_id(s, dev << 3), ==, UINT32_MAX);
            }
        }
        g_assert_cmpuint(next, ==, G_N_ELEMENTS(slots));
        if (!pass) {
            qtest_system_reset(s);
        }
    }
    qtest_quit(s);
}

static void test_vs440fx_reserved_slot(void)
{
    if (g_test_subprocess()) {
        QTestState *s = qtest_init("-M pc-vs440fx -nodefaults "
                                   "-device edu,addr=02");
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*slot 2 function 0*reserved*");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/piix/config/pc-alias", test_pc_alias);
    qtest_add_func("/piix/config/vs440fx-defaults", test_vs440fx_defaults);
    if (qtest_has_device("edu")) {
        qtest_add_func("/piix/config/vs440fx-slots", test_vs440fx_slots);
        qtest_add_func("/piix/config/vs440fx-reserved", test_vs440fx_reserved_slot);
    }
    qtest_add_func("/piix/config/native-apm/pic-isolation",
                   test_piix3_apm_pic_isolation);
    qtest_add_data_func("/piix/config/native-apm/on", GINT_TO_POINTER(1),
                        test_piix3_native_apm);
    qtest_add_data_func("/piix/config/native-apm/off", GINT_TO_POINTER(0),
                        test_piix3_native_apm);
    qtest_add_data_func("/piix/config/machine-name/alias", "pc",
                        test_fx_machine_name);
    qtest_add_data_func("/piix/config/machine-name/canonical", "pc-i440fx",
                        test_fx_machine_name);
    qtest_add_data_func("/piix/config/machine-name/legacy", "pc-hardware",
                        test_fx_machine_name);
    qtest_add_func("/piix/config/piix3-header", test_piix3_header);
    qtest_add_func("/piix/config/pirq-rewrites", test_piix3_pirq_rewrites);
    qtest_add_func("/piix/config/mirq0/secondary", test_piix3_mirq0_secondary);
    qtest_add_data_func("/piix/config/mirq0/board-irq15", GINT_TO_POINTER(0),
                        test_piix3_board_mbirq0);
    qtest_add_data_func("/piix/config/mirq0/board-mirq0", GINT_TO_POINTER(1),
                        test_piix3_board_mbirq0);
    qtest_add_data_func("/piix/config/mirq0/board-compat", GINT_TO_POINTER(2),
                        test_piix3_board_mbirq0);
    qtest_add_func("/piix/config/vs440fx-required-ide-decode",
                   test_vs440fx_required_ide_decode);
    qtest_add_data_func("/piix/config/usb-pirqd/standard", GINT_TO_POINTER(0),
                        test_piix3_usb_pirqd);
    qtest_add_data_func("/piix/config/usb-pirqd/vs440fx", GINT_TO_POINTER(1),
                        test_piix3_usb_pirqd);
    qtest_add_data_func("/piix/config/regs/strict", GINT_TO_POINTER(1),
                        test_piix3_config_regs);
    qtest_add_data_func("/piix/config/regs/compat", GINT_TO_POINTER(0),
                        test_piix3_config_regs);
    qtest_add_data_func("/piix/config/ide-header/strict", GINT_TO_POINTER(1),
                        test_piix3_ide_header);
    qtest_add_data_func("/piix/config/ide-header/compat", GINT_TO_POINTER(0),
                        test_piix3_ide_header);
    qtest_add_data_func("/piix/config/440fx-native", GINT_TO_POINTER(0),
                        test_440fx_pairing);
    if (qtest_has_device("PIIX4_PM")) {
        qtest_add_func("/piix/config/apm-reset", test_piix4_apm_reset);
        qtest_add_func("/piix/config/pm-timer-rearm", test_piix_pm_timer_rearm);
        qtest_add_data_func("/piix/config/sci-atapi/strict", GINT_TO_POINTER(1),
                            test_piix_sci_atapi_handoff);
        qtest_add_data_func("/piix/config/sci-atapi/compat", GINT_TO_POINTER(0),
                            test_piix_sci_atapi_handoff);
        qtest_add_func("/piix/config/sci-atapi/acpi-only",
                       test_piix_sci_acpi_only);
        qtest_add_data_func("/piix/config/440fx-acpi-extension",
                            GINT_TO_POINTER(1), test_440fx_pairing);
    }
    return g_test_run();
}
