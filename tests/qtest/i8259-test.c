/*
 * Intel 8259A interrupt controller regression tests.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define OCW3_IRR     0x0a
#define OCW3_ISR     0x0b
#define OCW3_POLL    0x0c
#define OCW3_SMM_ON  0x68
#define OCW3_SMM_OFF 0x48

/* The board creates the two ISA PICs as unnamed QOM children. */
static char *find_pic(QTestState *s, bool master, bool strict)
{
    QDict *reply = qtest_qmp(s,
        "{'execute':'qom-list','arguments':{'path':'/machine/unattached'}}");
    QList *children = qdict_get_qlist(reply, "return");
    const QListEntry *entry;
    char *found = NULL;

    g_assert_nonnull(children);
    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));
        const char *type = qdict_get_str(child, "type");

        if (!strcmp(type, strict ? "child<i8259a>" :
                                   "child<isa-i8259>")) {
            g_autofree char *path = g_strdup_printf(
                "/machine/unattached/%s", qdict_get_str(child, "name"));
            QDict *prop = qtest_qmp(s,
                "{'execute':'qom-get','arguments':"
                "{'path':%s,'property':'master'}}", path);

            g_assert_true(qdict_haskey(prop, "return"));
            if (qdict_get_bool(prop, "return") == master) {
                g_assert_null(found);
                found = g_strdup(path);
            }
            qobject_unref(prop);
        }
    }
    qobject_unref(reply);
    g_assert_nonnull(found);
    return found;
}

static void pulse_irq(QTestState *s, const char *path, unsigned irq)
{
    qtest_set_irq_in(s, path, "unnamed-gpio-in", irq, 0);
    qtest_set_irq_in(s, path, "unnamed-gpio-in", irq, 1);
    qtest_set_irq_in(s, path, "unnamed-gpio-in", irq, 0);
}

static unsigned pic_poll(QTestState *s, unsigned base)
{
    qtest_outb(s, base, OCW3_POLL);
    return qtest_inb(s, base);
}

static unsigned pic_isr(QTestState *s, unsigned base)
{
    qtest_outb(s, base, OCW3_ISR);
    return qtest_inb(s, base);
}

static void init_pic_icw1(QTestState *s, unsigned base, bool master,
                          uint8_t icw1)
{
    qtest_outb(s, base, icw1);
    qtest_outb(s, base + 1, master ? 0x20 : 0x28);
    qtest_outb(s, base + 1, master ? 4 : 2);
    qtest_outb(s, base + 1, 1);
    qtest_outb(s, base + 1, 0);
}

static void init_pic(QTestState *s, unsigned base, bool master)
{
    init_pic_icw1(s, base, master, 0x11);
}

static unsigned pic_irr(QTestState *s, unsigned base)
{
    qtest_outb(s, base, OCW3_IRR);
    return qtest_inb(s, base);
}

static void init_pic_poll_mode(QTestState *s, unsigned base, bool master,
                               bool auto_eoi)
{
    qtest_outb(s, base, 0x11);
    qtest_outb(s, base + 1, master ? 0x08 : 0x70);
    qtest_outb(s, base + 1, master ? 4 : 2);
    qtest_outb(s, base + 1, auto_eoi ? 3 : 1);
    qtest_outb(s, base + 1, 0);
}

