/*
 * i8042 restart regression tests
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define KBD_DATA 0x60
#define KBD_CMD  0x64
#define OBF      0x01
#define AUX      0x20

static uint8_t read_kbd(QTestState *s)
{
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & (OBF | AUX), ==, OBF);
    return qtest_inb(s, KBD_DATA);
}

static void check_restart(QTestState *s, bool pulse)
{
    if (pulse) {
        qtest_outb(s, KBD_CMD, 0xfe);
        qtest_qmp_eventwait(s, "RESET");
    } else {
        qtest_system_reset(s);
    }

    g_assert_cmphex(qtest_inb(s, KBD_CMD) & (OBF | AUX), ==, 0);
    g_assert_cmphex(qtest_inb(s, KBD_DATA), ==, 0);

    /* An odd command cannot accidentally assert the reset output port. */
    qtest_outb(s, KBD_DATA, 0xf3);
    g_assert_cmphex(read_kbd(s), ==, 0xfa);
    qtest_outb(s, KBD_DATA, 0x20);
    g_assert_cmphex(read_kbd(s), ==, 0xfa);

    qtest_outb(s, KBD_DATA, 0xff);
    g_assert_cmphex(read_kbd(s), ==, 0xfa);
    g_assert_cmphex(read_kbd(s), ==, 0xaa);
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & OBF, ==, 0);
}

static void test_restart(void)
{
    static const uint8_t incomplete[] = { 0x60, 0xd1, 0xd2, 0xd3, 0xd4 };
    QTestState *s = qtest_init("-machine pc -nodefaults "
                              "-global i8042.kbd-throttle=off");

    for (size_t i = 0; i < G_N_ELEMENTS(incomplete); i++) {
        /* Previously read data must not survive a restart. */
        qtest_outb(s, KBD_CMD, 0xd2);
        qtest_outb(s, KBD_DATA, 0x7b);
        g_assert_cmphex(read_kbd(s), ==, 0x7b);

        /* Leave output data and a controller command pending. */
        qtest_outb(s, KBD_CMD, 0xd2);
        qtest_outb(s, KBD_DATA, 0x5a);
        qtest_outb(s, KBD_CMD, incomplete[i]);
        check_restart(s, false);

        qtest_outb(s, KBD_CMD, incomplete[i]);
        check_restart(s, true);
    }

    /* Restart halfway through a keyboard-side parameter transaction. */
    qtest_outb(s, KBD_DATA, 0xed);
    g_assert_cmphex(read_kbd(s), ==, 0xfa);
    check_restart(s, true);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/i8042/restart", test_restart);
    return g_test_run();
}
