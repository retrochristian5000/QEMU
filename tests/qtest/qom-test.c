/*
 * QTest testcase for QOM
 *
 * Copyright (c) 2013 SUSE LINUX Products GmbH
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"

#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include "qobject/qstring.h"
#include "qemu/cutils.h"
#include "qemu/units.h"
#include "libqtest.h"

#define RAM_NAME "node0"
#define RAM_SIZE 65536

static int verbosity_level;

/*
 * Verify that the /object/RAM_NAME 'size' property is RAM_SIZE.
 */
static void test_list_get_value(QTestState *qts)
{
    QDict *args = qdict_new();
    g_autoptr(QDict) response = NULL;
    g_autoptr(QList) paths = qlist_new();
    QListEntry *entry, *prop_entry;
    const char *prop_name;
    QList *properties, *return_list;
    QDict *obj;

    qlist_append_str(paths, "/objects/" RAM_NAME);
    qdict_put_obj(args, "paths", QOBJECT(qlist_copy(paths)));
    response = qtest_qmp(qts, "{ 'execute': 'qom-list-get',"
                              "  'arguments': %p }", args);
    g_assert(response);
    g_assert(qdict_haskey(response, "return"));
    return_list = qobject_to(QList, qdict_get(response, "return"));

    entry = QTAILQ_FIRST(&return_list->head);
    obj = qobject_to(QDict, qlist_entry_obj(entry));
    g_assert(qdict_haskey(obj, "properties"));
    properties = qobject_to(QList, qdict_get(obj, "properties"));

    QLIST_FOREACH_ENTRY(properties, prop_entry) {
        QDict *prop = qobject_to(QDict, qlist_entry_obj(prop_entry));

        g_assert(qdict_haskey(prop, "name"));
        g_assert(qdict_haskey(prop, "value"));

        prop_name = qdict_get_str(prop, "name");
        if (!strcmp(prop_name, "type")) {
            g_assert_cmpstr(qdict_get_str(prop, "value"), ==,
                            "memory-backend-ram");

        } else if (!strcmp(prop_name, "size")) {
            g_assert_cmpint(qdict_get_int(prop, "value"), ==, RAM_SIZE);
        }
    }
}

static void test_list_get(QTestState *qts, QList *paths)
{
    QListEntry *entry, *prop_entry, *path_entry;
    g_autoptr(QDict) response = NULL;
    QDict *args = qdict_new();
    QDict *prop;
    QList *return_list;

    if (verbosity_level >= 2) {
        g_test_message("Obtaining properties for paths:");
        QLIST_FOREACH_ENTRY(paths, path_entry) {
            QString *qstr = qobject_to(QString, qlist_entry_obj(path_entry));
            g_test_message("  %s", qstring_get_str(qstr));
        }
    }

    qdict_put_obj(args, "paths", QOBJECT(qlist_copy(paths)));
    response = qtest_qmp(qts, "{ 'execute': 'qom-list-get',"
                              "  'arguments': %p }", args);
    g_assert(response);
    g_assert(qdict_haskey(response, "return"));
    return_list = qobject_to(QList, qdict_get(response, "return"));
    g_assert(!qlist_empty(return_list));

    path_entry = QTAILQ_FIRST(&paths->head);
    QLIST_FOREACH_ENTRY(return_list, entry) {
        QDict *obj = qobject_to(QDict, qlist_entry_obj(entry));
        g_assert(qdict_haskey(obj, "properties"));
        QList *properties = qobject_to(QList, qdict_get(obj, "properties"));
        bool has_child = false;

        QLIST_FOREACH_ENTRY(properties, prop_entry) {
            prop = qobject_to(QDict, qlist_entry_obj(prop_entry));
            g_assert(qdict_haskey(prop, "name"));
            g_assert(qdict_haskey(prop, "type"));
            has_child |= strstart(qdict_get_str(prop, "type"), "child<", NULL);
        }

        if (has_child) {
            /* build a list of child paths */
            QString *qstr = qobject_to(QString, qlist_entry_obj(path_entry));
            const char *path = qstring_get_str(qstr);
            g_autoptr(QList) child_paths = qlist_new();

            QLIST_FOREACH_ENTRY(properties, prop_entry) {
                prop = qobject_to(QDict, qlist_entry_obj(prop_entry));
                if (strstart(qdict_get_str(prop, "type"), "child<", NULL)) {
                    g_autofree char *child_path = g_strdup_printf(
                        "%s/%s", path, qdict_get_str(prop, "name"));
                    qlist_append_str(child_paths, child_path);
                }
            }

            /* fetch props for all children with one qom-list-get call */
            test_list_get(qts, child_paths);
        }

        path_entry = QTAILQ_NEXT(path_entry, next);
    }
}

