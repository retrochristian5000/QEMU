/*
 * QMP protocol test cases
 *
 * Copyright (c) 2017-2018 Red Hat Inc.
 *
 * Authors:
 *  Markus Armbruster <armbru@redhat.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "qemu/sockets.h"
#include "libqtest.h"
#include "qapi/error.h"
#include "qapi/qapi-visit-control.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include "qapi/qobject-input-visitor.h"
#include "qobject/qstring.h"

const char common_args[] = "-nodefaults -machine none";

static void test_version(QObject *version)
{
    Visitor *v;
    VersionInfo *vinfo;

    g_assert(version);
    v = qobject_input_visitor_new(version);
    visit_type_VersionInfo(v, "version", &vinfo, &error_abort);
    qapi_free_VersionInfo(vinfo);
    visit_free(v);
}

static void assert_recovered(QTestState *qts)
{
    QDict *resp;

    resp = qtest_qmp(qts, "{ 'execute': 'no-such-cmd' }");
    qmp_expect_error_and_unref(resp, "CommandNotFound");
}

static void test_malformed(QTestState *qts)
{
    QDict *resp;

    /* syntax error */
    qtest_qmp_send_raw(qts, "{]\n");
    resp = qtest_qmp_receive_dict(qts);
    qmp_expect_error_and_unref(resp, "GenericError");
    assert_recovered(qts);

    /* lexical error: impossible byte outside string */
    qtest_qmp_send_raw(qts, "{\xFF");
    resp = qtest_qmp_receive_dict(qts);
    qmp_expect_error_and_unref(resp, "GenericError");
    assert_recovered(qts);

    /* lexical error: funny control character outside string */
    qtest_qmp_send_raw(qts, "{\x01");
    resp = qtest_qmp_receive_dict(qts);
    qmp_expect_error_and_unref(resp, "GenericError");
    assert_recovered(qts);

    /* lexical error: impossible byte in string */
    qtest_qmp_send_raw(qts, "{'bad \xFF");
    resp = qtest_qmp_receive_dict(qts);
    qmp_expect_error_and_unref(resp, "GenericError");
    assert_recovered(qts);

    /* lexical error: control character in string */
    qtest_qmp_send_raw(qts, "{'execute': 'nonexistent', 'id':'\n");
    resp = qtest_qmp_receive_dict(qts);
    qmp_expect_error_and_unref(resp, "GenericError");
    assert_recovered(qts);

    /* lexical error: interpolation */
    qtest_qmp_send_raw(qts, "%%p");
    resp = qtest_qmp_receive_dict(qts);
    qmp_expect_error_and_unref(resp, "GenericError");
    assert_recovered(qts);

    /* Not even a dictionary */
    resp = qtest_qmp(qts, "null");
    qmp_expect_error_and_unref(resp, "GenericError");

    /* No "execute" key */
    resp = qtest_qmp(qts, "{}");
    qmp_expect_error_and_unref(resp, "GenericError");

    /* "execute" isn't a string */
    resp = qtest_qmp(qts, "{ 'execute': true }");
    qmp_expect_error_and_unref(resp, "GenericError");

    /* "arguments" isn't a dictionary */
    resp = qtest_qmp(qts, "{ 'execute': 'no-such-cmd', 'arguments': [] }");
    qmp_expect_error_and_unref(resp, "GenericError");

    /* extra key */
    resp = qtest_qmp(qts, "{ 'execute': 'no-such-cmd', 'extra': true }");
    qmp_expect_error_and_unref(resp, "GenericError");
}

