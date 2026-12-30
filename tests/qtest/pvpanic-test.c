/*
 * QTest testcase for PV Panic
 *
 * Copyright (c) 2014 SUSE LINUX Products GmbH
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "hw/misc/pvpanic.h"

static void test_panic_nopause(void)
{
    uint8_t val;
    QDict *response, *data;
    QTestState *qts;

    qts = qtest_init("-device pvpanic -action panic=none");

    val = qtest_inb(qts, 0x505);
    g_assert_cmpuint(val, ==, PVPANIC_EVENTS);

    qtest_outb(qts, 0x505, 0x1);

    response = qtest_qmp_eventwait_ref(qts, "GUEST_PANICKED");
    g_assert(qdict_haskey(response, "data"));
    data = qdict_get_qdict(response, "data");
    g_assert(qdict_haskey(data, "action"));
    g_assert_cmpstr(qdict_get_str(data, "action"), ==, "run");
    qobject_unref(response);

    qtest_quit(qts);
}

static void test_panic(void)
{
    uint8_t val;
    QDict *response, *data;
    QTestState *qts;

    qts = qtest_init("-device pvpanic -action panic=pause");

    val = qtest_inb(qts, 0x505);
    g_assert_cmpuint(val, ==, PVPANIC_EVENTS);

    qtest_outb(qts, 0x505, 0x1);

    response = qtest_qmp_eventwait_ref(qts, "GUEST_PANICKED");
    g_assert(qdict_haskey(response, "data"));
    data = qdict_get_qdict(response, "data");
    g_assert(qdict_haskey(data, "action"));
    g_assert_cmpstr(qdict_get_str(data, "action"), ==, "pause");
    qobject_unref(response);

    qtest_quit(qts);
}

static void test_pvshutdown(void)
{
    uint8_t val;
    QDict *response, *data;
    QTestState *qts;

    qts = qtest_init("-device pvpanic");

    val = qtest_inb(qts, 0x505);
    g_assert_cmpuint(val, ==, PVPANIC_EVENTS);

    qtest_outb(qts, 0x505, PVPANIC_SHUTDOWN);

    response = qtest_qmp_eventwait_ref(qts, "GUEST_PVSHUTDOWN");
    qobject_unref(response);

    response = qtest_qmp_eventwait_ref(qts, "SHUTDOWN");
    g_assert(qdict_haskey(response, "data"));
    data = qdict_get_qdict(response, "data");
    g_assert(qdict_haskey(data, "guest"));
    g_assert(qdict_get_bool(data, "guest"));
    g_assert(qdict_haskey(data, "reason"));
    g_assert_cmpstr(qdict_get_str(data, "reason"), ==, "guest-shutdown");
    qobject_unref(response);

    qtest_quit(qts);
}

static void test_panic_exit_failure(void)
{
    QTestState *qts = qtest_init(
        "-device pvpanic -action panic=exit-failure,shutdown=pause");

    qtest_set_expected_status(qts, EXIT_FAILURE);
    qtest_outb(qts, 0x505, PVPANIC_PANICKED);
    qtest_qmp_eventwait(qts, "GUEST_PANICKED");
    qtest_qmp_eventwait(qts, "SHUTDOWN");
    qtest_wait_qemu(qts);
    qtest_quit(qts);
}

static void test_paused_shutdown_exit_code(void)
{
    QTestState *qts;

    if (!qtest_has_device("isa-debug-exit")) {
        g_test_skip("isa-debug-exit unavailable");
        return;
    }
    qts = qtest_init("-device isa-debug-exit -action shutdown=pause");

    /* Writing zero requests exit status 1, but this action pauses. */
    qtest_outb(qts, 0x501, 0);
    qtest_qmp_eventwait(qts, "SHUTDOWN");
    g_assert_true(qtest_probe_child(qts));
    qtest_qmp_assert_success(qts, "{'execute':'quit'}");
    qtest_wait_qemu(qts);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/pvpanic/panic", test_panic);
    qtest_add_func("/pvpanic/panic-nopause", test_panic_nopause);
    qtest_add_func("/pvpanic/pvshutdown", test_pvshutdown);
    qtest_add_func("/pvpanic/exit-failure", test_panic_exit_failure);
    qtest_add_func("/pvpanic/paused-shutdown-exit-code",
                   test_paused_shutdown_exit_code);

    return g_test_run();
}
