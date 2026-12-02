/*
 * Verify SST flash read-array restoration across software and machine reset.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "libqtest.h"

typedef struct SSTGeometry {
    const char *chip;
    unsigned int capacity;
    uint8_t id;
} SSTGeometry;

static const SSTGeometry models[] = {
    { "sst39sf010a", 128 * KiB, 0xb5 },
    { "sst39sf020a", 256 * KiB, 0xb6 },
    { "sst39sf040", 512 * KiB, 0xb7 },
};

static void unlock(QTestState *qts, uint64_t base, uint8_t command)
{
    qtest_writeb(qts, base + 0x5555, 0xaa);
    qtest_writeb(qts, base + 0x2aaa, 0x55);
    qtest_writeb(qts, base + 0x5555, command);
}

static void check_reset_vector(QTestState *qts)
{
    /* The high reset vector and legacy alias must expose the same bytes. */
    g_assert_cmphex(qtest_readl(qts, 0xfffffff0), ==, 0x78563412);
    g_assert_cmphex(qtest_readl(qts, 0xffff0), ==, 0x78563412);
}

static void test_reset(const void *opaque)
{
    const SSTGeometry *g = opaque;
    unsigned int image_size = MIN(g->capacity, 256 * KiB);
    uint64_t base = 0x100000000ULL - g->capacity;
    uint64_t cell = base + g->capacity - image_size + 0x1000;
    g_autofree uint8_t *image = g_malloc(image_size);
    g_autofree char *path = NULL;
    g_autofree char *quoted = NULL;
    GError *err = NULL;
    QTestState *qts;
    int fd = g_file_open_tmp("sst39sf-reset-XXXXXX", &path, &err);

    g_assert_no_error(err);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    memset(image, 0xff, image_size);
    memcpy(image + image_size - 16, "\x12\x34\x56\x78", 4);
    g_assert_true(g_file_set_contents(path, (char *)image, image_size, &err));
    g_assert_no_error(err);
    quoted = g_shell_quote(path);
    qts = qtest_initf("-M pc,rom-chip=%s -nodefaults -bios %s",
                      g->chip, quoted);

    check_reset_vector(qts);

    /* Invalid unlock cycles must not exit product identification. */
    unlock(qts, base, 0x90);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xbf);
    g_assert_cmphex(qtest_readb(qts, base + 1), ==, g->id);
    qtest_writeb(qts, base + 0x5555, 0xaa);
    qtest_writeb(qts, base + 0x2aaa, 0x00);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xbf);

    qtest_writeb(qts, base, 0xf0);
    check_reset_vector(qts);
    unlock(qts, base, 0x90);
    unlock(qts, base, 0xf0);
    check_reset_vector(qts);

    unlock(qts, base, 0x90);
    qtest_system_reset(qts);
    check_reset_vector(qts);

    /* A partial unlock must not survive the machine reset. */
    qtest_writeb(qts, base + 0x5555, 0xaa);
    qtest_system_reset(qts);
    qtest_writeb(qts, base + 0x2aaa, 0x55);
    qtest_writeb(qts, base + 0x5555, 0x90);
    check_reset_vector(qts);

    /* F0 is a data byte after PROGRAM, not a reset command. */
    unlock(qts, base, 0xa0);
    qtest_writeb(qts, cell, 0xf0);
    qtest_writeb(qts, base, 0xf0);  /* Ignored while busy. */
    uint8_t status0 = qtest_readb(qts, cell);
    uint8_t status1 = qtest_readb(qts, cell);
    g_assert_cmphex((status0 ^ status1) & 0x40, ==, 0x40);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readb(qts, cell), ==, 0xf0);
    check_reset_vector(qts);

    /* Machine reset cancels polling, not the committed program data. */
    unlock(qts, base, 0xa0);
    qtest_writeb(qts, cell, 0xe0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readb(qts, cell), ==, 0xe0);
    check_reset_vector(qts);
    qtest_clock_step(qts, 100000);
    check_reset_vector(qts);

    /* Erase a synthetic data sector; never touch the reset-vector sector. */
    unlock(qts, base, 0x80);
    qtest_writeb(qts, base + 0x5555, 0xaa);
    qtest_writeb(qts, base + 0x2aaa, 0x55);
    qtest_writeb(qts, cell, 0x30);
    qtest_writeb(qts, base, 0xf0);
    status0 = qtest_readb(qts, cell);
    status1 = qtest_readb(qts, cell);
    g_assert_cmphex((status0 ^ status1) & 0x40, ==, 0x40);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readb(qts, cell), ==, 0xff);
    check_reset_vector(qts);
    qtest_clock_step(qts, 100000000);
    check_reset_vector(qts);

    qtest_quit(qts);
    unlink(path);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("pc")) {
        for (unsigned int i = 0; i < G_N_ELEMENTS(models); i++) {
            g_autofree char *name = g_strdup_printf("sst39sf/%s/reset",
                                                     models[i].chip);
            qtest_add_data_func(name, &models[i], test_reset);
        }
    }
    return g_test_run();
}
