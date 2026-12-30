/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "../../net/slirp-poll.h"

static void test_poll_conversion(void)
{
    static const struct {
        int slirp;
        int gio;
    } flags[] = {
        { SLIRP_POLL_IN, G_IO_IN },
        { SLIRP_POLL_OUT, G_IO_OUT },
        { SLIRP_POLL_PRI, G_IO_PRI },
        { SLIRP_POLL_ERR, G_IO_ERR },
        { SLIRP_POLL_HUP, G_IO_HUP },
    };

    for (unsigned int mask = 0; mask < (1U << ARRAY_SIZE(flags)); mask++) {
        int slirp = 0;
        int gio = 0;

        for (unsigned int i = 0; i < ARRAY_SIZE(flags); i++) {
            if (mask & (1U << i)) {
                slirp |= flags[i].slirp;
                gio |= flags[i].gio;
            }
        }
        g_assert_cmphex(slirp_poll_to_gio(slirp), ==, gio);
        g_assert_cmphex(slirp_gio_to_poll(gio), ==, slirp);
        g_assert_cmphex(slirp_gio_to_poll(gio | G_IO_NVAL), ==,
                        slirp | SLIRP_POLL_ERR);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/slirp/poll/conversion", test_poll_conversion);
    return g_test_run();
}