static void test_cascade_poll(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc,hpet=off,pit=off,"
                               "chipset-controllers=%s -nodefaults",
                               strict ? "on" : "off");
    g_autofree char *slave = find_pic(s, false, strict);

    for (unsigned mode = 0; mode < 4; mode++) {
        bool master_aeoi = mode & 1;
        bool slave_aeoi = mode & 2;

        init_pic_poll_mode(s, 0x20, true, master_aeoi);
        init_pic_poll_mode(s, 0xa0, false, slave_aeoi);
        /* IRQ11 and IRQ14 (the primary ATA IRQ) are pending together. */
        pulse_irq(s, slave, 3);
        pulse_irq(s, slave, 6);
        g_assert_cmphex(pic_poll(s, 0x20), ==, 0x82);
        g_assert_cmphex(pic_poll(s, 0xa0), ==, 0x83);
        if (!slave_aeoi) {
            qtest_outb(s, 0xa0, 0x20);
        }
        if (!master_aeoi) {
            qtest_outb(s, 0x20, 0x20);
        }

        g_assert_cmphex(pic_poll(s, 0x20), ==, 0x82);
        g_assert_cmphex(pic_poll(s, 0xa0), ==, 0x86);
        if (!slave_aeoi) {
            qtest_outb(s, 0xa0, 0x20);
        }
        if (!master_aeoi) {
            qtest_outb(s, 0x20, 0x20);
        }
        g_assert_cmphex(pic_poll(s, 0x20), ==, 0);
        g_assert_cmphex(pic_poll(s, 0xa0), ==, 0);
        g_assert_cmphex(pic_isr(s, 0x20), ==, 0);
        g_assert_cmphex(pic_isr(s, 0xa0), ==, 0);
    }
    qtest_quit(s);
}

static void test_sfnm_cascade_priority(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc,hpet=off,pit=off,"
                               "chipset-controllers=%s -nodefaults",
                               strict ? "on" : "off");
    g_autofree char *master = find_pic(s, true, strict);
    g_autofree char *slave = find_pic(s, false, strict);

    /* ICW4: SFNM on the master, ordinary fully nested slave. */
    qtest_outb(s, 0x20, 0x11);
    qtest_outb(s, 0x21, 0x08);
    qtest_outb(s, 0x21, 4);
    qtest_outb(s, 0x21, 0x11);
    qtest_outb(s, 0x21, 0);
    init_pic(s, 0xa0, false);
    pulse_irq(s, slave, 7);
    g_assert_cmphex(pic_poll(s, 0x20), ==, 0x82);
    g_assert_cmphex(pic_poll(s, 0xa0), ==, 0x87);

    /* IRQ3 is below the active cascade; it must not preempt on Intel. */
    pulse_irq(s, master, 3);
    g_assert_cmphex(pic_poll(s, 0x20), ==, strict ? 0 : 0x83);
    if (!strict) {
        qtest_outb(s, 0x20, 0x63);
    }
    /* IRQ1 is higher priority and can preempt normally. */
    pulse_irq(s, master, 1);
    g_assert_cmphex(pic_poll(s, 0x20), ==, 0x81);
    qtest_outb(s, 0x20, 0x61);

    /* Higher-priority ATA IRQ14 can nest within ATAPI IRQ15. */
    pulse_irq(s, slave, 6);
    g_assert_cmphex(pic_poll(s, 0x20), ==, 0x82);
    g_assert_cmphex(pic_poll(s, 0xa0), ==, 0x86);
    g_assert_cmphex(pic_isr(s, 0xa0), ==, 0xc0);
    qtest_outb(s, 0xa0, 0x66);
    g_assert_cmphex(pic_isr(s, 0xa0), ==, 0x80);
    g_assert_cmphex(pic_isr(s, 0x20), ==, 4);
    g_assert_cmphex(pic_poll(s, 0x20), ==, 0);
    qtest_outb(s, 0xa0, 0x67);
    qtest_outb(s, 0x20, 0x62);
    g_assert_cmphex(pic_poll(s, 0x20), ==, strict ? 0x83 : 0);
    if (strict) {
        qtest_outb(s, 0x20, 0x63);
    }
    g_assert_cmphex(pic_isr(s, 0x20), ==, 0);
    g_assert_cmphex(pic_isr(s, 0xa0), ==, 0);
    qtest_quit(s);
}

