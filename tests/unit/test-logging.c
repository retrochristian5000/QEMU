/*
 * logging unit-tests
 *
 * Copyright (C) 2016 Linaro Ltd.
 *
 *  Author: Alex Bennée <alex.bennee@linaro.org>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include <glib/gstdio.h>

#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/thread.h"
#include "qemu/units.h"

static void test_parse_range(void)
{
    Error *err = NULL;

    qemu_set_dfilter_ranges("0x1000+0x100", &error_abort);

    g_assert_false(qemu_log_in_addr_range(0xfff));
    g_assert(qemu_log_in_addr_range(0x1000));
    g_assert(qemu_log_in_addr_range(0x1001));
    g_assert(qemu_log_in_addr_range(0x10ff));
    g_assert_false(qemu_log_in_addr_range(0x1100));

    qemu_set_dfilter_ranges("0x1000-0x100", &error_abort);

    g_assert_false(qemu_log_in_addr_range(0x1001));
    g_assert(qemu_log_in_addr_range(0x1000));
    g_assert(qemu_log_in_addr_range(0x0f01));
    g_assert_false(qemu_log_in_addr_range(0x0f00));

    qemu_set_dfilter_ranges("0x1000..0x1100", &error_abort);

    g_assert_false(qemu_log_in_addr_range(0xfff));
    g_assert(qemu_log_in_addr_range(0x1000));
    g_assert(qemu_log_in_addr_range(0x1100));
    g_assert_false(qemu_log_in_addr_range(0x1101));

    qemu_set_dfilter_ranges("0x1000..0x1000", &error_abort);

    g_assert_false(qemu_log_in_addr_range(0xfff));
    g_assert(qemu_log_in_addr_range(0x1000));
    g_assert_false(qemu_log_in_addr_range(0x1001));

    qemu_set_dfilter_ranges("0x1000+0x100,0x2100-0x100,0x3000..0x3100",
                            &error_abort);
    g_assert(qemu_log_in_addr_range(0x1050));
    g_assert(qemu_log_in_addr_range(0x2050));
    g_assert(qemu_log_in_addr_range(0x3050));

    qemu_set_dfilter_ranges("0xffffffffffffffff-1", &error_abort);
    g_assert(qemu_log_in_addr_range(UINT64_MAX));
    g_assert_false(qemu_log_in_addr_range(UINT64_MAX - 1));

    qemu_set_dfilter_ranges("0..0xffffffffffffffff", &error_abort);
    g_assert(qemu_log_in_addr_range(0));
    g_assert(qemu_log_in_addr_range(UINT64_MAX));

    qemu_set_dfilter_ranges("2..1", &err);
    error_free_or_abort(&err);

    qemu_set_dfilter_ranges("0x1000+onehundred", &err);
    error_free_or_abort(&err);

    qemu_set_dfilter_ranges("0x1000+0", &err);
    error_free_or_abort(&err);
}

static void set_log_path_tmp(char const *dir, char const *tpl, Error **errp)
{
    gchar *file_path = g_build_filename(dir, tpl, NULL);

    qemu_set_log_filename(file_path, errp);
    g_free(file_path);
}

static void test_parse_path(gconstpointer data)
{
    gchar const *tmp_path = data;
    Error *err = NULL;

    set_log_path_tmp(tmp_path, "qemu.log", &error_abort);
    set_log_path_tmp(tmp_path, "qemu-%d.log", &error_abort);
    set_log_path_tmp(tmp_path, "qemu.log.%d", &error_abort);

    set_log_path_tmp(tmp_path, "qemu-%d%d.log", &err);
    error_free_or_abort(&err);
}

static void test_logfile_write(gconstpointer data)
{
    FILE *logfile0, *logfile1;
    gchar const *dir = data;
    g_autofree gchar *file_path0 = NULL;
    g_autofree gchar *file_path1 = NULL;

    /*
     * Before starting test, set log flags, to ensure the file gets
     * opened below with the call to qemu_set_log_filename().
     * In cases where a logging backend other than log is used,
     * this is needed.
     */
    qemu_set_log(CPU_LOG_TB_OUT_ASM, &error_abort);
    file_path0 = g_build_filename(dir, "qemu_test_log_write0.log", NULL);
    file_path1 = g_build_filename(dir, "qemu_test_log_write1.log", NULL);

    /*
     * Test that even if an open file handle is changed,
     * our handle remains valid due to RCU.
     */
    qemu_set_log_filename(file_path0, &error_abort);
    logfile0 = qemu_log_trylock();
    g_assert(logfile0);
    fprintf(logfile0, "%s 1st write to file\n", __func__);
    fflush(logfile0);

    /* Change the logfile and ensure that the handle is still valid. */
    qemu_set_log_filename(file_path1, &error_abort);
    logfile1 = qemu_log_trylock();
    g_assert(logfile1);
    g_assert(logfile0 != logfile1);
    fprintf(logfile0, "%s 2nd write to file\n", __func__);
    fflush(logfile0);
    qemu_log_unlock(logfile0);
    qemu_log_unlock(logfile1);
}

