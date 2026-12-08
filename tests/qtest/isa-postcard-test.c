/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

static void check_property(QTestState *qts, const char *property, int value)
{
    QDict *reply = qtest_qmp(qts, "{'execute':'qom-get',"
                            "'arguments':{'path':'/machine/peripheral/post',"
                            "'property':%s}}", property);

    g_assert_cmpint(qdict_get_int(reply, "return"), ==, value);
    qobject_unref(reply);
}

static void test_postcard(void)
{
    QTestState *qts = qtest_init("-machine pc -nodefaults "
                                "-device isa-postcard,id=post");

    check_property(qts, "count", 0);
    check_property(qts, "code", 0xff);
    qtest_outb(qts, 0x80, 0xc0);
    qtest_outb(qts, 0x80, 0x52);
    check_property(qts, "count", 2);
    check_property(qts, "previous", 0xc0);
    check_property(qts, "code", 0x52);
    g_assert_cmphex(qtest_inb(qts, 0x80), ==, 0xff);
    qtest_outb(qts, 0x80, 0x52);
    check_property(qts, "count", 3);
    check_property(qts, "previous", 0x52);

    qtest_qmp_assert_success(qts, "{'execute':'system_reset'}");
    qtest_qmp_eventwait(qts, "RESET");
    check_property(qts, "count", 0);
    check_property(qts, "code", 0xff);
    check_property(qts, "previous", 0xff);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/isa/postcard/latch", test_postcard);
    return g_test_run();
}