/* Intel 8259A initialization is a command sequence, not ROM loading. */
static void test_pic_initialization(gconstpointer opaque)
{
    unsigned mode = GPOINTER_TO_UINT(opaque);
    bool strict = mode & 1;
    bool master = mode & 2;
    unsigned base = master ? 0x20 : 0xa0;
    unsigned elcr = master ? 0x4d0 : 0x4d1;
    QTestState *s = qtest_initf("-M pc,hpet=off,pit=off,"
                               "chipset-controllers=%s -nodefaults",
                               strict ? "on" : "off");
    g_autofree char *path = find_pic(s, master, strict);

    init_pic(s, 0x20, true);
    init_pic(s, 0xa0, false);
    qtest_irq_intercept_out(s, path);
    if (strict) {
        /* An asserted level must survive ICW1, but not assert INT until
         * the vector and ordinary/special-nested mode are programmed. */
        qtest_outb(s, elcr, 1 << 3);
        qtest_set_irq_in(s, path, NULL, 3, 1);
        g_assert_true(qtest_get_irq(s, 0));
    }
    qtest_outb(s, base, 0x11);
    if (!strict) {
        pulse_irq(s, path, 3);
    }
    g_assert_cmpint(qtest_get_irq(s, 0), ==, !strict);
    qtest_outb(s, base + 1, master ? 0x08 : 0x70);
    g_assert_cmpint(qtest_get_irq(s, 0), ==, !strict);
    qtest_outb(s, base + 1, master ? 4 : 2);
    g_assert_cmpint(qtest_get_irq(s, 0), ==, !strict);
    qtest_outb(s, base + 1, 1);
    g_assert_true(qtest_get_irq(s, 0));
    g_assert_cmphex(pic_poll(s, base), ==, 0x83);
    g_assert_cmphex(pic_isr(s, base), ==, 8);
    if (strict) {
        qtest_set_irq_in(s, path, NULL, 3, 0);
    }
    qtest_outb(s, base, 0x63);
    g_assert_false(qtest_get_irq(s, 0));
    qtest_quit(s);
}

static void test_elcr(gconstpointer opaque)
{
    bool master = GPOINTER_TO_INT(opaque);
    unsigned base = master ? 0x20 : 0xa0;
    unsigned port = master ? 0x4d0 : 0x4d1;
    const unsigned irq = 3;
    const unsigned bit = 1 << irq;
    QTestState *s = qtest_init("-M pc,hpet=off,pit=off,"
                              "chipset-controllers=on -nodefaults");
    g_autofree char *path = find_pic(s, master, true);

    init_pic(s, 0x20, true);
    init_pic(s, 0xa0, false);
    qtest_irq_intercept_out(s, path);
    g_assert_cmphex(qtest_inb(s, port), ==, 0);
    qtest_outb(s, port, 0xff);
    g_assert_cmphex(qtest_inb(s, port), ==, master ? 0xf8 : 0xde);
    qtest_outb(s, port, 0);

    /* A deasserted edge request must not survive a switch to level. */
    pulse_irq(s, path, irq);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, bit);
    g_assert_true(qtest_get_irq(s, 0));
    qtest_outb(s, port, bit);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, 0);
    g_assert_false(qtest_get_irq(s, 0));

    /* A level interrupt repeats after EOI until its input is lowered. */
    qtest_set_irq_in(s, path, NULL, irq, 1);
    g_assert_cmphex(pic_poll(s, base), ==, 0x80 | irq);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, bit);
    g_assert_false(qtest_get_irq(s, 0));
    qtest_outb(s, base, 0x20);
    g_assert_true(qtest_get_irq(s, 0));
    qtest_set_irq_in(s, path, NULL, irq, 0);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, 0);
    g_assert_false(qtest_get_irq(s, 0));

    /* An acknowledged edge remains high without a new edge. */
    qtest_outb(s, port, 0);
    qtest_set_irq_in(s, path, NULL, irq, 1);
    g_assert_cmphex(pic_poll(s, base), ==, 0x80 | irq);
    qtest_outb(s, base, 0x20);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, 0);
    g_assert_false(qtest_get_irq(s, 0));
    qtest_outb(s, port, bit);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, bit);
    g_assert_true(qtest_get_irq(s, 0));

    /* Returning to edge mode preserves one request, not repeated IRQs. */
    qtest_outb(s, port, 0);
    g_assert_cmphex(pic_poll(s, base), ==, 0x80 | irq);
    qtest_outb(s, base, 0x20);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, 0);
    g_assert_false(qtest_get_irq(s, 0));
    qtest_set_irq_in(s, path, NULL, irq, 0);
    pulse_irq(s, path, irq);
    g_assert_cmphex(pic_poll(s, base), ==, 0x80 | irq);
    qtest_outb(s, base, 0x20);

    /* ICW1 must not erase an asserted level or override the ELCR. */
    qtest_outb(s, port, bit);
    qtest_set_irq_in(s, path, NULL, irq, 1);
    init_pic_icw1(s, base, master, 0x19);
    g_assert_cmphex(qtest_inb(s, port), ==, bit);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, bit);
    qtest_set_irq_in(s, path, NULL, irq, 0);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, 0);

    /* Local IR0 is always edge-triggered (system IRQ0 or IRQ8). */
    pulse_irq(s, path, 0);
    g_assert_cmphex(pic_irr(s, base) & 1, ==, 1);
    g_assert_cmphex(pic_poll(s, base), ==, 0x80);
    qtest_outb(s, base, 0x20);
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, port), ==, 0);
    qtest_quit(s);
}