static void test_qmp_protocol(void)
{
    QDict *resp, *q, *ret;
    QList *capabilities;
    QTestState *qts;

    qts = qtest_init_without_qmp_handshake(common_args);

    /* Test greeting */
    resp = qtest_qmp_receive_dict(qts);
    q = qdict_get_qdict(resp, "QMP");
    g_assert(q);
    test_version(qdict_get(q, "version"));
    capabilities = qdict_get_qlist(q, "capabilities");
    g_assert(capabilities);
    qobject_unref(resp);

    /* Test valid command before handshake */
    resp = qtest_qmp(qts, "{ 'execute': 'query-version' }");
    qmp_expect_error_and_unref(resp, "CommandNotFound");

    /* Test malformed commands before handshake */
    test_malformed(qts);

    /* Test handshake */
    resp = qtest_qmp(qts, "{ 'execute': 'qmp_capabilities' }");
    ret = qdict_get_qdict(resp, "return");
    g_assert(ret && !qdict_size(ret));
    qobject_unref(resp);

    /* Test repeated handshake */
    resp = qtest_qmp(qts, "{ 'execute': 'qmp_capabilities' }");
    qmp_expect_error_and_unref(resp, "CommandNotFound");

    /* Test valid command */
    resp = qtest_qmp(qts, "{ 'execute': 'query-version' }");
    test_version(qdict_get(resp, "return"));
    qobject_unref(resp);

    /* Test malformed commands */
    test_malformed(qts);

    /* Test 'id' */
    resp = qtest_qmp(qts, "{ 'execute': 'query-name', 'id': 'cookie#1' }");
    ret = qdict_get_qdict(resp, "return");
    g_assert(ret);
    g_assert_cmpstr(qdict_get_try_str(resp, "id"), ==, "cookie#1");
    qobject_unref(resp);

    /* Test command failure with 'id' */
    resp = qtest_qmp(qts, "{ 'execute': 'human-monitor-command', 'id': 2 }");
    g_assert_cmpint(qdict_get_int(resp, "id"), ==, 2);
    qmp_expect_error_and_unref(resp, "GenericError");

    qtest_quit(qts);
}

#ifndef _WIN32

/* Out-of-band tests */

char *tmpdir;
char *fifo_name;

static void setup_blocking_cmd(void)
{
    GError *err = NULL;
    tmpdir = g_dir_make_tmp("qmp-test-XXXXXX", &err);
    g_assert_no_error(err);

    fifo_name = g_strdup_printf("%s/fifo", tmpdir);
    if (mkfifo(fifo_name, 0666)) {
        g_error("mkfifo: %s", strerror(errno));
    }
}

static void cleanup_blocking_cmd(void)
{
    unlink(fifo_name);
    rmdir(tmpdir);
    g_free(tmpdir);
}

static void send_cmd_that_blocks(QTestState *s, const char *id)
{
    qtest_qmp_send(s, "{ 'execute': 'blockdev-add',  'id': %s,"
                   " 'arguments': {"
                   " 'driver': 'blkdebug', 'node-name': %s,"
                   " 'config': %s,"
                   " 'image': { 'driver': 'null-co', 'read-zeroes': true } } }",
                   id, id, fifo_name);
}

static void unblock_blocked_cmd(void)
{
    int fd = open(fifo_name, O_WRONLY);
    g_assert(fd >= 0);
    close(fd);
}

static void send_oob_cmd_that_fails(QTestState *s, const char *id)
{
    qtest_qmp_send(s, "{ 'exec-oob': 'migrate-pause', 'id': %s }", id);
}

static void recv_cmd_id(QTestState *s, const char *id)
{
    QDict *resp = qtest_qmp_receive_dict(s);

    g_assert_cmpstr(qdict_get_try_str(resp, "id"), ==, id);
    qobject_unref(resp);
}

