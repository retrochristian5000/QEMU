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

static void test_usernet_ipv4_masks(void)
{
    static const struct {
        const char *net;
        const char *host;
    } valid[] = {
        { "203.0.113.0", "203.0.113.100" },
        { "198.19.0.0", "198.18.0.2" },
        { "10.42.0.0/24", "10.42.0.2" },
        { "10.42.0.0/255.255.255.0", "10.42.0.2" },
    };
    static const char *const invalid[] = {
        "10.42.0.0/255.0.255.0",
        "10.42.0.0/4294967320",
        "10.42.0.0/999999999999999999999999",
        "10.42.0.0/",
    };

    /* Only configure isolated backends; no guest or external traffic. */
    for (unsigned int i = 0; i < ARRAY_SIZE(valid); i++) {
        qtest_qmp_assert_success(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'mask-test','restrict':true,"
            "'net':%s,'host':%s}}", valid[i].net, valid[i].host);
        qtest_qmp_assert_success(global_qtest,
            "{'execute':'netdev_del','arguments':{'id':'mask-test'}}");
    }

    for (unsigned int i = 0; i < ARRAY_SIZE(invalid); i++) {
        QDict *reply = qtest_qmp_assert_failure_ref(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'mask-test','restrict':true,'net':%s}}",
            invalid[i]);
        const char *desc = qdict_get_str(qdict_get_qdict(reply, "error"),
                                        "desc");

        g_assert_nonnull(strstr(desc, "netmask"));
        qobject_unref(reply);
    }

    /* Failed configurations must leave the identifier reusable. */
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'mask-test','restrict':true,"
        "'net':'10.42.0.0/24'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'mask-test'}}");
}

static void test_usernet_ipv4_pool(void)
{
    static const struct {
        const char *net;
        const char *host;
        const char *dns;
        const char *start;
        const char *diagnostic;
    } cases[] = {
        { "10.42.0.0/24", "10.42.0.2", "10.42.0.3", "10.42.0.15", NULL },
        { "10.42.0.0/24", "10.42.0.2", "10.42.0.3", "10.42.0.239", NULL },
        { "10.42.0.0/27", "10.42.0.2", "10.42.0.3", "10.42.0.15", NULL },
        { "10.42.0.0/24", "10.42.0.2", "10.42.0.3", "10.42.0.240",
          "DHCP pool must fit" },
        { "10.42.0.0/24", "10.42.0.2", "10.42.0.3", "10.42.0.250",
          "DHCP pool must fit" },
        { "10.42.0.0/24", "10.42.0.2", "10.42.0.3", "10.42.0.0",
          "DHCP pool must fit" },
        { "10.42.0.0/28", "10.42.0.2", "10.42.0.3", "10.42.0.4",
          "DHCP pool must fit" },
        { "10.42.0.0/24", "10.42.0.20", "10.42.0.3", "10.42.0.15",
          "DHCP pool must not overlap" },
        { "10.42.0.0/24", "10.42.0.2", "10.42.0.30", "10.42.0.15",
          "DHCP pool must not overlap" },
        { "10.42.0.0/24", "10.42.0.255", "10.42.0.3", "10.42.0.15",
          "Host must be a usable IPv4" },
        { "10.42.0.0/24", "10.42.0.0", "10.42.0.3", "10.42.0.15",
          "Host must be a usable IPv4" },
    };

    for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
        QDict *reply = qtest_qmp(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'pool-test','restrict':true,"
            "'net':%s,'host':%s,'dns':%s,'dhcpstart':%s}}",
            cases[i].net, cases[i].host, cases[i].dns, cases[i].start);

        if (cases[i].diagnostic) {
            QDict *error = qdict_get_qdict(reply, "error");

            g_assert_nonnull(error);
            g_assert_nonnull(strstr(qdict_get_str(error, "desc"),
                                    cases[i].diagnostic));
        } else {
            g_assert_true(qdict_haskey(reply, "return"));
            qtest_qmp_assert_success(global_qtest,
                "{'execute':'netdev_del','arguments':{'id':'pool-test'}}");
        }
        qobject_unref(reply);
    }
}

/*
 * BGW320-style residential LAN. The virtual DNS endpoint and 16-address
 * pool are libslirp fixtures, not a reproduction of gateway firmware.
 */
static void test_usernet_residential_gateway(void)
{
    static const struct {
        const char *start;
        const char *dns;
        const char *diagnostic;
    } cases[] = {
        { "192.168.1.64", "192.168.1.3", NULL },
        { "192.168.1.238", "192.168.1.3", NULL },
        { "192.168.1.239", "192.168.1.3", "DHCP pool must not overlap" },
        { "192.168.1.240", "192.168.1.3", "DHCP pool must fit" },
        { "192.168.1.64", "192.168.1.79", "DHCP pool must not overlap" },
    };

    for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
        QDict *reply = qtest_qmp(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'residential-test','restrict':true,"
            "'ipv4':true,'ipv6':false,'net':'192.168.1.0/24',"
            "'host':'192.168.1.254','dns':%s,'dhcpstart':%s}}",
            cases[i].dns, cases[i].start);

        if (cases[i].diagnostic) {
            QDict *error = qdict_get_qdict(reply, "error");

            g_assert_nonnull(error);
            g_assert_nonnull(strstr(qdict_get_str(error, "desc"),
                                    cases[i].diagnostic));
        } else {
            g_assert_true(qdict_haskey(reply, "return"));
            qtest_qmp_assert_success(global_qtest,
                "{'execute':'netdev_del','arguments':{"
                "'id':'residential-test'}}");
        }
        qobject_unref(reply);
    }
}