static void test_properties(QTestState *qts, const char *path, bool recurse)
{
    char *child_path;
    QDict *response, *tuple, *tmp;
    QList *list;
    QListEntry *entry;
    GSList *children = NULL, *links = NULL;

    if (verbosity_level >= 2) {
        g_test_message("Obtaining properties of %s", path);
    }
    response = qtest_qmp(qts, "{ 'execute': 'qom-list',"
                              "  'arguments': { 'path': %s } }", path);
    g_assert(response);

    if (!recurse) {
        qobject_unref(response);
        return;
    }

    g_assert(qdict_haskey(response, "return"));
    list = qobject_to(QList, qdict_get(response, "return"));
    QLIST_FOREACH_ENTRY(list, entry) {
        tuple = qobject_to(QDict, qlist_entry_obj(entry));
        bool is_child = strstart(qdict_get_str(tuple, "type"), "child<", NULL);
        bool is_link = strstart(qdict_get_str(tuple, "type"), "link<", NULL);

        if (is_child || is_link) {
            child_path = g_strdup_printf("%s/%s",
                                         path, qdict_get_str(tuple, "name"));
            if (is_child) {
                children = g_slist_prepend(children, child_path);
            } else {
                links = g_slist_prepend(links, child_path);
            }
        } else {
            const char *prop = qdict_get_str(tuple, "name");
            if (verbosity_level >= 3) {
                g_test_message("-> %s", prop);
            }
            tmp = qtest_qmp(qts,
                            "{ 'execute': 'qom-get',"
                            "  'arguments': { 'path': %s, 'property': %s } }",
                            path, prop);
            /* qom-get may fail but should not, e.g., segfault. */
            g_assert(tmp);
            qobject_unref(tmp);
        }
    }

    while (links) {
        test_properties(qts, links->data, false);
        g_free(links->data);
        links = g_slist_delete_link(links, links);
    }
    while (children) {
        test_properties(qts, children->data, g_test_slow());
        g_free(children->data);
        children = g_slist_delete_link(children, children);
    }

    qobject_unref(response);
}

static void test_nvdimm_persistence_default(QTestState *qts)
{
    QDict *reply;

    reply = qtest_qmp(qts, "{'execute':'qom-get',"
                           "'arguments':{'path':'/machine',"
                           "'property':'nvdimm-persistence'}}");
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "");
    qtest_qmp_assert_success(qts, "{'execute':'qom-set',"
                                 "'arguments':{'path':'/machine',"
                                 "'property':'nvdimm-persistence',"
                                 "'value':%s}}",
                            qdict_get_str(reply, "return"));
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-set',"
                           "'arguments':{'path':'/machine',"
                           "'property':'nvdimm-persistence',"
                           "'value':'invalid'}}");
    g_assert_true(qdict_haskey(reply, "error"));
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get',"
                           "'arguments':{'path':'/machine',"
                           "'property':'nvdimm-persistence'}}");
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "");
    qobject_unref(reply);

    g_assert_false(qtest_qom_get_bool(qts, "/machine", "nvdimm"));
}

