/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/i2c/sb600-smbus.h"

static void test_bar(void)
{
    g_assert_cmphex(sb600_smbus_bar_value(0), ==, 1);
    g_assert_cmphex(sb600_smbus_bar_value(0xffffffffU), ==, 0xfffffff1U);
    for (unsigned int low = 0; low < 16; low++) {
        g_assert_cmphex(sb600_smbus_bar_value(0x8040 | low), ==, 0x8041);
    }
}

static void test_decode(void)
{
    uint16_t base = 0x1234;

    g_assert_false(sb600_smbus_io_base(0x8041, 0, &base));
    g_assert_cmphex(base, ==, 0x1234);
    g_assert_false(sb600_smbus_io_base(1, 1, &base));
    g_assert_false(sb600_smbus_io_base(0x10001, 1, &base));
    g_assert_false(sb600_smbus_io_base(0xfffffff1U, 1, &base));
    g_assert_cmphex(base, ==, 0x1234);
    for (unsigned int addr = 16; addr <= 0xfff0; addr += 16) {
        g_assert_true(sb600_smbus_io_base(addr | 1, 1, &base));
        g_assert_cmphex(base, ==, addr);
        g_assert_false(sb600_smbus_io_base(addr | 1, 0xfe, &base));
    }
}

static void test_clock(void)
{
    uint32_t hz = 123;

    g_assert_false(sb600_smbus_clock_hz(66000000, 0, &hz));
    g_assert_false(sb600_smbus_clock_hz(0, 160, &hz));
    g_assert_cmpuint(hz, ==, 123);
    g_assert_true(sb600_smbus_clock_hz(66000000, SB600_SMBUS_CLOCK_RESET,
                                      &hz));
    g_assert_cmpuint(hz, ==, 103125);
    g_assert_true(sb600_smbus_clock_hz(66000000, 255, &hz));
    g_assert_cmpuint(hz, ==, 64705);
    for (unsigned int divider = 1; divider <= 255; divider++) {
        g_assert_true(sb600_smbus_clock_hz(66000000, divider, &hz));
        g_assert_cmpuint(hz, ==, 66000000 / (4 * divider));
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/sb600/smbus/bar", test_bar);
    g_test_add_func("/sb600/smbus/decode", test_decode);
    g_test_add_func("/sb600/smbus/clock", test_clock);
    return g_test_run();
}
