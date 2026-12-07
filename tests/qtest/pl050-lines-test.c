/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"

#define KMI_CR 0x00
#define KMI_STAT 0x04
#define KMI_ENABLE 0x04
#define KMI_LINES 0x03

static void test_pl050_lines(void)
{
    static const uint64_t ports[] = { 0x10006000, 0x10007000 };
    QTestState *qts = qtest_init("-machine versatilepb -nodefaults");

    for (unsigned port = 0; port < ARRAY_SIZE(ports); port++) {
        uint64_t base = ports[port];
        uint64_t other = ports[port ^ 1];

        g_assert_cmphex(qtest_readl(qts, base + KMI_STAT) & KMI_LINES,
                        ==, KMI_LINES);

        for (unsigned enabled = 0; enabled < 2; enabled++) {
            for (unsigned force = 0; force < 4; force++) {
                uint32_t expected = KMI_LINES;

                if (force & 1) {
                    expected &= ~2U;
                }
                if (force & 2) {
                    expected &= ~1U;
                }

                qtest_writel(qts, base + KMI_CR,
                             force | (enabled ? KMI_ENABLE : 0));
                g_assert_cmphex(qtest_readl(qts, base + KMI_STAT) & KMI_LINES,
                                ==, expected);
                g_assert_cmphex(qtest_readl(qts, other + KMI_STAT) & KMI_LINES,
                                ==, KMI_LINES);
            }
        }

        qtest_writel(qts, base + KMI_CR, KMI_ENABLE);
        g_assert_cmphex(qtest_readl(qts, base + KMI_STAT) & KMI_LINES,
                        ==, KMI_LINES);
    }

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("versatilepb")) {
        qtest_add_func("/pl050/lines", test_pl050_lines);
    }
    return g_test_run();
}
