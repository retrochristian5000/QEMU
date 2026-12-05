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

/* Low pulse mask bit 0 selects reset; the other bits do not. */
static void test_altboot_reset(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-global i8042.kbd-throttle=off");

    for (unsigned cmd = 0xf0; cmd <= 0xff; cmd++) {
        qtest_outb(s, KBD_CMD, 0xd2);
        qtest_outb(s, KBD_DATA, 0x5a);
        qtest_outb(s, KBD_CMD, cmd);
        if (!(cmd & 1)) {
            qtest_qmp_eventwait(s, "RESET");
            g_assert_cmphex(qtest_inb(s, KBD_CMD) & (OBF | AUX), ==, 0);
        } else {
            /* Non-reset pulses are no-ops in the current controller. */
            g_assert_cmphex(read_kbd(s), ==, 0x5a);
        }
    }

    /* Alternate reset through the controller output-port latch. */
    qtest_outb(s, KBD_CMD, 0xd1);
    qtest_outb(s, KBD_DATA, 0x02);
    qtest_qmp_eventwait(s, "RESET");
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & (OBF | AUX), ==, 0);

    /* Fast reset at port 92 is distinct from the controller pulse. */
    qtest_outb(s, 0x92, 0x02);
    qtest_outb(s, 0x92, 0x03);
    qtest_qmp_eventwait(s, "RESET");
    g_assert_cmphex(qtest_inb(s, 0x92) & 1, ==, 0);
    qtest_outb(s, KBD_DATA, 0xff);
    g_assert_cmphex(read_kbd(s), ==, 0xfa);
    g_assert_cmphex(read_kbd(s), ==, 0xaa);
    qtest_quit(s);
}

static void kbd_ack(QTestState *s, uint8_t cmd)
{
    qtest_outb(s, KBD_DATA, cmd);
    g_assert_cmphex(read_kbd(s), ==, 0xfa);
}

static void kbd_id(QTestState *s, uint8_t second)
{
    kbd_ack(s, 0xf2);
    g_assert_cmphex(read_kbd(s), ==, 0xab);
    g_assert_cmphex(read_kbd(s), ==, second);
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & OBF, ==, 0);
}

static void test_keyboard_identification(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-global i8042.kbd-throttle=off");

    /* The keyboard is MF2; controller translation changes its readback. */
    qtest_outb(s, KBD_CMD, 0x60);
    qtest_outb(s, KBD_DATA, 0x03);
    kbd_id(s, 0x83);
    qtest_outb(s, KBD_CMD, 0x60);
    qtest_outb(s, KBD_DATA, 0x43);
    kbd_id(s, 0x41);
    qtest_outb(s, KBD_CMD, 0x60);
    qtest_outb(s, KBD_DATA, 0x03);

    /* A new command must not be swallowed as a pending option byte. */
    kbd_ack(s, 0xed);
    kbd_id(s, 0x83);
    kbd_ack(s, 0xf3);
    qtest_outb(s, KBD_DATA, 0xee);
    g_assert_cmphex(read_kbd(s), ==, 0xee);
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & OBF, ==, 0);

    /* Ordinary option bytes still work, and defaults restore set 2. */
    kbd_ack(s, 0xed);
    kbd_ack(s, 7);
    kbd_ack(s, 0xf3);
    kbd_ack(s, 0x2b);
    kbd_ack(s, 0xf0);
    kbd_ack(s, 1);
    kbd_ack(s, 0xf5);
    kbd_ack(s, 0xf0);
    kbd_ack(s, 0);
    g_assert_cmphex(read_kbd(s), ==, 2);
    kbd_ack(s, 0xf4);
    kbd_ack(s, 0xf0);
    kbd_ack(s, 3);
    kbd_ack(s, 0xf6);
    kbd_ack(s, 0xf0);
    kbd_ack(s, 0);
    g_assert_cmphex(read_kbd(s), ==, 2);

    /* Reset must override a pending LED option and return BAT completion. */
    kbd_ack(s, 0xed);
    kbd_ack(s, 0xff);
    g_assert_cmphex(read_kbd(s), ==, 0xaa);
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & OBF, ==, 0);
    qtest_quit(s);
}

static uint8_t read_aux(QTestState *s)
{
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & (OBF | AUX), ==, OBF | AUX);
    return qtest_inb(s, KBD_DATA);
}

static void aux_cmd(QTestState *s, uint8_t cmd)
{
    qtest_outb(s, KBD_CMD, 0xd4);
    qtest_outb(s, KBD_DATA, cmd);
    g_assert_cmphex(read_aux(s), ==, 0xfa);
}

static void aux_rate(QTestState *s, uint8_t rate)
{
    aux_cmd(s, 0xf3);
    aux_cmd(s, rate);
}

static void aux_id(QTestState *s, uint8_t id)
{
    aux_cmd(s, 0xf2);
    g_assert_cmphex(read_aux(s), ==, id);
}

static void aux_reset(QTestState *s)
{
    aux_cmd(s, 0xff);
    g_assert_cmphex(read_aux(s), ==, 0xaa);
    g_assert_cmphex(read_aux(s), ==, 0);
}

static void test_intellimouse(gconstpointer opaque)
{
    const char *opts = opaque;
    QTestState *s = qtest_initf("-M pc -nodefaults %s", opts);

    aux_reset(s);
    aux_id(s, 0);

    /* A command interrupting the sample-rate sequence cancels it. */
    aux_rate(s, 200);
    aux_cmd(s, 0xe6);
    aux_rate(s, 100);
    aux_rate(s, 80);
    aux_id(s, 0);

    /* Overlapping start bytes must not select the later Explorer mode. */
    aux_rate(s, 200);
    aux_rate(s, 200);
    aux_rate(s, 80);
    aux_id(s, 0);

    aux_rate(s, 200);
    aux_rate(s, 200);
    aux_rate(s, 100);
    aux_rate(s, 80);
    aux_id(s, 3);

    /* Empty remote packet in the negotiated four-byte format. */
    aux_cmd(s, 0xf0);
    aux_cmd(s, 0xeb);
    g_assert_cmphex(read_aux(s), ==, 8);
    for (unsigned i = 0; i < 3; i++) {
        g_assert_cmphex(read_aux(s), ==, 0);
    }
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & OBF, ==, 0);

    aux_rate(s, 200);
    aux_rate(s, 200);
    aux_rate(s, 80);
    aux_id(s, 3);
    aux_reset(s);
    aux_id(s, 0);
    aux_cmd(s, 0xeb);
    g_assert_cmphex(read_aux(s), ==, 8);
    g_assert_cmphex(read_aux(s), ==, 0);
    g_assert_cmphex(read_aux(s), ==, 0);
    g_assert_cmphex(qtest_inb(s, KBD_CMD) & OBF, ==, 0);

    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/i8042/restart", test_restart);
    qtest_add_func("/i8042/altboot-reset", test_altboot_reset);
    qtest_add_func("/i8042/keyboard-identification",
                   test_keyboard_identification);
    qtest_add_data_func("/i8042/intellimouse/default", "", test_intellimouse);
    qtest_add_data_func("/i8042/intellimouse/alias",
                        "-global i8042.mouse-model=intellimouse",
                        test_intellimouse);
    return g_test_run();
}