static void test_logfile_lock(gconstpointer data)
{
    FILE *logfile;
    gchar const *dir = data;
    g_autofree gchar *file_path = NULL;

    file_path = g_build_filename(dir, "qemu_test_logfile_lock0.log", NULL);

    /*
     * Test the use of the logfile lock, such
     * that even if an open file handle is closed,
     * our handle remains valid for use due to RCU.
     */
    qemu_set_log_filename(file_path, &error_abort);
    logfile = qemu_log_trylock();
    g_assert(logfile);
    fprintf(logfile, "%s 1st write to file\n", __func__);
    fflush(logfile);

    /*
     * Initiate a close file and make sure our handle remains
     * valid since we still have the logfile lock.
     */
    qemu_set_log_filename_flags(NULL, 0, &error_abort);
    fprintf(logfile, "%s 2nd write to file\n", __func__);
    fflush(logfile);
    qemu_log_unlock(logfile);
}

static void test_logfile_buffered(gconstpointer data)
{
    const char *dir = data;
    g_autofree char *path = g_build_filename(dir, "qemu_buffered.log", NULL);
    g_autofree char *contents = NULL;
    GString *expected = g_string_new(NULL);
    const unsigned int flags = CPU_LOG_EXEC | LOG_BUFFERED;

    g_assert_cmpint(qemu_str_to_log_mask("exec,buffered"), ==, flags);
    g_assert_false(qemu_str_to_log_mask("all") & LOG_BUFFERED);

    qemu_set_log_filename_flags(path, flags, &error_abort);
    for (unsigned int i = 0; i < 8192; i++) {
        qemu_log("record %u\n", i);
        g_string_append_printf(expected, "record %u\n", i);
    }

    /* Reconfiguration flushes the shared file, including its final tail. */
    qemu_set_log_filename_flags(NULL, 0, &error_abort);
    drain_call_rcu();
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, expected->str);
    g_string_free(expected, TRUE);
}

static void test_logfile_immediate(gconstpointer data)
{
    const char *dir = data;
    g_autofree char *path = g_build_filename(dir, "qemu_immediate.log", NULL);
    g_autofree char *contents = NULL;

    qemu_set_log_filename_flags(path, CPU_LOG_EXEC, &error_abort);
    qemu_log("immediate record\n");
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "immediate record\n");
    qemu_set_log_filename_flags(NULL, 0, &error_abort);
    drain_call_rcu();
}

static void emit_emulation_warning(void)
{
    qemu_log_warn_once(LOG_UNIMP, "test emulation warning\n");
}

static void test_logfile_warnings(gconstpointer data)
{
    const char *dir = data;
    g_autofree char *path = g_build_filename(dir, "qemu_warnings.log", NULL);
    g_autofree char *detail = g_build_filename(dir, "qemu_detailed.log", NULL);
    g_autofree char *contents = NULL;
    g_autofree char *detailed = NULL;

    g_assert_cmpint(qemu_str_to_log_mask("warnings"), ==, LOG_WARNINGS);
    g_assert_cmpint(qemu_str_to_log_mask("warnings,unimp"), ==,
                    LOG_WARNINGS | LOG_UNIMP);

    qemu_set_log_filename_flags(path, LOG_WARNINGS, &error_abort);
    emit_emulation_warning();
    emit_emulation_warning();
    qemu_set_log_filename_flags(detail, LOG_UNIMP, &error_abort);
    emit_emulation_warning();
    emit_emulation_warning();
    qemu_set_log_filename_flags(NULL, 0, &error_abort);
    drain_call_rcu();

    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "warning: test emulation warning\n");
    g_assert_true(g_file_get_contents(detail, &detailed, NULL, NULL));
    g_assert_cmpstr(detailed, ==,
                    "test emulation warning\ntest emulation warning\n");
}

/* Remove a directory and all its entries (non-recursive). */
static void rmdir_full(gchar const *root)
{
    GDir *root_gdir = g_dir_open(root, 0, NULL);
    gchar const *entry_name;

    g_assert_nonnull(root_gdir);
    while ((entry_name = g_dir_read_name(root_gdir)) != NULL) {
        gchar *entry_path = g_build_filename(root, entry_name, NULL);
        g_assert(g_remove(entry_path) == 0);
        g_free(entry_path);
    }
    g_dir_close(root_gdir);
    g_assert(g_rmdir(root) == 0);
}