static void test_qmp_oob(void)
{
    QTestState *qts;
    QDict *resp, *q;
    const QListEntry *entry;
    QList *capabilities;
    QString *qstr;

    qts = qtest_init_without_qmp_handshake(common_args);

    /* Check the greeting message. */
    resp = qtest_qmp_receive_dict(qts);
    q = qdict_get_qdict(resp, "QMP");
    g_assert(q);
    capabilities = qdict_get_qlist(q, "capabilities");
    g_assert(capabilities && !qlist_empty(capabilities));
    entry = qlist_first(capabilities);
    g_assert(entry);
    qstr = qobject_to(QString, entry->value);
    g_assert(qstr);
    g_assert_cmpstr(qstring_get_str(qstr), ==, "oob");
    qobject_unref(resp);

    /* Try a fake capability, it should fail. */
    resp = qtest_qmp(qts,
                     "{ 'execute': 'qmp_capabilities', "
                     "  'arguments': { 'enable': [ 'cap-does-not-exist' ] } }");
    g_assert(qdict_haskey(resp, "error"));
    qobject_unref(resp);

    /* Now, enable OOB in current QMP session, it should succeed. */
    resp = qtest_qmp(qts,
                     "{ 'execute': 'qmp_capabilities', "
                     "  'arguments': { 'enable': [ 'oob' ] } }");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /*
     * Try any command that does not support OOB but with OOB flag. We
     * should get failure.
     */
    resp = qtest_qmp(qts, "{ 'exec-oob': 'query-cpus-fast' }");
    g_assert(qdict_haskey(resp, "error"));
    qobject_unref(resp);

    /* OOB command overtakes slow in-band command */
    setup_blocking_cmd();
    send_cmd_that_blocks(qts, "ib-blocks-1");
    qtest_qmp_send(qts, "{ 'execute': 'query-name', 'id': 'ib-quick-1' }");
    send_oob_cmd_that_fails(qts, "oob-1");
    recv_cmd_id(qts, "oob-1");
    unblock_blocked_cmd();
    recv_cmd_id(qts, "ib-blocks-1");
    recv_cmd_id(qts, "ib-quick-1");

    /* Even malformed in-band command fails in-band */
    send_cmd_that_blocks(qts, "blocks-2");
    qtest_qmp_send(qts, "{ 'id': 'err-2' }");
    unblock_blocked_cmd();
    recv_cmd_id(qts, "blocks-2");
    recv_cmd_id(qts, "err-2");
    cleanup_blocking_cmd();

    qtest_quit(qts);
}

#endif /* _WIN32 */

/* Preconfig tests */

static void test_qmp_preconfig(void)
{
    QDict *rsp, *ret;
    QTestState *qs = qtest_initf("%s --preconfig", common_args);

    /* preconfig state */
    /* enabled commands, no error expected  */
    g_assert(!qmp_rsp_is_err(qtest_qmp(qs, "{ 'execute': 'query-commands' }")));

    /* forbidden commands, expected error */
    g_assert(qmp_rsp_is_err(qtest_qmp(qs, "{ 'execute': 'query-cpus-fast' }")));

    /* check that query-status returns preconfig state */
    rsp = qtest_qmp(qs, "{ 'execute': 'query-status' }");
    ret = qdict_get_qdict(rsp, "return");
    g_assert(ret);
    g_assert_cmpstr(qdict_get_try_str(ret, "status"), ==, "prelaunch");
    qobject_unref(rsp);

    /* exit preconfig state */
    g_assert(!qmp_rsp_is_err(qtest_qmp(qs, "{ 'execute': 'x-exit-preconfig' }")));
    qtest_qmp_eventwait(qs, "RESUME");

    /* check that query-status returns running state */
    rsp = qtest_qmp(qs, "{ 'execute': 'query-status' }");
    ret = qdict_get_qdict(rsp, "return");
    g_assert(ret);
    g_assert_cmpstr(qdict_get_try_str(ret, "status"), ==, "running");
    qobject_unref(rsp);

    /* check that x-exit-preconfig returns error after exiting preconfig */
    g_assert(qmp_rsp_is_err(qtest_qmp(qs, "{ 'execute': 'x-exit-preconfig' }")));

    /* enabled commands, no error expected  */
    g_assert(!qmp_rsp_is_err(qtest_qmp(qs, "{ 'execute': 'query-cpus-fast' }")));

    qtest_quit(qs);
}