/*
 * T-Mobile KVD21-inspired LAN with synthetic libslirp DNS and DHCP.
 * Exercise IPv4-only and dual-stack guests without external traffic.
 */
static void test_usernet_cellular_gateway(void)
{
    static const struct {
        const char *start;
        const char *dns;
        const char *diagnostic;
    } cases[] = {
        { "192.168.12.100", "192.168.12.3", NULL },
        { "192.168.12.239", "192.168.12.3", NULL },
        { "192.168.12.1", "192.168.12.3", "DHCP pool must not overlap" },
        { "192.168.12.240", "192.168.12.3", "DHCP pool must fit" },
        { "192.168.12.100", "192.168.12.115", "DHCP pool must not overlap" },
        { "192.168.12.100", "192.168.12.255", "DNS must be a unicast" },
    };

    for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
        QDict *reply = qtest_qmp(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'cellular-test','restrict':true,"
            "'ipv4':true,'ipv6':false,'net':'192.168.12.0/24',"
            "'host':'192.168.12.1','dns':%s,'dhcpstart':%s}}",
            cases[i].dns, cases[i].start);

        if (cases[i].diagnostic) {
            QDict *error = qdict_get_qdict(reply, "error");

            g_assert_nonnull(error);
            g_assert_nonnull(strstr(qdict_get_str(error, "desc"),
                                    cases[i].diagnostic));
        } else {
            g_assert_true(qdict_haskey(reply, "return"));
            qtest_qmp_assert_success(global_qtest,
                "{'execute':'netdev_del','arguments':{'id':'cellular-test'}}");
        }
        qobject_unref(reply);
    }

    /* Reuse the identifier with both address families enabled. */
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'cellular-test','restrict':true,"
        "'ipv4':true,'ipv6':true,'net':'192.168.12.0/24',"
        "'host':'192.168.12.1','dns':'192.168.12.3',"
        "'dhcpstart':'192.168.12.100'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'cellular-test'}}");
}

/*
 * Spectrum-inspired residential LANs. Keep the two /24 networks distinct
 * even when their address prefixes are similar. DNS and leases are fixtures.
 */
static void test_usernet_cable_gateway(void)
{
    static const struct {
        const char *net;
        const char *host;
        const char *dns;
        const char *start;
        const char *diagnostic;
    } cases[] = {
        { "192.168.0.0/24", "192.168.0.1", "192.168.0.3",
          "192.168.0.100", NULL },
        { "192.168.1.0/24", "192.168.1.1", "192.168.1.3",
          "192.168.1.100", NULL },
        { "192.168.0.0/255.255.255.0", "192.168.0.1", "192.168.0.3",
          "192.168.0.100", NULL },
        { "192.168.0.0/24", "192.168.1.1", "192.168.0.3",
          "192.168.0.100", "Host doesn't belong to network" },
        { "192.168.0.0/24", "192.168.0.1", "192.168.1.3",
          "192.168.0.100", "DNS doesn't belong to network" },
        { "192.168.1.0/24", "192.168.1.1", "192.168.1.3",
          "192.168.0.100", "DHCP doesn't belong to network" },
    };

    for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
        QDict *reply = qtest_qmp(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'cable-test','restrict':true,"
            "'ipv4':true,'ipv6':false,'net':%s,"
            "'host':%s,'dns':%s,'dhcpstart':%s}}",
            cases[i].net, cases[i].host, cases[i].dns, cases[i].start);

        if (cases[i].diagnostic) {
            QDict *error = qdict_get_qdict(reply, "error");

            g_assert_nonnull(error);
            g_assert_nonnull(strstr(qdict_get_str(error, "desc"),
                                    cases[i].diagnostic));
        } else {
            g_assert_true(qdict_haskey(reply, "return"));
            qtest_qmp_assert_success(global_qtest,
                "{'execute':'netdev_del','arguments':{'id':'cable-test'}}");
        }
        qobject_unref(reply);
    }

    /* Independent backends must survive deletion of the other LAN. */
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'cable-a','restrict':true,"
        "'net':'192.168.0.0/24','host':'192.168.0.1'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'cable-b','restrict':true,"
        "'net':'192.168.1.0/24','host':'192.168.1.1'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'cable-a'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'cable-a','restrict':true,"
        "'net':'192.168.0.0/24','host':'192.168.0.1'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'cable-b'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'cable-a'}}");
}

/*
 * AOL LAN TCP/IP access through a Windows 98 SE ICS-inspired network.
 * The split DNS address is a libslirp requirement, not an AOL setting.
 */