static void *log_rotation_worker(void *opaque)
{
    const char *dir = opaque;
    g_autofree char *first = NULL;
    g_autofree char *collision = NULL;
    g_autofree char *next = NULL;
    g_autofree char *contents = NULL;
    GDir *entries;
    const char *name;
    FILE *file = qemu_log_trylock();
    char marker[32];

    g_assert_nonnull(file);
    entries = g_dir_open(dir, 0, NULL);
    g_assert_nonnull(entries);
    name = g_dir_read_name(entries);
    g_assert_nonnull(name);
    g_assert_true(g_str_has_suffix(name, ".000000"));
    first = g_build_filename(dir, name, NULL);
    g_assert_null(g_dir_read_name(entries));
    g_dir_close(entries);

    collision = g_strdup(first);
    collision[strlen(collision) - 1] = '1';
    next = g_strdup(first);
    next[strlen(next) - 1] = '2';
    g_assert_true(g_file_set_contents(collision, "keep me", -1, NULL));

    /* Sparse seek crosses the threshold without formatting 64 MiB of logs. */
    g_assert_cmpint(fseek(file, 64 * MiB, SEEK_SET), ==, 0);
    fprintf(file, "old segment\n");
    qemu_log_unlock(file);

    for (unsigned int i = 0; i < 1024; i++) {
        qemu_log("record %u\n", i);
    }

    file = fopen(first, "r");
    g_assert_nonnull(file);
    g_assert_cmpint(fseek(file, 64 * MiB, SEEK_SET), ==, 0);
    g_assert_nonnull(fgets(marker, sizeof(marker), file));
    g_assert_cmpstr(marker, ==, "old segment\n");
    fclose(file);
    g_assert_true(g_file_get_contents(collision, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "keep me");

    /* The worker's thread-exit notifier closes the new segment. */
    g_assert_true(g_file_test(next, G_FILE_TEST_IS_REGULAR));
    return NULL;
}

static void test_logfile_rotation(gconstpointer data)
{
    const char *dir = data;

    if (g_test_subprocess()) {
        g_autofree char *path = g_build_filename(dir, "qemu-%d.log", NULL);
        QemuThread thread;
        Error *err = NULL;
        GDir *entries;
        const char *name;
        unsigned int segments = 0;

        g_assert_false(qemu_str_to_log_mask("all") & LOG_ROTATE);
        g_assert_false(qemu_set_log_filename_flags(path,
                        CPU_LOG_EXEC | LOG_ROTATE, &err));
        g_assert_nonnull(err);
        error_free(err);
        qemu_set_log_filename_flags(path, CPU_LOG_EXEC | LOG_PER_THREAD |
                                    LOG_BUFFERED | LOG_ROTATE, &error_abort);
        qemu_thread_create(&thread, "log-rotation", log_rotation_worker,
                           (void *)dir, QEMU_THREAD_JOINABLE);
        qemu_thread_join(&thread);

        entries = g_dir_open(dir, 0, NULL);
        g_assert_nonnull(entries);
        while ((name = g_dir_read_name(entries)) != NULL) {
            segments++;
            if (g_str_has_suffix(name, ".000002")) {
                g_autofree char *last = g_build_filename(dir, name, NULL);
                g_autofree char *contents = NULL;

                g_assert_true(g_file_get_contents(last, &contents, NULL,
                                                  NULL));
                g_assert_cmpstr(contents, ==, "record 1023\n");
            }
        }
        g_dir_close(entries);
        g_assert_cmpuint(segments, ==, 3);
        rmdir_full(dir);
        /* tid is immutable; isolate it from the other logging tests. */
        exit(0);
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
}

int main(int argc, char **argv)
{
    g_autofree gchar *tmp_path = g_dir_make_tmp("qemu-test-logging.XXXXXX", NULL);
    int rc;

    g_test_init(&argc, &argv, NULL);
    g_assert_nonnull(tmp_path);

    g_test_add_func("/logging/parse_range", test_parse_range);
    g_test_add_data_func("/logging/parse_path", tmp_path, test_parse_path);
    g_test_add_data_func("/logging/logfile_write_path",
                         tmp_path, test_logfile_write);
    g_test_add_data_func("/logging/logfile_lock_path",
                         tmp_path, test_logfile_lock);
    g_test_add_data_func("/logging/logfile_buffered",
                         tmp_path, test_logfile_buffered);
    g_test_add_data_func("/logging/logfile_immediate",
                         tmp_path, test_logfile_immediate);
    g_test_add_data_func("/logging/logfile_warnings",
                         tmp_path, test_logfile_warnings);
    g_test_add_data_func("/logging/logfile_rotation",
                         tmp_path, test_logfile_rotation);

    rc = g_test_run();
    qemu_set_log_filename_flags(NULL, 0, &error_abort);
    drain_call_rcu();

    rmdir_full(tmp_path);
    return rc;
}
