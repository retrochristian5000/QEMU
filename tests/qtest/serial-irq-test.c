/*
 * PC NS16550A OUT2 interrupt gate regression.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define COM1 0x3f8
#define IER (COM1 + 1)
#define IIR (COM1 + 2)
#define MCR (COM1 + 4)

static void test_out2(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M %s -nodefaults -serial null",
                               strict ? "pc" : "generic-pc");

    qtest_irq_intercept_in(s, "ioapic");
    g_assert_cmphex(qtest_inb(s, MCR), ==, strict ? 0 : 8);
    qtest_outb(s, MCR, 0);
    qtest_outb(s, IER, 2); /* THRE interrupt */
    g_assert_cmpint(qtest_get_irq(s, 4), ==, !strict);

    /* IIR is independent of the external gate; reading THRE acknowledges. */
    g_assert_cmphex(qtest_inb(s, IIR) & 0xf, ==, 2);
    g_assert_false(qtest_get_irq(s, 4));
    qtest_outb(s, IER, 0);
    qtest_outb(s, IER, 2);
    qtest_outb(s, MCR, 8);
    g_assert_true(qtest_get_irq(s, 4));

    /* Closing and reopening the gate must preserve the pending source. */
    qtest_outb(s, MCR, 0);
    g_assert_cmpint(qtest_get_irq(s, 4), ==, !strict);
    qtest_outb(s, MCR, 8);
    g_assert_true(qtest_get_irq(s, 4));
    g_assert_cmphex(qtest_inb(s, IIR) & 0xf, ==, 2);
    g_assert_false(qtest_get_irq(s, 4));

    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, MCR), ==, strict ? 0 : 8);
    g_assert_cmphex(qtest_inb(s, IER), ==, 0);
    g_assert_false(qtest_get_irq(s, 4));
    qtest_quit(s);
}

static void test_dataport_msi(gconstpointer opaque)
{
    const uint16_t com2 = 0x2f8;
    bool attached = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc -nodefaults -serial none %s",
                               attached ?
                               "-chardev modem,id=dp,model=att-paradyne-3740 "
                               "-device ns16550a,index=1,chardev=dp" :
                               "-device att-paradyne-3740,index=1");

    qtest_irq_intercept_in(s, "ioapic");
    g_assert_cmphex(qtest_inb(s, com2 + 4), ==, 0);
    /* The DataPort factory profile makes CTS follow DTR. */
    g_assert_cmphex(qtest_inb(s, com2 + 6) & 0x30, ==, 0x20);
    qtest_outb(s, com2 + 1, 8); /* MSI */
    qtest_outb(s, com2 + 4, 1); /* DTR, OUT2 disabled */

    g_assert_cmphex(qtest_inb(s, com2 + 2) & 0xf, ==, 0);
    g_assert_false(qtest_get_irq(s, 3));
    qtest_outb(s, com2 + 4, 9); /* DTR and OUT2 */
    g_assert_true(qtest_get_irq(s, 3));
    g_assert_cmphex(qtest_inb(s, com2 + 6) & 0x11, ==, 0x11);
    g_assert_false(qtest_get_irq(s, 3));

    qtest_outb(s, com2 + 4, 8); /* Drop DTR, keep OUT2 */
    g_assert_true(qtest_get_irq(s, 3));
    g_assert_cmphex(qtest_inb(s, com2 + 6) & 0x11, ==, 1);
    g_assert_false(qtest_get_irq(s, 3));

    /* A DTR pulse must latch CTS changes even without advancing time. */
    qtest_outb(s, com2 + 4, 9);
    g_assert_true(qtest_get_irq(s, 3));
    qtest_outb(s, com2 + 4, 8);
    g_assert_true(qtest_get_irq(s, 3));
    g_assert_cmphex(qtest_inb(s, com2 + 6) & 0x11, ==, 1);
    g_assert_false(qtest_get_irq(s, 3));

    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, com2 + 4), ==, 0);
    g_assert_cmphex(qtest_inb(s, com2 + 1), ==, 0);
    g_assert_false(qtest_get_irq(s, 3));
    qtest_quit(s);
}

static void test_serial_backend_change(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -serial none "
                              "-chardev null,id=link "
                              "-device ns16550a,index=0,chardev=link");

    qtest_outb(s, COM1 + 3, 3);
    qtest_outb(s, MCR, 8);
    qtest_outb(s, COM1, 'A');
    g_assert_cmphex(qtest_inb(s, COM1 + 5) & 0x60, ==, 0x60);
    qtest_outb(s, COM1 + 3, 0x43);
    qtest_outb(s, COM1, 'T');
    qtest_outb(s, COM1 + 3, 3);

    qtest_qmp_assert_success(s,
        "{'execute':'chardev-change','arguments':{'id':'link',"
        "'backend':{'type':'modem','data':{'model':'att-paradyne-3740'}}}}");
    g_assert_cmphex(qtest_inb(s, COM1 + 6) & 0xf0, ==, 0x20);
    qtest_outb(s, MCR, 9);
    g_assert_cmphex(qtest_inb(s, COM1 + 6) & 0xf0, ==, 0x30);
    qtest_outb(s, COM1, 'A');
    g_assert_cmphex(qtest_inb(s, COM1 + 5) & 1, ==, 1);
    g_assert_cmphex(qtest_inb(s, COM1), ==, 'A');

    qtest_qmp_assert_success(s,
        "{'execute':'chardev-change','arguments':{'id':'link',"
        "'backend':{'type':'null','data':{}}}}");
    g_assert_cmphex(qtest_inb(s, COM1 + 6) & 0xf0, ==, 0xb0);

    /* The new modem must receive the already asserted DTR before MSR
     * is sampled, without introducing a spurious CTS transition. */
    qtest_qmp_assert_success(s,
        "{'execute':'chardev-change','arguments':{'id':'link',"
        "'backend':{'type':'modem','data':{'model':'att-paradyne-3740'}}}}");
    g_assert_cmphex(qtest_inb(s, COM1 + 6) & 0xf1, ==, 0x30);
    qtest_qmp_assert_success(s,
        "{'execute':'chardev-change','arguments':{'id':'link',"
        "'backend':{'type':'null','data':{}}}}");
    qtest_outb(s, COM1, 'T');
    g_assert_cmphex(qtest_inb(s, COM1 + 5) & 0x61, ==, 0x60);
    qtest_outb(s, COM1 + 3, 0x43);
    qtest_outb(s, COM1, 'A');
    qtest_outb(s, COM1 + 3, 3);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_data_func("/serial/irq/ns16550a-out2", GINT_TO_POINTER(1),
                        test_out2);
    qtest_add_data_func("/serial/irq/generic-compat", GINT_TO_POINTER(0),
                        test_out2);
    qtest_add_data_func("/serial/irq/dataport-3740-msi", GINT_TO_POINTER(0),
                        test_dataport_msi);
    qtest_add_data_func("/serial/irq/dataport-3740-attached-msi",
                        GINT_TO_POINTER(1), test_dataport_msi);
    qtest_add_func("/serial/backend/change", test_serial_backend_change);
    return g_test_run();
}
