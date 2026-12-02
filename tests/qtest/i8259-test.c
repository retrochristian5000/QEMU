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
    QDict *reply = qtest_qmp_assert_success_ref(s,
        "{'execute':'qom-list','arguments':{'path':'/machine/unattached'}}");
    QList *children = qdict_get_qlist(reply, "return");
    const QListEntry *entry;
    char *found = NULL;

    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));
        const char *type = qdict_get_str(child, "type");

        if (!strcmp(type, strict ? "child<i8259a>" :
                                   "child<isa-i8259>")) {
            g_autofree char *path = g_strdup_printf(
                "/machine/unattached/%s", qdict_get_str(child, "name"));
            QDict *prop = qtest_qmp_assert_success_ref(s,
                "{'execute':'qom-get','arguments':"
                "{'path':%s,'property':'master'}}", path);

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

static void init_pic(QTestState *s, unsigned base, bool master)
{
    qtest_outb(s, base, 0x11);
    qtest_outb(s, base + 1, master ? 0x20 : 0x28);
    qtest_outb(s, base + 1, master ? 4 : 2);
    qtest_outb(s, base + 1, 1);
    qtest_outb(s, base + 1, 0);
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
    return g_test_run();
}
