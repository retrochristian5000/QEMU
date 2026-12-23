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

/*
 * Older Linux x86 inb_p/outb_p use an OUT to port 80h to delay
 * peripheral I/O. Check that this traffic neither aliases the ISA
 * DMA page registers nor consumes the alternative delay port EDh.
 */
static void test_postcard_linux_io(gconstpointer opaque)
{
    bool card = GPOINTER_TO_UINT(opaque);
    QTestState *qts = qtest_initf("-machine pc -nodefaults %s",
                                card ? "-device isa-postcard,id=post" : "");
    static const uint16_t pages[] = {
        0x81, 0x82, 0x83, 0x87, 0x89, 0x8a, 0x8b, 0x8f,
    };
    unsigned count = 0;

    for (unsigned i = 0; i < G_N_ELEMENTS(pages); i++) {
        uint8_t value = 0x10 + i;

        qtest_outb(qts, pages[i], value);
        qtest_outb(qts, 0x80, value);
        count++;
        g_assert_cmphex(qtest_inb(qts, pages[i]), ==, value);
        qtest_outb(qts, 0x80, value);
        count++;
    }
    for (unsigned i = 0; i < 512; i++) {
        qtest_outb(qts, 0x80, 0xff);
        count++;
    }
    qtest_outb(qts, 0xed, 0x55);
    g_assert_cmphex(qtest_inb(qts, 0x80), ==, 0xff);
    for (unsigned i = 0; i < G_N_ELEMENTS(pages); i++) {
        g_assert_cmphex(qtest_inb(qts, pages[i]), ==, 0x10 + i);
    }
    if (card) {
        check_property(qts, "count", count);
        check_property(qts, "code", 0xff);
        check_property(qts, "previous", 0xff);
        qtest_outb(qts, 0x80, 0x00);
        check_property(qts, "count", count + 1);
        check_property(qts, "code", 0x00);
        check_property(qts, "previous", 0xff);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/isa/postcard/latch", test_postcard);
    qtest_add_data_func("/isa/postcard/linux-io/card", GUINT_TO_POINTER(1),
                        test_postcard_linux_io);
    qtest_add_data_func("/isa/postcard/linux-io/fallback", GUINT_TO_POINTER(0),
                        test_postcard_linux_io);
    return g_test_run();
}