static void test_machine(gconstpointer data)
{
    const char *machine = data;
    QDict *response;
    QTestState *qts;
    g_autoptr(QList) paths = qlist_new();

    g_test_message("QOM machine: %s", machine);
    qts = qtest_initf("-machine %s -object memory-backend-ram,id=%s,size=%d",
                      machine, RAM_NAME, RAM_SIZE);

    if (g_test_slow()) {
        /* Make sure we can get the machine class properties: */
        g_autofree char *qom_machine = g_strdup_printf("%s-machine", machine);

        response = qtest_qmp(qts, "{ 'execute': 'qom-list-properties',"
                                  "  'arguments': { 'typename': %s } }",
                             qom_machine);
        g_assert(response);
        qobject_unref(response);
    }

    test_properties(qts, "/machine", true);

    /* Exercise the reported profile using its existing QOM test launch. */
    if (!strcmp(machine, "monorail-pc133")) {
        test_nvdimm_persistence_default(qts);
    }

    qlist_append_str(paths, "/");
    test_list_get(qts, paths);
    test_list_get_value(qts);

    qtest_quit(qts);
}

static void add_machine_test_case(const char *mname)
{
    char *path;

    path = g_strdup_printf("qom/%s", mname);
    qtest_add_data_func(path, mname, test_machine);
    g_free(path);
}

static void test_pci_host_aperture(gconstpointer data)
{
    const char *machine = data;
    const char *path = !strcmp(machine, "q35") ?
                       "/machine/q35" : "/machine/i440fx";
    QTestState *qts;
    QDict *reply;
    uint64_t start, end;

    if (!qtest_has_machine(machine)) {
        g_test_skip("PC machine is unavailable");
        return;
    }

    qts = qtest_initf("-machine %s -nodefaults -m 128", machine);
    g_assert_true(qtest_qom_get_bool(qts, path, "realized"));

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'pci-hole64-start'}}", path);
    g_assert_true(qdict_haskey(reply, "return"));
    start = qdict_get_int(reply, "return");
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'pci-hole64-end'}}", path);
    g_assert_true(qdict_haskey(reply, "return"));
    end = qdict_get_int(reply, "return");
    qobject_unref(reply);

    g_assert_cmpuint(start, >=, 1ULL << 32);
    g_assert_cmpuint(end, >, start);
    qtest_quit(qts);
}

static void test_ipmi_bmc_link(void)
{
    const char *path = "/machine/peripheral/ssif";
    QTestState *qts;
    QDict *reply;

    if (!qtest_has_machine("q35") ||
        !qtest_has_device("smbus-ipmi") ||
        !qtest_has_device("ipmi-bmc-sim")) {
        g_test_skip("SMBus IPMI on Q35 is unavailable");
        return;
    }

    qts = qtest_init("-machine q35 -nodefaults "
                     "-device ipmi-bmc-sim,id=bmc0 "
                     "-device smbus-ipmi,bus=i2c,address=0x20,"
                     "id=ssif,bmc=bmc0");
    g_assert_true(qtest_qom_get_bool(qts, path, "realized"));

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'bmc','value':''}}", path);
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                    ==, "bmc cannot be set to NULL");
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'bmc'}}", path);
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==,
                    "/machine/peripheral/bmc0");
    qobject_unref(reply);
    qtest_quit(qts);
}

static void test_pc_dimm_size(void)
{
    const char *path = "/machine/peripheral/dimm0";
    QTestState *qts;
    QDict *reply;

    if (!qtest_has_machine("q35") || !qtest_has_device("pc-dimm")) {
        g_test_skip("PC DIMM on Q35 is unavailable");
        return;
    }

    qts = qtest_init("-machine q35 -nodefaults "
                     "-m 128M,slots=2,maxmem=512M "
                     "-object memory-backend-ram,id=dimm-mem,size=128M "
                     "-device pc-dimm,id=dimm0,memdev=dimm-mem");
    g_assert_true(qtest_qom_get_bool(qts, path, "realized"));

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'memdev'}}", path);
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "/objects/dimm-mem");
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'size'}}", path);
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, 128 * MiB);
    qobject_unref(reply);

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'size','value':0}}", path);
    qobject_unref(reply);

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'device_add','arguments':"
        "{'driver':'pc-dimm','id':'missing-memdev'}}");
    g_assert_nonnull(strstr(qdict_get_str(qdict_get_qdict(reply, "error"),
                                         "desc"), "'memdev' property"));
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'size'}}", path);
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, 128 * MiB);
    qobject_unref(reply);
    qtest_quit(qts);
}