static void test_irq_release_while_masked(gconstpointer opaque)
{
    bool master = GPOINTER_TO_INT(opaque);
    unsigned base = master ? 0x20 : 0xa0;
    unsigned elcr = master ? 0x4d0 : 0x4d1;
    const unsigned irq = 3;
    const unsigned bit = 1U << irq;
    QTestState *s = qtest_init("-M pc-i440fx,x-south-bridge=piix3,"
                               "acpi=off,hpet=off,pit=off,"
                               "chipset-controllers=on -nodefaults");
    g_autofree char *path = find_pic(s, master, true);

    init_pic(s, 0x20, true);
    init_pic(s, 0xa0, false);
    qtest_irq_intercept_out(s, path);
    qtest_outb(s, base + 1, 0xff);

    /* A released level-sensitive input must not wake the CPU on unmask. */
    qtest_outb(s, elcr, bit);
    pulse_irq(s, path, irq);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, 0);
    qtest_outb(s, base + 1, 0xff ^ bit);
    g_assert_false(qtest_get_irq(s, 0));
    g_assert_cmphex(pic_poll(s, base), ==, 0);

    /* A held assertion, in contrast, must be delivered after unmasking. */
    qtest_outb(s, base + 1, 0xff);
    qtest_set_irq_in(s, path, NULL, irq, 1);
    g_assert_false(qtest_get_irq(s, 0));
    qtest_outb(s, base + 1, 0xff ^ bit);
    g_assert_true(qtest_get_irq(s, 0));
    g_assert_cmphex(pic_poll(s, base), ==, 0x80 | irq);
    qtest_set_irq_in(s, path, NULL, irq, 0);
    qtest_outb(s, base, 0x20);
    g_assert_false(qtest_get_irq(s, 0));

    /* In edge mode a pulse received while masked must remain pending. */
    qtest_outb(s, elcr, 0);
    qtest_outb(s, base + 1, 0xff);
    pulse_irq(s, path, irq);
    g_assert_cmphex(pic_irr(s, base) & bit, ==, bit);
    g_assert_false(qtest_get_irq(s, 0));
    qtest_outb(s, base + 1, 0xff ^ bit);
    g_assert_true(qtest_get_irq(s, 0));
    g_assert_cmphex(pic_poll(s, base), ==, 0x80 | irq);
    qtest_outb(s, base, 0x20);
    g_assert_false(qtest_get_irq(s, 0));
    g_assert_cmphex(pic_poll(s, base), ==, 0);
    qtest_quit(s);
}

