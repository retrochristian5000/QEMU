/*
 * QTest testcases for ich9 case
 *
 * Copyright (c) 2020 Li Qiang <liq3ea@gmail.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"

#include "libqtest.h"

static void test_lp1878642_pci_bus_get_irq_level_assert(void)
{
    QTestState *s;

    s = qtest_init("-M q35 "
                   "-nographic -monitor none -serial none");

    qtest_outl(s, 0xcf8, 0x8000f840); /* PMBASE */
    qtest_outl(s, 0xcfc, 0x5d00);
    qtest_outl(s, 0xcf8, 0x8000f844); /* ACPI_CTRL */
    qtest_outl(s, 0xcfc, 0xeb);
    qtest_outw(s, 0x5d02, 0x205d);
    qtest_quit(s);
}

static void test_ich9_apm_reset(void)
{
    QTestState *s = qtest_init("-M q35 -nodefaults");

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

int main(int argc, char **argv)
{
    const char *arch = qtest_get_arch();

    g_test_init(&argc, &argv, NULL);

    if (strcmp(arch, "i386") == 0 || strcmp(arch, "x86_64") == 0) {
        qtest_add_func("ich9/apm-reset", test_ich9_apm_reset);
        qtest_add_func("ich9/test_lp1878642_pci_bus_get_irq_level_assert",
                       test_lp1878642_pci_bus_get_irq_level_assert);
    }

    return g_test_run();
}