static void test_nvdimm_label_size(void)
{
    static const struct {
        const char *option;
        uint64_t label_size;
    } cases[] = {
        { "", 0 },
        { ",label-size=0", 0 },
        { ",label-size=128K", 128 * KiB },
    };
    const char *path = "/machine/peripheral/nvdimm0";
    QTestState *qts;
    QDict *reply;

    if (!qtest_has_machine("q35") || !qtest_has_device("nvdimm")) {
        g_test_skip("NVDIMM on Q35 is unavailable");
        return;
    }

    for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
        qts = qtest_initf("-machine q35,nvdimm=on -nodefaults "
                          "-m 128M,slots=2,maxmem=512M "
                          "-object memory-backend-ram,id=mem0,size=128M "
                          "-device nvdimm,id=nvdimm0,memdev=mem0%s",
                          cases[i].option);
        g_assert_true(qtest_qom_get_bool(qts, path, "realized"));
        reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                          "{'path':%s,'property':'label-size'}}", path);
        g_assert_cmpuint(qdict_get_int(reply, "return"), ==,
                         cases[i].label_size);
        qobject_unref(reply);

        reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                          "{'path':%s,'property':'size'}}", path);
        if (!cases[i].label_size) {
            g_assert_cmpuint(qdict_get_int(reply, "return"), ==, 128 * MiB);
        } else {
            g_assert_cmpuint(qdict_get_int(reply, "return"), >, 0);
            g_assert_cmpuint(qdict_get_int(reply, "return"), <=,
                             128 * MiB - cases[i].label_size);
        }
        qobject_unref(reply);

        /* Realized devices must not change their backing layout. */
        reply = qtest_qmp_assert_failure_ref(qts,
            "{'execute':'qom-set','arguments':"
            "{'path':%s,'property':'label-size','value':0}}", path);
        qobject_unref(reply);
        qtest_quit(qts);
    }

    qts = qtest_init("-machine q35,nvdimm=on -nodefaults "
                     "-m 128M,slots=2,maxmem=512M "
                     "-object memory-backend-ram,id=mem0,size=128M");
    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'device_add','arguments':"
        "{'driver':'nvdimm','id':'invalid','memdev':'mem0','label-size':1}}");
    g_assert_nonnull(strstr(qdict_get_str(qdict_get_qdict(reply, "error"),
                                         "desc"), "label-size"));
    qobject_unref(reply);

    /* The label cannot consume more bytes than the backend contains. */
    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'device_add','arguments':"
        "{'driver':'nvdimm','id':'invalid','memdev':'mem0',"
        "'label-size':268435456}}");
    g_assert_nonnull(strstr(qdict_get_str(qdict_get_qdict(reply, "error"),
                                         "desc"), "too small"));
    qobject_unref(reply);
    qtest_quit(qts);
}

static void test_host_memory_size(void)
{
    const char *types[] = { "memory-backend-ram", "memory-backend-file" };
    QTestState *qts = qtest_init("-machine none");
    QDict *reply;

    for (size_t i = 0; i < ARRAY_SIZE(types); i++) {
        g_autofree char *expected = g_strdup_printf(
            "property 'size' of %s doesn't take value '0'", types[i]);

        if (i == 1) {
            reply = qtest_qmp_assert_failure_ref(qts,
                "{'execute':'object-add','arguments':"
                "{'qom-type':%s,'id':'size-test','size':0,"
                "'mem-path':'unused-zero-size-test'}}", types[i]);
        } else {
            reply = qtest_qmp_assert_failure_ref(qts,
                "{'execute':'object-add','arguments':"
                "{'qom-type':%s,'id':'size-test','size':0}}", types[i]);
        }
        g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                        ==, expected);
        qobject_unref(reply);
    }

    qtest_qmp_assert_success(qts, "{'execute':'object-add','arguments':"
                            "{'qom-type':'memory-backend-ram',"
                            "'id':'size-test','size':65536}}");
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':'/objects/size-test','property':'size'}}");
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, 65536);
    qobject_unref(reply);
    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':'/objects/size-test','property':'size','value':0}}");
    qobject_unref(reply);
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':'/objects/size-test','property':'size'}}");
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, 65536);
    qobject_unref(reply);
    qtest_quit(qts);
}