static void test_elcr_compat(void)
{
    QTestState *s = qtest_init("-M pc,hpet=off,pit=off,"
                              "chipset-controllers=off -nodefaults");
    g_autofree char *path = find_pic(s, true, false);

    init_pic_icw1(s, 0x20, true, 0x19);
    /* Legacy combined model continues to honor bank-wide LTIM. */
    pulse_irq(s, path, 0);
    g_assert_cmphex(pic_irr(s, 0x20) & 1, ==, 0);
    qtest_quit(s);
}

typedef struct PICMaskTest {
    bool master;
    bool strict;
    bool rotate;
} PICMaskTest;

static void test_special_mask_eoi(gconstpointer opaque)
{
    const PICMaskTest *test = opaque;
    unsigned base = test->master ? 0x20 : 0xa0;
    unsigned eoi = test->rotate ? 0xa0 : 0x20;
    QTestState *s = qtest_initf("-M pc,hpet=off,pit=off,"
                               "chipset-controllers=%s -nodefaults",
                               test->strict ? "on" : "off");
    g_autofree char *path = find_pic(s, test->master, test->strict);

    init_pic(s, 0x20, true);
    init_pic(s, 0xa0, false);

    /* Service IR3, mask it in SMM, then acknowledge lower-priority IR5. */
    pulse_irq(s, path, 3);
    g_assert_cmphex(pic_poll(s, base), ==, 0x83);
    qtest_outb(s, base, OCW3_SMM_ON);
    qtest_outb(s, base + 1, 1 << 3);
    pulse_irq(s, path, 5);
    g_assert_cmphex(pic_poll(s, base), ==, 0x85);
    g_assert_cmphex(pic_isr(s, base), ==, 0x28);

    qtest_outb(s, base, eoi);
    g_assert_cmphex(pic_isr(s, base), ==, test->strict ? 0x08 : 0x20);

    if (test->strict) {
        /* No eligible ISR bit: EOI must neither clear nor rotate it. */
        qtest_outb(s, base, eoi);
        g_assert_cmphex(pic_isr(s, base), ==, 0x08);
    }

    /* Specific EOIs may clear a masked in-service bit. */
    qtest_outb(s, base, 0x63);
    qtest_outb(s, base, 0x65);
    g_assert_cmphex(pic_isr(s, base), ==, 0);

    /* Only rotating EOI of IR5 promotes IR6 above IR4. */
    qtest_outb(s, base + 1, 0);
    pulse_irq(s, path, 4);
    pulse_irq(s, path, 6);
    g_assert_cmphex(pic_poll(s, base), ==,
                    test->strict && test->rotate ? 0x86 : 0x84);

    /* Normal mode must still clear a masked ISR bit by non-specific EOI. */
    init_pic(s, base, test->master);
    qtest_outb(s, base, OCW3_SMM_OFF);
    pulse_irq(s, path, 3);
    g_assert_cmphex(pic_poll(s, base), ==, 0x83);
    qtest_outb(s, base + 1, 1 << 3);
    qtest_outb(s, base, 0x20);
    g_assert_cmphex(pic_isr(s, base), ==, 0);
    qtest_quit(s);
}

