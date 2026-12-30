/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/sensor/w83627hf-fan.h"

static void test_counts(void)
{
    uint32_t rpm;

    for (unsigned div = 0; div < 8; div++) {
        g_assert_cmpuint(w83627hf_fan_count(0, div), ==, 255);
        g_assert_cmpuint(w83627hf_fan_count(UINT32_MAX, div), ==, 1);
        g_assert_false(w83627hf_fan_rpm(0, div, &rpm));
        g_assert_true(w83627hf_fan_rpm(255, div, &rpm));
        g_assert_cmpuint(rpm, ==, 0);

        for (unsigned count = 1; count < 255; count++) {
            g_assert_true(w83627hf_fan_rpm(count, div, &rpm));
            g_assert_cmpuint(rpm, ==, 1350000U / (count << div));
        }
    }

    g_assert_cmpuint(w83627hf_fan_count(4400, 1), ==, 153);
    g_assert_cmpuint(w83627hf_fan_count(2200, 2), ==, 153);
    g_assert_cmpuint(w83627hf_fan_count(3000, 1), ==, 225);
    g_assert_cmpuint(w83627hf_fan_count(1000, 1), ==, 255);
    g_assert_cmpuint(w83627hf_fan_count(1000, 3), ==, 169);
    g_assert_cmpuint(w83627hf_fan_count(1000, 8), ==, 255);
    g_assert_false(w83627hf_fan_rpm(100, 8, &rpm));
}

static void test_limits(void)
{
    for (unsigned count = 0; count <= 255; count++) {
        for (unsigned limit = 0; limit <= 255; limit++) {
            g_assert_cmpint(w83627hf_fan_below_limit(count, limit), ==,
                            count > limit);
        }
    }
    g_assert_false(w83627hf_fan_below_limit(255, 255));
    g_assert_true(w83627hf_fan_below_limit(255, 254));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/w83627hf/fan/counts", test_counts);
    g_test_add_func("/w83627hf/fan/limits", test_limits);
    return g_test_run();
}