static void test_host_numa_defaults(void)
{
    const char *path = "/objects/numa-test";
    QTestState *qts;
    QDict *reply;

    qts = qtest_init("-machine none "
                     "-object memory-backend-ram,id=numa-test,size=65536");

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'host-nodes'}}", path);
    g_assert_true(qlist_empty(qdict_get_qlist(reply, "return")));
    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':"
                            "{'path':%s,'property':'host-nodes','value':%p}}",
                            path, qobject_ref(qdict_get(reply, "return")));
    qobject_unref(reply);

    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':"
                            "{'path':%s,'property':'policy',"
                            "'value':'default'}}", path);
    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'host-nodes','value':[0,'invalid']}}", path);
    qobject_unref(reply);

#ifndef CONFIG_NUMA
    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'host-nodes','value':[0]}}", path);
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                    ==, "Host NUMA node binding is not supported by this QEMU");
    qobject_unref(reply);

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'policy','value':'bind'}}", path);
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                    ==, "Host NUMA policies are not supported by this QEMU");
    qobject_unref(reply);
#endif

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'host-nodes'}}", path);
    g_assert_true(qlist_empty(qdict_get_qlist(reply, "return")));
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'policy'}}", path);
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "default");
    qobject_unref(reply);
    qtest_quit(qts);
}

static void test_colo_compare_defaults(void)
{
    static const struct {
        const char *name;
        int64_t value;
    } properties[] = {
        { "compare_timeout", 3000 },
        { "expired_scan_cycle", 1000 },
        { "max_queue_size", 1024 },
    };
    const char *path = "/objects/compare";
    QTestState *qts = qtest_init("-machine none");
    QDict *reply;

    reply = qtest_qmp(qts, "{'execute':'qom-list-properties',"
                      "'arguments':{'typename':'colo-compare'}}");
    if (!qdict_haskey(reply, "return")) {
        qobject_unref(reply);
        qtest_quit(qts);
        g_test_skip("COLO comparison is unavailable");
        return;
    }
    qobject_unref(reply);
    qtest_quit(qts);

    qts = qtest_init("-machine none "
                     "-chardev socket,id=pri,host=127.0.0.1,port=0,"
                     "server=on,wait=off "
                     "-chardev socket,id=sec,host=127.0.0.1,port=0,"
                     "server=on,wait=off "
                     "-chardev socket,id=out,host=127.0.0.1,port=0,"
                     "server=on,wait=off "
                     "-object iothread,id=worker "
                     "-object colo-compare,id=compare,primary_in=pri,"
                     "secondary_in=sec,outdev=out,iothread=worker");

    for (size_t i = 0; i < ARRAY_SIZE(properties); i++) {
        reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                          "{'path':%s,'property':%s}}",
                          path, properties[i].name);
        g_assert_cmpint(qdict_get_int(reply, "return"), ==,
                        properties[i].value);
        qobject_unref(reply);

        reply = qtest_qmp_assert_failure_ref(qts,
            "{'execute':'qom-set','arguments':"
            "{'path':%s,'property':%s,'value':0}}",
            path, properties[i].name);
        qobject_unref(reply);
    }

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'max_queue_size',"
        "'value':4294967296}}", path);
    qobject_unref(reply);
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'max_queue_size'}}", path);
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, 1024);
    qobject_unref(reply);

    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':"
                             "{'path':%s,'property':'compare_timeout',"
                             "'value':4294967296}}", path);
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'compare_timeout'}}", path);
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, INT64_C(4294967296));
    qobject_unref(reply);
    qtest_quit(qts);
}

static void test_thread_context_lifecycle(void)
{
    const char *path = "/objects/tc";
    QTestState *qts = qtest_init("-machine none");
    QDict *reply;
    int64_t tid;

    qtest_qmp_assert_success(qts, "{'execute':'object-add','arguments':"
                            "{'qom-type':'thread-context','id':'tc'}}");
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'thread-id'}}", path);
    tid = qdict_get_int(reply, "return");
    g_assert_cmpint(tid, >, 0);
    g_assert_cmpint(tid, !=, UINT_MAX);
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'cpu-affinity'}}", path);
#if defined(CONFIG_PTHREAD_AFFINITY_NP) && !defined(_WIN32)
    g_assert_true(qdict_haskey(reply, "return"));
    g_assert_false(qlist_empty(qdict_get_qlist(reply, "return")));