static void test_piix3_aliases(gconstpointer opaque)
{
    bool enabled = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc,hpet=off,pit=off,"
                               "chipset-controllers=%s -nodefaults",
                               enabled ? "on" : "off");

    init_pic(s, 0x20, true);
    init_pic(s, 0xa0, false);
    for (unsigned int base = 0x20; base <= 0xa0; base += 0x80) {
        for (unsigned int offset = 4; offset < 32; offset += 4) {
            qtest_outb(s, base + 1, 0x5a);
            if (enabled) {
                g_assert_cmphex(qtest_inb(s, base + offset + 1), ==, 0x5a);
                qtest_outb(s, base + offset + 1, 0xa5);
                g_assert_cmphex(qtest_inb(s, base + 1), ==, 0xa5);
            } else {
                g_assert_cmphex(qtest_inb(s, base + offset + 1), ==, 0xff);
            }
        }
    }
    if (enabled) {
        g_autofree char *path = find_pic(s, true, true);

        qtest_outb(s, 0x21, 0);
        pulse_irq(s, path, 3);
        g_assert_cmphex(pic_poll(s, 0x3c), ==, 0x83);
        g_assert_cmphex(pic_isr(s, 0x20), ==, 8);
        qtest_outb(s, 0x24, 0x20);
        g_assert_cmphex(pic_isr(s, 0x3c), ==, 0);
    }
    /* A1-set holes must not write the PIC mask or command register. */
    qtest_outb(s, 0x21, 0x5a);
    qtest_outb(s, 0x23, 0xa5);
    qtest_outb(s, 0x3f, 0xa5);
    g_assert_cmphex(qtest_inb(s, 0x21), ==, 0x5a);
    qtest_system_reset(s);
    if (enabled) {
        g_assert_cmphex(qtest_inb(s, 0x3d), ==, qtest_inb(s, 0x21));
        g_assert_cmphex(qtest_inb(s, 0xbd), ==, qtest_inb(s, 0xa1));
    }
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    static const PICMaskTest cases[] = {
        { true, true, false },
        { true, true, true },
        { false, true, false },
        { false, true, true },
        { true, false, false },
        { true, false, true },
    };
    static const char *const names[] = {
        "/i8259/master/smm-eoi",
        "/i8259/master/smm-rotate",
        "/i8259/slave/smm-eoi",
        "/i8259/slave/smm-rotate",
        "/i8259/compat/smm-eoi",
        "/i8259/compat/smm-rotate",
    };

    g_test_init(&argc, &argv, NULL);
    for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
        qtest_add_data_func(names[i], &cases[i], test_special_mask_eoi);
    }
    qtest_add_data_func("/i8259/init/master", GUINT_TO_POINTER(3),
                        test_pic_initialization);
    qtest_add_data_func("/i8259/init/slave", GUINT_TO_POINTER(1),
                        test_pic_initialization);
    qtest_add_data_func("/i8259/init/compat-master", GUINT_TO_POINTER(2),
                        test_pic_initialization);
    qtest_add_data_func("/i8259/init/compat-slave", GUINT_TO_POINTER(0),
                        test_pic_initialization);
    qtest_add_data_func("/i8259/master/elcr", GINT_TO_POINTER(1), test_elcr);
    qtest_add_data_func("/i8259/slave/elcr", GINT_TO_POINTER(0), test_elcr);
    qtest_add_data_func("/i8259/master/masked-release", GINT_TO_POINTER(1),
                        test_irq_release_while_masked);
    qtest_add_data_func("/i8259/slave/masked-release", GINT_TO_POINTER(0),
                        test_irq_release_while_masked);
    qtest_add_func("/i8259/compat/elcr", test_elcr_compat);
    qtest_add_data_func("/i8259/piix3/aliases", GINT_TO_POINTER(1),
                        test_piix3_aliases);
    qtest_add_data_func("/i8259/compat/no-aliases", GINT_TO_POINTER(0),
                        test_piix3_aliases);
    qtest_add_data_func("/i8259/cascade-poll/strict", GINT_TO_POINTER(1),
                        test_cascade_poll);
    qtest_add_data_func("/i8259/cascade-poll/compat", GINT_TO_POINTER(0),
                        test_cascade_poll);
    qtest_add_data_func("/i8259/sfnm/strict", GINT_TO_POINTER(1),
                        test_sfnm_cascade_priority);
    qtest_add_data_func("/i8259/sfnm/compat", GINT_TO_POINTER(0),
                        test_sfnm_cascade_priority);
    return g_test_run();
}