static void test_qmp_missing_any_arg(void)
{
    QTestState *qts;
    QDict *resp;

    qts = qtest_init(common_args);
    resp = qtest_qmp(qts, "{'execute': 'qom-set', 'arguments':"
                     " { 'path': '/machine', 'property': 'rtc-time' } }");
    g_assert_nonnull(resp);
    qmp_expect_error_and_unref(resp, "GenericError");
    qtest_quit(qts);
}

static void test_qmp_monitor_add_remove(void)
{
    QTestState *qts;
    QDict *resp;

    qts = qtest_init(common_args);

    /* Create a null chardev for the dynamic monitor */
    resp = qtest_qmp(qts,
                     "{'execute': 'chardev-add',"
                     " 'arguments': {'id': 'monitor-chardev',"
                     "               'backend': {'type': 'null',"
                     "                           'data': {}}}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /* Add a dynamic monitor */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-add',"
                     " 'arguments': {'qom-type': 'monitor-qmp',"
                     "               'id': 'dyn-mon',"
                     "               'chardev': 'monitor-chardev'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /* Remove the dynamic monitor */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-del',"
                     " 'arguments': {'id': 'dyn-mon'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /* Add again after remove -- same id and chardev should work */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-add',"
                     " 'arguments': {'qom-type': 'monitor-qmp',"
                     "               'id': 'dyn-mon',"
                     "               'chardev': 'monitor-chardev'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /* Clean up */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-del',"
                     " 'arguments': {'id': 'dyn-mon'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    resp = qtest_qmp(qts,
                     "{'execute': 'chardev-remove',"
                     " 'arguments': {'id': 'monitor-chardev'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    qtest_quit(qts);
}

static void test_qmp_monitor_error_paths(void)
{
    QTestState *qts;
    QDict *resp;

    qts = qtest_init(common_args);

    /* Error: chardev does not exist */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-add',"
                     " 'arguments': {'qom-type': 'monitor-qmp',"
                     "               'id': 'bad-mon',"
                     "               'chardev': 'nonexistent'}}");
    qmp_expect_error_and_unref(resp, "GenericError");

    qtest_quit(qts);
}

static void test_qmp_monitor_chardev_in_use(void)
{
    QTestState *qts;
    QDict *resp;

    qts = qtest_init(common_args);

    /* Create a null chardev */
    resp = qtest_qmp(qts,
                     "{'execute': 'chardev-add',"
                     " 'arguments': {'id': 'shared-chr',"
                     "               'backend': {'type': 'null',"
                     "                           'data': {}}}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /* Attach first monitor */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-add',"
                     " 'arguments': {'qom-type': 'monitor-qmp',"
                     "               'id': 'mon-1',"
                     "               'chardev': 'shared-chr'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    /* Error: second monitor on the same chardev */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-add',"
                     " 'arguments': {'qom-type': 'monitor-qmp',"
                     "               'id': 'mon-2',"
                     "               'chardev': 'shared-chr'}}");
    qmp_expect_error_and_unref(resp, "GenericError");

    /* Clean up */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-del',"
                     " 'arguments': {'id': 'mon-1'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    resp = qtest_qmp(qts,
                     "{'execute': 'chardev-remove',"
                     " 'arguments': {'id': 'shared-chr'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    qtest_quit(qts);
}

static void test_qmp_monitor_remove_cli(void)
{
    QTestState *qts;
    QDict *resp;

    /* Launch with a named CLI monitor on a null chardev */
    qts = qtest_initf("%s -chardev null,id=cli-chr"
                      " -object monitor-qmp,id=cli-mon,chardev=cli-chr",
                      common_args);

    /* CLI-created QMP monitors can be removed */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-del',"
                     " 'arguments': {'id': 'cli-mon'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    resp = qtest_qmp(qts,
                     "{'execute': 'chardev-remove',"
                     " 'arguments': {'id': 'cli-chr'}}");
    g_assert(qdict_haskey(resp, "return"));
    qobject_unref(resp);

    qtest_quit(qts);
}