#else
    {
        g_autofree char *expected =
            g_strdup_printf("Getting CPU affinity failed: %s",
                            strerror(ENOSYS));

        g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                        ==, expected);
    }
#endif
    qobject_unref(reply);

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'cpu-affinity','value':[]}}", path);
    qobject_unref(reply);

    /* Each backend may issue multiple worker requests to the same context. */
    for (int i = 0; i < 2; i++) {
        qtest_qmp_assert_success(qts, "{'execute':'object-add','arguments':"
                                "{'qom-type':'memory-backend-ram','id':'ram',"
                                "'size':134217728,'prealloc':true,"
                                "'prealloc-threads':2,"
                                "'prealloc-context':'tc'}}");
        qtest_qmp_assert_success(qts, "{'execute':'object-del',"
                                "'arguments':{'id':'ram'}}");
    }

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'thread-id'}}", path);
    g_assert_cmpint(qdict_get_int(reply, "return"), ==, tid);
    qobject_unref(reply);
    qtest_qmp_assert_success(qts, "{'execute':'object-del',"
                            "'arguments':{'id':'tc'}}");
    qtest_quit(qts);
}

static void test_cxl_bus_uids(void)
{
    QTestState *qts;
    QDict *hosts, *reply;
    QListEntry *entry;
    unsigned int seen = 0;

    if (!qtest_has_machine("q35") || !qtest_has_device("pxb-cxl")) {
        g_test_skip("Q35 CXL expander bridges are unavailable");
        return;
    }

    qts = qtest_init("-machine q35,cxl=on -nodefaults "
                     "-device pxb-cxl,id=cxl.0,bus=pcie.0,bus_nr=52 "
                     "-device pxb-cxl,id=cxl.1,bus=pcie.0,bus_nr=53 "
                     "-M cxl-fmw.0.targets.0=cxl.0,"
                     "cxl-fmw.0.targets.1=cxl.1,cxl-fmw.0.size=4G");

    /* The internal host bridges have dynamically assigned QOM paths. */
    hosts = qtest_qmp(qts, "{'execute':'qom-list','arguments':"
                      "{'path':'/machine/unattached'}}");
    g_assert_true(qdict_haskey(hosts, "return"));
    QLIST_FOREACH_ENTRY(qdict_get_qlist(hosts, "return"), entry) {
        QDict *prop = qobject_to(QDict, qlist_entry_obj(entry));
        g_autofree char *host_path = NULL;
        QListEntry *child;

        if (!strstart(qdict_get_str(prop, "type"), "child<", NULL)) {
            continue;
        }
        host_path = g_strdup_printf("/machine/unattached/%s",
                                    qdict_get_str(prop, "name"));
        reply = qtest_qmp(qts, "{'execute':'qom-list','arguments':"
                          "{'path':%s}}", host_path);
        g_assert_true(qdict_haskey(reply, "return"));

        QLIST_FOREACH_ENTRY(qdict_get_qlist(reply, "return"), child) {
            QDict *bus = qobject_to(QDict, qlist_entry_obj(child));
            const char *name = qdict_get_str(bus, "name");
            g_autofree char *bus_path = NULL;
            QDict *uid;
            unsigned int index;

            if (strcmp(qdict_get_str(bus, "type"), "child<pxb-cxl-bus>")) {
                continue;
            }
            g_assert_true(!strcmp(name, "cxl.0") || !strcmp(name, "cxl.1"));
            index = !strcmp(name, "cxl.1");
            bus_path = g_strdup_printf("%s/%s", host_path, name);
            g_assert_true(qtest_qom_get_bool(qts, bus_path, "realized"));
            uid = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                            "{'path':%s,'property':'acpi_uid'}}", bus_path);
            g_assert_true(qdict_haskey(uid, "return"));
            g_assert_cmpint(qdict_get_int(uid, "return"), ==, 52 + index);
            g_assert_false(seen & (1U << index));
            seen |= 1U << index;
            qobject_unref(uid);
        }
        qobject_unref(reply);
    }
    g_assert_cmphex(seen, ==, 3);
    qobject_unref(hosts);
    qtest_quit(qts);
}

