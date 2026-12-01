/*
 * QTest testcase for netfilter
 *
 * Copyright (c) 2015 FUJITSU LIMITED
 * Author: Yang Hongyang <yanghy@cn.fujitsu.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or
 * later.  See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "libqtest-single.h"
#include "qobject/qdict.h"

/* add a netfilter to a netdev and then remove it */
static void add_one_netfilter(void)
{
    QDict *response;

    response = qmp("{'execute': 'object-add',"
                   " 'arguments': {"
                   "   'qom-type': 'filter-buffer',"
                   "   'id': 'qtest-f0',"
                   "   'netdev': 'qtest-bn0',"
                   "   'queue': 'rx',"
                   "   'interval': 1000"
                   "}}");

    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'object-del',"
                   " 'arguments': {"
                   "   'id': 'qtest-f0'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);
}

/* add a netfilter to a netdev and then remove the netdev */
static void remove_netdev_with_one_netfilter(void)
{
    QDict *response;

    response = qmp("{'execute': 'object-add',"
                   " 'arguments': {"
                   "   'qom-type': 'filter-buffer',"
                   "   'id': 'qtest-f0',"
                   "   'netdev': 'qtest-bn0',"
                   "   'queue': 'rx',"
                   "   'interval': 1000"
                   "}}");

    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'netdev_del',"
                   " 'arguments': {"
                   "   'id': 'qtest-bn0'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    /* add back the netdev */
    response = qmp("{'execute': 'netdev_add',"
                   " 'arguments': {"
                   "   'type': 'user',"
                   "   'id': 'qtest-bn0'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);
}

/* add multi(2) netfilters to a netdev and then remove them */
static void add_multi_netfilter(void)
{
    QDict *response;

    response = qmp("{'execute': 'object-add',"
                   " 'arguments': {"
                   "   'qom-type': 'filter-buffer',"
                   "   'id': 'qtest-f0',"
                   "   'netdev': 'qtest-bn0',"
                   "   'queue': 'rx',"
                   "   'interval': 1000"
                   "}}");

    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'object-add',"
                   " 'arguments': {"
                   "   'qom-type': 'filter-buffer',"
                   "   'id': 'qtest-f1',"
                   "   'netdev': 'qtest-bn0',"
                   "   'queue': 'rx',"
                   "   'interval': 1000"
                   "}}");

    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'object-del',"
                   " 'arguments': {"
                   "   'id': 'qtest-f0'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'object-del',"
                   " 'arguments': {"
                   "   'id': 'qtest-f1'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);
}

/* add multi(2) netfilters to a netdev and then remove the netdev */
static void remove_netdev_with_multi_netfilter(void)
{
    QDict *response;

    response = qmp("{'execute': 'object-add',"
                   " 'arguments': {"
                   "   'qom-type': 'filter-buffer',"
                   "   'id': 'qtest-f0',"
                   "   'netdev': 'qtest-bn0',"
                   "   'queue': 'rx',"
                   "   'interval': 1000"
                   "}}");

    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'object-add',"
                   " 'arguments': {"
                   "   'qom-type': 'filter-buffer',"
                   "   'id': 'qtest-f1',"
                   "   'netdev': 'qtest-bn0',"
                   "   'queue': 'rx',"
                   "   'interval': 1000"
                   "}}");

    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    response = qmp("{'execute': 'netdev_del',"
                   " 'arguments': {"
                   "   'id': 'qtest-bn0'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);

    /* add back the netdev */
    response = qmp("{'execute': 'netdev_add',"
                   " 'arguments': {"
                   "   'type': 'user',"
                   "   'id': 'qtest-bn0'"
                   "}}");
    g_assert(response);
    g_assert(!qdict_haskey(response, "error"));
    qobject_unref(response);
}

static void test_buffer_interval_lifecycle(void)
{
    const char *path = "/objects/qtest-buffer";
    QDict *reply;

    reply = qtest_qmp_assert_failure_ref(global_qtest,
        "{'execute':'object-add','arguments':{"
        "'qom-type':'filter-buffer','id':'qtest-buffer',"
        "'netdev':'qtest-bn0','interval':0}}");
    qobject_unref(reply);

    qtest_qmp_assert_success(global_qtest,
        "{'execute':'object-add','arguments':{"
        "'qom-type':'filter-buffer','id':'qtest-buffer',"
        "'netdev':'qtest-bn0','interval':1000,'status':'off'}}");

    for (unsigned int i = 0; i < 2; i++) {
        const char *status = i ? "on" : "off";

        qtest_qmp_assert_success(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'status','value':%s}}", path, status);
        qtest_qmp_assert_success(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'interval','value':2000}}", path);

        reply = qtest_qmp_assert_failure_ref(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'interval','value':0}}", path);
        qobject_unref(reply);

        reply = qtest_qmp_assert_failure_ref(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'interval','value':4294967296}}", path);
        qobject_unref(reply);

        reply = qmp("{'execute':'qom-get','arguments':{"
                    "'path':%s,'property':'interval'}}", path);
        g_assert_cmpint(qdict_get_int(reply, "return"), ==, 2000);
        qobject_unref(reply);
    }

    qtest_qmp_assert_success(global_qtest,
        "{'execute':'qom-set','arguments':{"
        "'path':%s,'property':'status','value':'off'}}", path);
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'object-del','arguments':{'id':'qtest-buffer'}}");
}

int main(int argc, char **argv)
{
    int ret;
    char *args;

    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/netfilter/addremove_one", add_one_netfilter);
    qtest_add_func("/netfilter/buffer_interval_lifecycle",
                   test_buffer_interval_lifecycle);
    qtest_add_func("/netfilter/remove_netdev_one",
                   remove_netdev_with_one_netfilter);
    qtest_add_func("/netfilter/addremove_multi", add_multi_netfilter);
    qtest_add_func("/netfilter/remove_netdev_multi",
                   remove_netdev_with_multi_netfilter);

    args = g_strdup_printf("-nic user,id=qtest-bn0");
    qtest_start(args);
    ret = g_test_run();

    qtest_end();
    g_free(args);

    return ret;
}