static void test_usernet_legacy_aol(void)
{
    const char *path = "/objects/aol-buffer";
    const unsigned int intervals[] = { 100000, 250000, 500000 };
    QDict *reply;

    /* ICS can use the gateway for DNS; libslirp requires distinct IPs. */
    reply = qtest_qmp_assert_failure_ref(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'aol-test','restrict':true,"
        "'ipv4':true,'ipv6':false,'net':'192.168.0.0/24',"
        "'host':'192.168.0.1','dns':'192.168.0.1',"
        "'dhcpstart':'192.168.0.2'}}");
    g_assert_nonnull(strstr(qdict_get_str(qdict_get_qdict(reply, "error"),
                                         "desc"),
                            "DNS must be different from host"));
    qobject_unref(reply);

    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'aol-test','restrict':true,"
        "'ipv4':true,'ipv6':false,'net':'192.168.0.0/24',"
        "'host':'192.168.0.1','dns':'192.168.0.3',"
        "'dhcpstart':'192.168.0.16'}}");

    /* Exercise long buffering intervals without dialing or sending traffic. */
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'object-add','arguments':{"
        "'qom-type':'filter-buffer','id':'aol-buffer',"
        "'netdev':'aol-test','queue':'all','interval':100000,"
        "'status':'off'}}");

    for (unsigned int i = 0; i < ARRAY_SIZE(intervals); i++) {
        qtest_qmp_assert_success(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'interval','value':%u}}",
            path, intervals[i]);
        qtest_qmp_assert_success(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'status','value':'on'}}", path);

        reply = qtest_qmp(global_qtest,
            "{'execute':'qom-get','arguments':{"
            "'path':%s,'property':'interval'}}", path);
        g_assert_cmpuint(qdict_get_int(reply, "return"), ==, intervals[i]);
        qobject_unref(reply);

        qtest_qmp_assert_success(global_qtest,
            "{'execute':'qom-set','arguments':{"
            "'path':%s,'property':'status','value':'off'}}", path);
    }

    qtest_qmp_assert_success(global_qtest,
        "{'execute':'object-del','arguments':{'id':'aol-buffer'}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'aol-test'}}");
}

static void test_usernet_backend_lifecycle(void)
{
    QTestState *qts = qtest_init("-machine none -nodefaults");

    for (unsigned int i = 0; i < 2; i++) {
        qtest_qmp_assert_success(qts,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'path-a'}}");
        qtest_qmp_assert_success(qts,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'path-b'}}");
        qtest_qmp_assert_success(qts,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'path-restricted','restrict':true}}");
        qtest_qmp_assert_success(qts,
            "{'execute':'netdev_del','arguments':{'id':'path-a'}}");
        qtest_qmp_assert_success(qts,
            "{'execute':'netdev_del','arguments':{'id':'path-b'}}");
        qtest_qmp_assert_success(qts,
            "{'execute':'netdev_del','arguments':{'id':'path-restricted'}}");
    }

    qtest_quit(qts);
}

static void test_usernet_proxy_scheme(void)
{
    static const struct {
        const char *uri;
        const char *diagnostic;
    } cases[] = {
        { "https://testuser:testsecret@127.0.0.1:443",
          "HTTPS proxy transport is not supported" },
        { "HTTPS://testuser:testsecret@127.0.0.1:443",
          "HTTPS proxy transport is not supported" },
        { "ftp://testuser:testsecret@127.0.0.1:21",
          "Unsupported usernet proxy scheme" },
    };

    /* Validation happens before backend creation or any connection. */
    for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
        QDict *reply = qtest_qmp_assert_failure_ref(global_qtest,
            "{'execute':'netdev_add','arguments':{"
            "'type':'user','id':'proxy-test','proxy':%s}}", cases[i].uri);
        const char *desc = qdict_get_str(qdict_get_qdict(reply, "error"),
                                        "desc");

        g_assert_nonnull(strstr(desc, cases[i].diagnostic));
        g_assert_null(strstr(desc, "testuser"));
        g_assert_null(strstr(desc, "testsecret"));
        qobject_unref(reply);
    }

    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_add','arguments':{"
        "'type':'user','id':'proxy-test','restrict':true}}");
    qtest_qmp_assert_success(global_qtest,
        "{'execute':'netdev_del','arguments':{'id':'proxy-test'}}");
}

int main(int argc, char **argv)
{
    int ret;
    char *args;

    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/netfilter/addremove_one", add_one_netfilter);
    qtest_add_func("/usernet/ipv4-masks", test_usernet_ipv4_masks);
    qtest_add_func("/usernet/ipv4-pool", test_usernet_ipv4_pool);
    qtest_add_func("/usernet/residential-gateway",
                   test_usernet_residential_gateway);
    qtest_add_func("/usernet/cellular-gateway", test_usernet_cellular_gateway);
    qtest_add_func("/usernet/cable-gateway", test_usernet_cable_gateway);
    qtest_add_func("/usernet/legacy-aol", test_usernet_legacy_aol);
    qtest_add_func("/usernet/backend-lifecycle", test_usernet_backend_lifecycle);
    qtest_add_func("/usernet/proxy-scheme", test_usernet_proxy_scheme);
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