static void test_qtest_chardev(void)
{
    const char *path = "/machine/qtest";
    const char *invalid_ids[] = { "", "missing-qtest-chardev" };
    QTestState *qts = qtest_init("-machine none");
    g_autofree char *original = NULL;
    QDict *reply;

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'chardev'}}", path);
    original = g_strdup(qdict_get_str(reply, "return"));
    g_assert_nonnull(original);
    g_assert_true(*original != '\0');
    qobject_unref(reply);

    for (size_t i = 0; i < ARRAY_SIZE(invalid_ids); i++) {
        g_autofree char *expected = g_strdup_printf(
            "Cannot find character device '%s'", invalid_ids[i]);

        reply = qtest_qmp_assert_failure_ref(qts,
            "{'execute':'object-add','arguments':"
            "{'qom-type':'qtest','id':'invalid-qtest',"
            "'chardev':%s}}", invalid_ids[i]);
        g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                        ==, expected);
        qobject_unref(reply);
    }

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':%s,'property':'chardev','value':''}}", path);
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(reply, "error"), "desc"),
                    ==, "Property 'chardev' can not be set now");
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':%s,'property':'chardev'}}", path);
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, original);
    qobject_unref(reply);

    qtest_qom_tests(qts);
    qtest_quit(qts);
}

static void test_qom_qtests(void)
{
    QTestState *qts;
    QDict *response;
    const char *properties[] = {
        "confidential-guest-support",
        "memory-encryption",
    };

    qts = qtest_initf("-machine none");

    /* Both names must round-trip an unset link without enabling CGS. */
    for (size_t i = 0; i < ARRAY_SIZE(properties); i++) {
        response = qtest_qmp(qts, "{'execute':'qom-get',"
                             "'arguments':{'path':'/machine',"
                             "'property':%s}}", properties[i]);
        g_assert_cmpstr(qdict_get_str(response, "return"), ==, "");
        qtest_qmp_assert_success(qts, "{'execute':'qom-set',"
                                 "'arguments':{'path':'/machine',"
                                 "'property':%s,'value':%s}}",
                                 properties[i],
                                 qdict_get_str(response, "return"));
        qobject_unref(response);
    }
    response = qtest_qmp(qts, "{'execute':'qom-get',"
                         "'arguments':{'path':'/machine',"
                         "'property':'confidential-guest-support'}}");
    g_assert_cmpstr(qdict_get_str(response, "return"), ==, "");
    qobject_unref(response);

    qtest_qom_tests(qts);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    char *v_env = getenv("V");

    if (v_env) {
        verbosity_level = atoi(v_env);
    }

    g_test_init(&argc, &argv, NULL);

    qtest_cb_for_every_machine(add_machine_test_case, g_test_quick());
    qtest_add_func("qom/qom-qtests", test_qom_qtests);
    qtest_add_func("qom/qtest-chardev", test_qtest_chardev);
    qtest_add_func("qom/cxl-bus-uids", test_cxl_bus_uids);
    qtest_add_func("qom/thread-context-lifecycle", test_thread_context_lifecycle);
    qtest_add_func("qom/colo-compare-defaults", test_colo_compare_defaults);
    qtest_add_func("qom/pc-dimm-size", test_pc_dimm_size);
    qtest_add_func("qom/nvdimm-label-size", test_nvdimm_label_size);
    qtest_add_func("qom/host-memory-size", test_host_memory_size);
    qtest_add_func("qom/host-numa-defaults", test_host_numa_defaults);
    qtest_add_func("qom/ipmi-bmc-link", test_ipmi_bmc_link);
    qtest_add_data_func("qom/pci-host-aperture/q35", "q35",
                        test_pci_host_aperture);
    qtest_add_data_func("qom/pci-host-aperture/pc", "pc",
                        test_pci_host_aperture);

    return g_test_run();
}
