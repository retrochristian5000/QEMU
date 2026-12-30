/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "../../hw/ide/ide-cache-state.h"

static void test_identify_cache_state(void)
{
    uint8_t identify[512] = { 0 };

    /* Every low byte of word 85, with contradictory legacy byte 85. */
    for (unsigned value = 0; value < 256; value++) {
        for (unsigned unrelated = 0; unrelated < 256; unrelated++) {
            identify[170] = value;
            identify[85] = unrelated;
            identify[171] = 0x40;
            g_assert_cmpint(ide_identify_write_cache_enabled(identify),
                            ==, !!(value & 0x20));
        }
    }

    /* High byte bit 5 must not be mistaken for low byte bit 5. */
    identify[170] = 0;
    identify[171] = 0x20;
    g_assert_false(ide_identify_write_cache_enabled(identify));
    identify[170] = 0x20;
    identify[171] = 0;
    g_assert_true(ide_identify_write_cache_enabled(identify));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ide/cache-state/identify-word85",
                    test_identify_cache_state);
    return g_test_run();
}
