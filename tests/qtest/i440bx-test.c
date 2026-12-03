/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "hw/pci/pci_regs.h"

static uint8_t bx_readb(QTestState *s, unsigned reg)
{
    qtest_outl(s, 0xcf8, 0x80000000 | (reg & ~3));
    return qtest_inb(s, 0xcfc + (reg & 3));
}

static void bx_writeb(QTestState *s, unsigned reg, uint8_t val)
{
    qtest_outl(s, 0xcf8, 0x80000000 | (reg & ~3));
    qtest_outb(s, 0xcfc + (reg & 3), val);
}

static void test_i440bx_config(void)
{
    /*
     * qtest does not execute firmware; stock BIOS is sufficient for
     * configuration-space checks while the CPU remains stopped.
     */
    QTestState *s = qtest_init("-machine pc-i440bx -m 256M "
                               "-bios bios-256k.bin -nic none");
    unsigned i;
    QDict *reply = qtest_qmp(s,
        "{'execute':'qom-get','arguments':"
        "{'path':'/machine/i440fx','property':'type'}}");

    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "i440BX-pcihost");
    qobject_unref(reply);

    /* A 440BX with AGP disabled must not mark its PCI root as AGP. */
    reply = qtest_qmp_assert_success_ref(s,
        "{'execute':'qom-get','arguments':"
        "{'path':'pci.0','property':'agp-port'}}");
    g_assert_false(qdict_get_bool(reply, "return"));
    qobject_unref(reply);

    qtest_outl(s, 0xcf8, 0x80000000);
    g_assert_cmphex(qtest_inl(s, 0xcfc), ==, 0x71928086);
    qtest_outl(s, 0xcf8, 0x80000004);
    g_assert_cmphex(qtest_inw(s, 0xcfc), ==, 0x0006);
    g_assert_cmphex(qtest_inw(s, 0xcfe), ==, 0x0200);
    g_assert_cmphex(bx_readb(s, 0x57), ==, 0);
    g_assert_cmphex(bx_readb(s, 0x58), ==, 3);
    g_assert_cmphex(bx_readb(s, 0x7a), ==, 2);
    g_assert_cmphex(bx_readb(s, 0x60), ==, 16);
    for (i = 0x61; i <= 0x67; i++) {
        g_assert_cmphex(bx_readb(s, i), ==, 32);
    }

    bx_writeb(s, 0x7a, 0xff);
    g_assert_cmphex(bx_readb(s, 0x7a), ==, 2);
    bx_writeb(s, 0x67, 0xff);
    g_assert_cmphex(bx_readb(s, 0x67), ==, 32);
    bx_writeb(s, 0x59, 0xff);
    g_assert_cmphex(bx_readb(s, 0x59), ==, 0x30);
    bx_writeb(s, 0x5a, 0xff);
    g_assert_cmphex(bx_readb(s, 0x5a), ==, 0x33);

    bx_writeb(s, 0x72, 0x48);
    g_assert_cmphex(bx_readb(s, 0x72), ==, 0x4a);
    bx_writeb(s, 0x72, 0x58);
    g_assert_cmphex(bx_readb(s, 0x72), ==, 0x1a);
    bx_writeb(s, 0x72, 0x48);
    g_assert_cmphex(bx_readb(s, 0x72), ==, 0x1a);
    bx_writeb(s, 0x72, 0);
    g_assert_cmphex(bx_readb(s, 0x72), ==, 0x1a);

    qtest_system_reset(s);
    g_assert_cmphex(bx_readb(s, 0x72), ==, 2);
    g_assert_cmphex(bx_readb(s, 0x59), ==, 0);
    g_assert_cmphex(bx_readb(s, 0x5a), ==, 0);
    g_assert_cmphex(bx_readb(s, 0x67), ==, 32);
    qtest_quit(s);
}

static void test_i440bx_register_storage(void)
{
    QTestState *s = qtest_init("-machine pc-i440bx -m 128M "
                               "-bios bios-256k.bin -nodefaults");

    g_assert_cmphex(bx_readb(s, 0x71), ==, 0x1f);
    g_assert_cmphex(bx_readb(s, 0x7b), ==, 0x38);
    g_assert_cmphex(bx_readb(s, 0x7c), ==, 0);
    g_assert_cmphex(bx_readb(s, PCI_LATENCY_TIMER), ==, 0);
    bx_writeb(s, PCI_LATENCY_TIMER, 0xff);
    g_assert_cmphex(bx_readb(s, PCI_LATENCY_TIMER), ==, 0xf8);

    for (unsigned i = 0; i < 8; i++) {
        g_assert_cmphex(bx_readb(s, 0xd0 + i), ==, 0);
    }
    /* Native PCI byte, word and dword accesses to the eight-byte workspace. */
    qtest_outl(s, 0xcf8, 0x800000d0);
    qtest_outl(s, 0xcfc, 0x78563412);
    qtest_outl(s, 0xcf8, 0x800000d4);
    qtest_outw(s, 0xcfc, 0xbc9a);
    bx_writeb(s, 0xd6, 0xde);
    bx_writeb(s, 0xd7, 0xf0);
    qtest_outl(s, 0xcf8, 0x800000d0);
    g_assert_cmphex(qtest_inl(s, 0xcfc), ==, 0x78563412);
    qtest_outl(s, 0xcf8, 0x800000d4);
    g_assert_cmphex(qtest_inl(s, 0xcfc), ==, 0xf0debc9a);
    g_assert_cmphex(bx_readb(s, 0xcf), ==, 0);
    g_assert_cmphex(bx_readb(s, 0xd8), ==, 0);

    qtest_system_reset(s);
    g_assert_cmphex(bx_readb(s, PCI_LATENCY_TIMER), ==, 0);
    g_assert_cmphex(bx_readb(s, 0x71), ==, 0x1f);
    g_assert_cmphex(bx_readb(s, 0x7b), ==, 0x38);
    for (unsigned i = 0; i < 8; i++) {
        g_assert_cmphex(bx_readb(s, 0xd0 + i), ==, 0);
    }
    qtest_quit(s);
}

static void test_i440bx_default_bios(void)
{
    QTestState *s;

    if (!g_getenv("QTEST_WHP_SEABIOS")) {
        g_test_skip("440BX-compatible generated firmware is not enabled");
        return;
    }
    /* Exercise the actual machine default, without an explicit -bios. */
    s = qtest_init("-machine pc-i440bx -m 128M -nodefaults -nic none");
    qtest_outl(s, 0xcf8, 0x80000000);
    g_assert_cmphex(qtest_inl(s, 0xcfc), ==, 0x71928086);
    qtest_system_reset(s);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("i440bx/config", test_i440bx_config);
    qtest_add_func("i440bx/register-storage", test_i440bx_register_storage);
    qtest_add_func("i440bx/default-bios", test_i440bx_default_bios);
    return g_test_run();
}
