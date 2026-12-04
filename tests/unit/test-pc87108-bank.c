/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/char/pc87108-bank.h"

static void test_bank_decode(void)
{
    static const uint8_t selectors[] = {
        0x00, 0x80, 0xe0, 0xe4, 0xe8, 0xec, 0xf0, 0xf4,
    };
    unsigned counts[9] = { 0 };

    for (unsigned i = 0; i < ARRAY_SIZE(selectors); i++) {
        g_assert_cmpint(pc87108_bank_decode(selectors[i]), ==, i);
    }

    for (unsigned i = 0; i < 256; i++) {
        int bank = pc87108_bank_decode(i);

        g_assert_cmpint(bank, >=, -1);
        g_assert_cmpint(bank, <=, 7);
        counts[bank + 1]++;
        if (i < 0x80) {
            g_assert_cmpint(bank, ==, 0);
        } else if (i < 0xc0 || i % 4) {
            g_assert_cmpint(bank, ==, 1);
        } else if (i < 0xe0 || i >= 0xf8) {
            g_assert_cmpint(bank, ==, -1);
        } else {
            g_assert_cmpint(bank, ==, 2 + (i - 0xe0) / 4);
        }
    }

    g_assert_cmpuint(counts[0], ==, 10);
    g_assert_cmpuint(counts[1], ==, 128);
    g_assert_cmpuint(counts[2], ==, 112);
    for (unsigned i = 3; i < ARRAY_SIZE(counts); i++) {
        g_assert_cmpuint(counts[i], ==, 1);
    }
}

static void test_line_control_shadow(void)
{
    PC87108BankState s;

    pc87108_bank_reset(&s);
    g_assert_cmphex(s.bsr, ==, 0);
    g_assert_cmphex(s.lcr, ==, 0);
    for (unsigned value = 0; value < 0x80; value++) {
        pc87108_bank_write(&s, value);
        g_assert_cmphex(s.bsr, ==, value);
        g_assert_cmphex(s.lcr, ==, value);
        for (unsigned selector = 0x80; selector < 0x100; selector++) {
            pc87108_bank_write(&s, selector);
            g_assert_cmphex(s.bsr, ==, selector);
            g_assert_cmphex(s.lcr, ==, value);
        }
    }
    pc87108_bank_reset(&s);
    g_assert_cmphex(s.bsr, ==, 0);
    g_assert_cmphex(s.lcr, ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/pc87108/bank/decode", test_bank_decode);
    g_test_add_func("/pc87108/bank/line-control", test_line_control_shadow);
    return g_test_run();
}