static void test_qmp_monitor_remove_hmp(void)
{
    QTestState *qts;
    QDict *resp;

    qts = qtest_initf("%s -chardev null,id=hmp-chr"
                      " -object monitor-hmp,id=hmp-mon,chardev=hmp-chr",
                      common_args);

    /* Error: object_del must reject HMP monitors */
    resp = qtest_qmp(qts,
                     "{'execute': 'object-del',"
                     " 'arguments': {'id': 'hmp-mon'}}");
    qmp_expect_error_and_unref(resp, "GenericError");

    qtest_quit(qts);
}

#ifndef _WIN32
static gpointer send_chunked_replies(gpointer opaque)
{
    int fd = *(int *)opaque;
    g_autofree char *payload = g_strnfill(8192, 'x');
    g_autofree char *message =
        g_strdup_printf("{\"return\":\"%s\"}\n"
                        "{\"event\":\"TEST\"}\n{\"return\":2}", payload);
    size_t len = strlen(message);

    g_assert_cmpint(qemu_send_full(fd, message, 17), ==, 17);
    g_assert_cmpint(qemu_send_full(fd, message + 17, len - 17), ==,
                    len - 17);
    g_assert_cmpint(shutdown(fd, SHUT_WR), ==, 0);
    return NULL;
}

static void test_qmp_stream_chunks(void)
{
    int sv[2];
    GThread *writer;
    QDict *response;
    Error *err = NULL;
    g_autofree char *expected = g_strnfill(8192, 'x');

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    writer = g_thread_new("qmp-writer", send_chunked_replies, &sv[0]);

    response = qmp_fd_receive_err(sv[1], &error_abort);
    g_assert_cmpstr(qdict_get_str(response, "return"), ==, expected);
    qobject_unref(response);

    response = qmp_fd_receive_err(sv[1], &error_abort);
    g_assert_cmpstr(qdict_get_str(response, "event"), ==, "TEST");
    qobject_unref(response);

    response = qmp_fd_receive_err(sv[1], &error_abort);
    g_assert_cmpint(qdict_get_int(response, "return"), ==, 2);
    qobject_unref(response);

    response = qmp_fd_receive_err(sv[1], &err);
    g_assert_null(response);
    g_assert_nonnull(err);
    error_free(err);
    g_thread_join(writer);
    close(sv[0]);
    close(sv[1]);
}

static void test_qmp_stream_eof(void)
{
    int sv[2];
    Error *err = NULL;
    QDict *response;
    const char messages[] = "{\"return\":{\"text\":\"}\\\"{\",\"n\":1}}"
                            "{\"event\":\"TEST\"}"
                            "{\"return\":2}\n{\"return\":";

    /* Nested reply, event and reply without separators, then truncated EOF. */
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(qemu_send_full(sv[0], messages, sizeof(messages) - 1),
                    ==, sizeof(messages) - 1);
    g_assert_cmpint(shutdown(sv[0], SHUT_WR), ==, 0);

    response = qmp_fd_receive_err(sv[1], &error_abort);
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(response, "return"), "text"),
                    ==, "}\"{");
    g_assert_cmpint(qdict_get_int(qdict_get_qdict(response, "return"), "n"),
                    ==, 1);
    qobject_unref(response);

    response = qmp_fd_receive_err(sv[1], &error_abort);
    g_assert_cmpstr(qdict_get_str(response, "event"), ==, "TEST");
    qobject_unref(response);

    response = qmp_fd_receive_err(sv[1], &error_abort);
    g_assert_cmpint(qdict_get_int(response, "return"), ==, 2);
    qobject_unref(response);

    response = qmp_fd_receive_err(sv[1], &err);
    g_assert_null(response);
    g_assert_nonnull(err);
    g_assert_nonnull(strstr(error_get_pretty(err), "connection closed"));
    error_free(err);
    close(sv[0]);
    close(sv[1]);
}
#endif

