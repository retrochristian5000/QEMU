/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "../../ui/keymap-policy.h"

static void test_physical_code(void)
{
    for (unsigned int code = 0; code <= 0xff; code++) {
        for (unsigned int modifiers = 0; modifiers < 16; modifiers++) {
            g_assert_cmphex(keymap_physical_code(code | (modifiers << 8)),
                            ==, code);
        }
    }
    /* US less-than and greater-than aliases, including ISO key 56h. */
    g_assert_cmphex(keymap_physical_code(0x133), ==, 0x33);
    g_assert_cmphex(keymap_physical_code(0x156), ==, 0x56);
    g_assert_cmphex(keymap_physical_code(0x9d), ==, 0x9d);
}

static void test_numlock_sensitive(void)
{
    static const unsigned int keys[] = {
        0x47, 0x48, 0x49, 0x4b, 0x4c, 0x4d,
        0x4f, 0x50, 0x51, 0x52, 0x53,
    };

    for (unsigned int code = 0; code <= 0xff; code++) {
        bool expected = false;

        for (unsigned int i = 0; i < G_N_ELEMENTS(keys); i++) {
            expected |= code == keys[i];
        }
        g_assert_cmpint(keymap_numlock_sensitive(code), ==, expected);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/keymap/physical-code", test_physical_code);
    g_test_add_func("/keymap/numlock-sensitive", test_numlock_sensitive);
    return g_test_run();
}
