/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/sensor/sb600-fan.h"

static void test_fan_options(void)
{
    for (unsigned opt = 0; opt < 256; opt++) {
        unsigned mask = ((opt & 0x40) ? 1 : 0) |
                        ((opt & 0x04) ? 2 : 0) |
                        ((opt & 0x08) ? 4 : 0);

        g_assert_cmpuint(sb600_fan_output_mask(opt), ==, mask);
        for (unsigned pins = 0; pins < 4; pins++) {
            bool expected = (opt & pins & 3) != 0;

            g_assert_cmpint(sb600_fan_force_full(opt, pins & 1, pins & 2),
                            ==, expected);
        }
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/sb600/fan/options", test_fan_options);
    return g_test_run();
}
