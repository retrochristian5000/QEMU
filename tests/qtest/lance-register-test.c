/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"

#define LANCE_RDP 0x78c00000
#define LANCE_RAP (LANCE_RDP + 2)

static void test_lance_rap(void)
{
    QTestState *qts = qtest_init("-M SS-5 -m 32M");
    unsigned selector;

    g_assert_cmphex(qtest_readw(qts, LANCE_RAP), ==, 0);

    /* The two-bit register selector must ignore all reserved bits. */
    for (selector = 0; selector < 4; selector++) {
        qtest_writew(qts, LANCE_RAP, selector | 0xfffc);
        g_assert_cmphex(qtest_readw(qts, LANCE_RAP), ==, selector);
    }

    /* A PCnet chip-ID probe selects CSR0/CSR1 on original LANCE. */
    qtest_writew(qts, LANCE_RAP, 0);
    g_assert_cmphex(qtest_readw(qts, LANCE_RDP), ==, 4);
    qtest_writew(qts, LANCE_RAP, 88);
    g_assert_cmphex(qtest_readw(qts, LANCE_RAP), ==, 0);
    g_assert_cmphex(qtest_readw(qts, LANCE_RDP), ==, 4);

    qtest_writew(qts, LANCE_RAP, 1);
    qtest_writew(qts, LANCE_RDP, 0x1234);
    qtest_writew(qts, LANCE_RAP, 89);
    g_assert_cmphex(qtest_readw(qts, LANCE_RDP), ==, 0x1234);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readw(qts, LANCE_RAP), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("SS-5")) {
        qtest_add_func("/lance/registers/rap", test_lance_rap);
    }

    return g_test_run();
}