static void test_snapshot_load_reply_order(void)
{
    QTestState *qts = qtest_init(common_args);
    bool replied = false;
    bool stopped = false;
    QDict *msg;

    msg = qtest_qmp(qts, "{ 'execute': 'cont' }");
    g_assert_true(qdict_haskey(msg, "return"));
    qobject_unref(msg);

    /*
     * A load stops a running VM before checking for the snapshot.
     * No image is needed to check that the reply precedes that work.
     */
    qtest_qmp_send(qts, "{ 'execute': 'snapshot-load', 'id': 'load',"
                       "  'arguments': { 'job-id': 'snap', 'tag': 'missing',"
                       "                 'vmstate': 'disk', 'devices': [] } }");
    for (;;) {
        const char *event;
        bool concluded = false;

        msg = qtest_qmp_receive_dict(qts);
        event = qdict_get_try_str(msg, "event");
        if (!event) {
            g_assert_cmpstr(qdict_get_str(msg, "id"), ==, "load");
            g_assert_true(qdict_haskey(msg, "return"));
            replied = true;
        } else if (g_str_equal(event, "STOP")) {
            g_assert_true(replied);
            stopped = true;
        } else if (g_str_equal(event, "JOB_STATUS_CHANGE")) {
            QDict *data = qdict_get_qdict(msg, "data");

            concluded = g_str_equal(qdict_get_str(data, "status"), "concluded");
        }
        qobject_unref(msg);
        if (concluded) {
            break;
        }
    }
    g_assert_true(stopped);

    qtest_quit(qts);
}

static void test_qtest_log_domains(void)
{
    g_assert_false(qtest_log_domain_enabled(NULL, "test"));
    g_assert_true(qtest_log_domain_enabled("", "test"));
    g_assert_true(qtest_log_domain_enabled("1", "qmp"));
    g_assert_true(qtest_log_domain_enabled("qtest", "qtest"));
    g_assert_false(qtest_log_domain_enabled("qtest", "test"));
    g_assert_true(qtest_log_domain_enabled("test", "test"));
    g_assert_false(qtest_log_domain_enabled("test", "qtest"));
    g_assert_true(qtest_log_domain_enabled("test,spawn", "spawn"));
    g_assert_false(qtest_log_domain_enabled("test,spawn", "qmp"));
    g_assert_false(qtest_log_domain_enabled("-qtest", "qtest"));
    g_assert_true(qtest_log_domain_enabled("-qtest", "test"));
    g_assert_false(qtest_log_domain_enabled("test,-qmp", "qmp"));
    g_assert_true(qtest_log_domain_enabled("test,-qmp", "spawn"));
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("qmp/protocol", test_qmp_protocol);
    qtest_add_func("qmp/log-domains", test_qtest_log_domains);
    qtest_add_func("qmp/snapshot-load-reply-order",
                   test_snapshot_load_reply_order);
#ifndef _WIN32
    qtest_add_func("qmp/stream-eof", test_qmp_stream_eof);
    qtest_add_func("qmp/stream-chunks", test_qmp_stream_chunks);
    /* This case calls mkfifo() which does not exist on win32 */
    qtest_add_func("qmp/oob", test_qmp_oob);
#endif
    qtest_add_func("qmp/preconfig", test_qmp_preconfig);
    qtest_add_func("qmp/missing-any-arg", test_qmp_missing_any_arg);
    qtest_add_func("qmp/monitor-add-remove", test_qmp_monitor_add_remove);
    qtest_add_func("qmp/monitor-error-paths", test_qmp_monitor_error_paths);
    qtest_add_func("qmp/monitor-chardev-in-use",
                    test_qmp_monitor_chardev_in_use);
    qtest_add_func("qmp/monitor-remove-cli", test_qmp_monitor_remove_cli);
    qtest_add_func("qmp/monitor-remove-hmp", test_qmp_monitor_remove_hmp);

    return g_test_run();
}
