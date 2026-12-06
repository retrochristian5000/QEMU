/*
 * Legacy printer SPP byte capture.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define LPT_DATA 0x378
#define LPT_STATUS 0x379
#define LPT_CONTROL 0x37a

static void test_printer_capture(void)
{
    g_autofree char *dir = g_dir_make_tmp("qemu-printer-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *contents = NULL;
    gsize length = 0;
    const uint8_t expected[] = { 'A', 0, 0x1b, 0x0c, 0xff };
    QTestState *s;

    g_assert_nonnull(dir);
    path = g_build_filename(dir, "job.prn", NULL);
    s = qtest_initf("-M pc -nodefaults -parallel none "
                    "-chardev file,id=job,path=%s "
                    "-device isa-printer,index=0,chardev=job", path);

    for (size_t i = 0; i < sizeof(expected); i++) {
        qtest_outb(s, LPT_CONTROL, 0x0c);
        qtest_outb(s, LPT_DATA, expected[i]);
        qtest_outb(s, LPT_CONTROL, 0x0d);
        qtest_outb(s, LPT_CONTROL, 0x0d); /* no second strobe edge */
        qtest_outb(s, LPT_CONTROL, 0x0c);
        qtest_inb(s, LPT_STATUS);
        qtest_inb(s, LPT_STATUS);
        g_assert_cmphex(qtest_inb(s, LPT_STATUS) & 0xf8, ==, 0xd8);
    }
    qtest_quit(s);
    g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
    g_assert_cmpuint(length, ==, sizeof(expected));
    g_assert_cmpmem(contents, length, expected, sizeof(expected));
    g_assert_cmpint(unlink(path), ==, 0);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/isa-printer/capture", test_printer_capture);
    return g_test_run();
}
