/*
 * Device introspection test cases
 *
 * Copyright (c) 2015 Red Hat Inc.
 *
 * Authors:
 *  Markus Armbruster <armbru@redhat.com>,
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

/*
 * Covers QMP device-list-properties and HMP device_add help.  The generic
 * sweep primarily checks that QEMU survives; targeted cases also validate
 * user-facing property output where regressions have been found.
 */

#include "qemu/osdep.h"
#include <glib/gstdio.h>
#include "qobject/qstring.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include "libqtest.h"

const char common_args[] = "-nodefaults -machine none";

static QList *qom_list_types(QTestState * qts, const char *implements,
                             bool abstract)
{
    QDict *resp;
    QList *ret;
    QDict *args = qdict_new();

    qdict_put_bool(args, "abstract", abstract);
    if (implements) {
        qdict_put_str(args, "implements", implements);
    }
    resp = qtest_qmp(qts, "{'execute': 'qom-list-types', 'arguments': %p }",
                     args);
    g_assert(qdict_haskey(resp, "return"));
    ret = qdict_get_qlist(resp, "return");
    qobject_ref(ret);
    qobject_unref(resp);
    return ret;
}

/* Build a name -> ObjectTypeInfo index from a ObjectTypeInfo list */
static QDict *qom_type_index(QList *types)
{
    QDict *index = qdict_new();
    QListEntry *e;

    QLIST_FOREACH_ENTRY(types, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));
        const char *name = qdict_get_str(d, "name");
        qobject_ref(d);
        qdict_put(index, name, d);
    }
    return index;
}

/* Check if @parent is present in the parent chain of @type */
static bool qom_has_parent(QDict *index, const char *type, const char *parent)
{
    while (type) {
        QDict *d = qdict_get_qdict(index, type);
        const char *p = d && qdict_haskey(d, "parent") ?
                        qdict_get_str(d, "parent") :
                        NULL;

        if (!strcmp(type, parent)) {
            return true;
        }

        type = p;
    }

    return false;
}

/* Find an entry on a list returned by qom-list-types */
static QDict *type_list_find(QList *types, const char *name)
{
    QListEntry *e;

    QLIST_FOREACH_ENTRY(types, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));
        const char *ename = qdict_get_str(d, "name");
        if (!strcmp(ename, name)) {
            return d;
        }
    }

    return NULL;
}

static QList *device_type_list(QTestState *qts, bool abstract)
{
    return qom_list_types(qts, "device", abstract);
}

static bool property_list_has_name(QList *props, const char *name)
{
    QListEntry *e;

    QLIST_FOREACH_ENTRY(props, e) {
        QDict *prop = qobject_to(QDict, qlist_entry_obj(e));

        if (!strcmp(qdict_get_str(prop, "name"), name)) {
            return true;
        }
    }

    return false;
}

typedef struct IntrospectTiming {
    gint64 qmp_us;
    gint64 hmp_us;
    gint64 max_us;
    const char *slowest;
    unsigned int count;
} IntrospectTiming;

static void test_one_device(QTestState *qts, const char *type,
                            IntrospectTiming *timing)
{
    QDict *resp;
    char *help;
    g_autofree char *escaped = NULL;
    gint64 start, qmp_done, hmp_done;

    if (g_test_verbose() || qtest_verbose("introspect")) {
        g_test_message("Testing device '%s'", type);
    }

    start = g_get_monotonic_time();
    resp = qtest_qmp(qts, "{'execute': 'device-list-properties',"
                          " 'arguments': {'typename': %s}}",
               type);
    if (timing) {
        g_assert_nonnull(qdict_get_qlist(resp, "return"));
    }
    qobject_unref(resp);
    qmp_done = g_get_monotonic_time();

    if (strchr(type, ',')) {
        g_auto(GStrv) parts = g_strsplit(type, ",", -1);

        escaped = g_strjoinv(",,", parts);
    }

    help = qtest_hmp(qts, "device_add \"%s,help\"", escaped ?: type);
    g_free(help);
    hmp_done = g_get_monotonic_time();

    if (timing) {
        gint64 elapsed = hmp_done - start;

        timing->count++;
        timing->qmp_us += qmp_done - start;
        timing->hmp_us += hmp_done - qmp_done;
        if (elapsed > timing->max_us) {
            timing->max_us = elapsed;
            timing->slowest = type;
        }
        if (qtest_verbose("introspect")) {
            g_test_message("%s: QMP %.3f ms, HMP %.3f ms", type,
                           (qmp_done - start) / 1000.0,
                           (hmp_done - qmp_done) / 1000.0);
        }
    }
}

static void test_device_intro_settable_only(void)
{
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    static const char *const ati_types[] = {
        "ati-vga", "ati-rage128p", "ati-rv100",
    };
    QDict *resp;
    QList *props;
    char *help;
    size_t i;

    if (!type_list_find(types, "ati-vga")) {
        g_test_skip("ATI VGA is not available for this target");
        qobject_unref(types);
        qtest_quit(qts);
        return;
    }

    for (i = 0; i < ARRAY_SIZE(ati_types); i++) {
        const char *name = ati_types[i];

        g_assert_nonnull(type_list_find(types, name));
        resp = qtest_qmp(qts, "{'execute': 'device-list-properties',"
                              " 'arguments': {'typename': %s}}", name);
        g_assert_true(qdict_haskey(resp, "return"));
        props = qdict_get_qlist(resp, "return");

        g_assert_true(property_list_has_name(props, "vgamem_mb"));
        g_assert_false(property_list_has_name(props, "model"));
        g_assert_false(property_list_has_name(props, "x-device-id"));
        g_assert_false(property_list_has_name(props, "busnr"));
        g_assert_false(property_list_has_name(props, "edid"));
        g_assert_false(property_list_has_name(props, "sriov-pf"));

        help = qtest_hmp(qts, "device_add \"%s,help\"", name);
        g_assert_null(strstr(help, "model="));
        g_assert_null(strstr(help, "x-device-id="));
        g_assert_null(strstr(help, "busnr="));
        g_assert_null(strstr(help, "edid="));
        g_assert_null(strstr(help, "sriov-pf="));
        g_free(help);
        qobject_unref(resp);
    }

    qobject_unref(types);
    qtest_quit(qts);
}

static void test_balloon_property_aliases(void)
{
    static const char *const models[] = {
        "virtio-balloon-pci",
        "virtio-balloon-pci-transitional",
        "virtio-balloon-pci-non-transitional",
        "virtio-balloon-ccw",
    };
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    bool found = false;

    for (size_t i = 0; i < ARRAY_SIZE(models); i++) {
        QDict *reply;
        QList *props;

        if (!type_list_find(types, models[i])) {
            continue;
        }
        found = true;
        reply = qtest_qmp(qts, "{'execute':'device-list-properties',"
                          "'arguments':{'typename':%s}}", models[i]);
        g_assert_true(qdict_haskey(reply, "return"));
        props = qdict_get_qlist(reply, "return");
        g_assert_false(property_list_has_name(props, "guest-stats"));
        g_assert_true(property_list_has_name(props,
                                            "guest-stats-polling-interval"));
        qobject_unref(reply);

        reply = qtest_qmp(qts, "{'execute':'qom-list-properties',"
                          "'arguments':{'typename':%s}}", models[i]);
        g_assert_true(qdict_haskey(reply, "return"));
        props = qdict_get_qlist(reply, "return");
        g_assert_true(property_list_has_name(props, "guest-stats"));
        g_assert_true(property_list_has_name(props,
                                            "guest-stats-polling-interval"));
        qobject_unref(reply);
    }
    qobject_unref(types);
    qtest_quit(qts);
    if (!found) {
        g_test_skip("VirtIO balloon transport is unavailable");
    }
}

static void test_device_intro_list(void)
{
    QList *types;
    char *help;
    QTestState *qts;

    qts = qtest_init(common_args);

    types = device_type_list(qts, true);
    qobject_unref(types);

    help = qtest_hmp(qts, "device_add help");
    g_free(help);

    qtest_quit(qts);
}

static void assert_device_help_desc(const char *help,
                                    const char *name,
                                    const char *desc)
{
    g_autofree char *name_needle = g_strdup_printf("name \"%s\"", name);
    g_autofree char *desc_needle = g_strdup_printf(", desc \"%s\"", desc);
    const char *line = help;
    const char *line_end;
    size_t name_len = strlen(name_needle);

    if (g_test_verbose() || qtest_verbose("introspect")) {
        g_test_message("Checking device '%s', expected description '%s'",
                       name, desc);
    }
    while (*line && !(g_str_has_prefix(line, name_needle) &&
                      (line[name_len] == ',' || line[name_len] == '\n' ||
                       line[name_len] == '\0'))) {
        line = strchr(line, '\n');
        if (!line) {
            break;
        }
        line++;
    }
    if (!line || !*line) {
        g_error("Device '%s' missing from device help", name);
    }
    line_end = strchr(line, '\n');
    if (!line_end) {
        line_end = line + strlen(line);
    }
    if (!g_strstr_len(line, line_end - line, desc_needle)) {
        g_autofree char *actual = g_strndup(line, line_end - line);

        g_error("Device '%s': expected description '%s'; actual: %s",
                name, desc, actual);
    }
}

static void test_device_intro_display_descriptions(void)
{
    static const struct {
        const char *name;
        const char *desc;
    } devices[] = {
        { "att-kbd301",
          "AT&T 301 keyboard (Intel UPI-41; experimental I/O optional)" },
        { "att-kbd302",
          "AT&T 302 keyboard (Intel UPI-41; experimental I/O optional)" },
        { "ati-vga", "ATI Rage 128 Pro PCI VGA (legacy ati-vga name)" },
        { "ati-rage128p", "ATI Rage 128 Pro GL (PCI 1002:5046)" },
        { "ati-rv100", "ATI Radeon RV100 VE (PCI 1002:5159)" },
        { "cirrus-vga-generic",
          "Generic Cirrus Logic VGA (PCI default)" },
        { "cirrus-vga-generic-pci",
          "Generic Cirrus Logic PCI VGA" },
        { "cirrus-vga-generic-isa",
          "Generic Cirrus Logic ISA VGA" },
        { "gd5422",
          "Cirrus Logic CL-GD5422 ISA VGA" },
        { "gd5426",
          "Cirrus Logic CL-GD5426 ISA VGA" },
        { "gd5428",
          "Cirrus Logic CL-GD5428 ISA VGA" },
        { "gd5430-pci",
          "Cirrus Logic CL-GD5430 PCI VGA" },
        { "gd5430-vlb",
          "Cirrus Logic CL-GD5430 VLB VGA" },
        { "gd5446-pci",
          "Cirrus Logic CL-GD5446 PCI VGA" },
        { "gd5446a-pci",
          "Cirrus Logic CL-GD5446 Revision A PCI VGA" },
        { "gd5446b-pci",
          "Cirrus Logic CL-GD5446 Revision B PCI VGA" },
        { "sb16-generic", "Generic Sound Blaster 16 compatible (ISA, non-PnP)" },
        { "sb16-ct1740", "Creative Sound Blaster 16 CT1740 (experimental PCM and MIDI)" },
        { "sb16-ct1730", "Creative Sound Blaster 16 CT1730 (experimental PCM and MIDI)" },
        { "sb16-ct1750", "Creative Sound Blaster 16 MultiCD CT1750 (PCM and MIDI only)" },
        { "sb16-ct1770", "Creative Sound Blaster 16 SCSI-2 CT1770 (PCM and MIDI only)" },
        { "sb16-ct1790", "Creative Sound Blaster 16 Sony CT1790 (PCM and MIDI only)" },
        { "mpu401-uart-compat", "MPU-401 UART-compatible ISA MIDI interface" },
        { "intel-8041",
          "Intel 8041 UPI-41 controller (experimental polling ROM)" },
        { "intel-8741",
          "Intel 8741 UPI-41 controller (experimental polling ROM)" },
        { "isa-vga", "QEMU Standard VGA ISA controller" },
        { "sierra-falcon64",
          "Sierra Semiconductor Falcon/64 SC15064 PCI VGA controller" },
        { "VGA", "QEMU Standard VGA PCI controller" },
        { "virtio-vga", "VirtIO VGA graphics adapter" },
        { "vmware-svga", "VMware SVGA II PCI VGA controller" },
    };
    QTestState *qts = qtest_init(common_args);
    g_autofree char *help = qtest_hmp(qts, "device_add help");
    QList *types = device_type_list(qts, false);

    for (size_t i = 0; i < ARRAY_SIZE(devices); i++) {
        if (type_list_find(types, devices[i].name)) {
            assert_device_help_desc(help, devices[i].name, devices[i].desc);
        }
    }

    qobject_unref(types);
    qtest_quit(qts);
}

static void test_storage_controller_descriptions(void)
{
    static const struct {
        const char *name;
        const char *desc;
    } devices[] = {
        { "isa-ide", "Generic ISA IDE controller" },
        { "piix3-ide", "Intel 82371SB PIIX3 PCI IDE controller" },
        { "piix4-ide", "Intel 82371AB PIIX4 PCI IDE controller" },
        { "ich9-ahci", "Intel ICH9 PCI SATA AHCI controller" },
        { "cmd646-ide", "CMD Technology PCI-646 PCI IDE controller" },
        { "sii3112", "Silicon Image SiI3112A PCI SATA controller" },
        { "sysbus-ahci", "Generic system-bus AHCI SATA controller" },
        { "allwinner-ahci", "Allwinner AHCI SATA controller" },
        { "am53c974", "AMD Am53C974 PCI SCSI controller" },
        { "dc390", "Tekram DC-390 PCI SCSI adapter" },
        { "lsi53c895a", "LSI Logic 53C895A PCI SCSI controller" },
        { "lsi53c810", "NCR 53C810 PCI SCSI controller" },
        { "megasas", "LSI MegaRAID SAS 1078 PCI RAID controller" },
        { "megasas-gen2", "LSI MegaRAID SAS 2108 PCI RAID controller" },
        { "mptsas1068", "LSI Logic SAS1068 PCI SAS controller" },
        { "pvscsi", "VMware PVSCSI paravirtualized PCI SCSI controller" },
        { "isa-fdc", "Generic ISA floppy disk controller" },
        { "sysbus-fdc", "Generic system-bus floppy disk controller" },
        { "sun-fdtwo", "Sun FDTWO floppy disk controller" },
    };
    QTestState *qts = qtest_init(common_args);
    g_autofree char *help = qtest_hmp(qts, "info qdm");
    QList *types = device_type_list(qts, false);

    for (size_t i = 0; i < ARRAY_SIZE(devices); i++) {
        if (type_list_find(types, devices[i].name)) {
            assert_device_help_desc(help, devices[i].name, devices[i].desc);
        }
    }

    qobject_unref(types);
    qtest_quit(qts);
}

static void test_device_help_cli(void)
{
    g_autofree char *binary = g_strdup(qtest_qemu_binary("QTEST_QEMU_BINARY"));
    char device_arg[] = "-device";
    char help_arg[] = "help";
    char text_help_arg[] = "help,window=off";
    char *args[] = { binary, device_arg, help_arg, NULL };
    g_autofree char *plain = NULL;
    g_autofree char *explicit_text = NULL;
    g_autoptr(GError) err = NULL;
    int status;

    g_assert_true(g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH,
                               NULL, NULL, &plain, NULL, &status, &err));
    g_assert_no_error(err);
    g_assert_true(g_spawn_check_wait_status(status, &err));
    g_assert_no_error(err);
    g_assert_nonnull(strstr(plain, " devices:\n"));
    g_assert_nonnull(strstr(plain, "name \""));

    args[2] = text_help_arg;
    g_assert_true(g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH,
                               NULL, NULL, &explicit_text, NULL,
                               &status, &err));
    g_assert_no_error(err);
    g_assert_true(g_spawn_check_wait_status(status, &err));
    g_assert_no_error(err);
    g_assert_cmpstr(plain, ==, explicit_text);

    if (g_str_equal(qtest_get_arch(), "i386") ||
        g_str_equal(qtest_get_arch(), "x86_64")) {
        QTestState *qts = qtest_init(common_args);
        QList *cpus = qom_list_types(qts, "cpu", false);
        QListEntry *e;
        g_autofree char *monitor_help = qtest_hmp(qts, "device_add help");
        g_autofree char *inventory = qtest_hmp(qts, "info qdm");

        g_assert_nonnull(strstr(plain, "CPU models: use -cpu help and -smp."));
        g_assert_nonnull(strstr(monitor_help, "CPU models: use -cpu help"));
        g_assert_nonnull(strstr(inventory, "CPU devices:"));
        QLIST_FOREACH_ENTRY(cpus, e) {
            QDict *cpu = qobject_to(QDict, qlist_entry_obj(e));
            g_autofree char *needle =
                g_strdup_printf("name \"%s\"", qdict_get_str(cpu, "name"));

            g_assert_null(strstr(plain, needle));
            g_assert_null(strstr(monitor_help, needle));
        }
        qobject_unref(cpus);
        qtest_quit(qts);
    }
}

static void test_cga_selector(void)
{
    g_autofree char *binary = g_strdup(qtest_qemu_binary("QTEST_QEMU_BINARY"));
    static const struct {
        const char *options[5];
        const char *diagnostic;
    } invalid[] = {
        { { "-cga", "ibm", NULL }, "unsupported CGA model" },
        { { "-cga", "compat", "-vga", "std", NULL },
          "-cga and -vga are mutually exclusive" },
        { { "-vga", "std", "-cga", "compat", NULL },
          "-cga and -vga are mutually exclusive" },
    };
    char *help_args[] = { binary, "-cga", "help", NULL };
    g_autofree char *help = NULL;
    g_autoptr(GError) err = NULL;
    int status;

    if (!g_str_equal(qtest_get_arch(), "i386") &&
        !g_str_equal(qtest_get_arch(), "x86_64")) {
        g_test_skip("CGA selector is x86 only");
        return;
    }

    g_assert_true(g_spawn_sync(NULL, help_args, NULL, G_SPAWN_SEARCH_PATH,
                               NULL, NULL, &help, NULL, &status, &err));
    g_assert_no_error(err);
    g_assert_true(g_spawn_check_wait_status(status, &err));
    g_assert_no_error(err);
    g_assert_nonnull(strstr(help, "compat"));
    g_assert_nonnull(strstr(help, "none"));
    g_assert_nonnull(strstr(help, "Native IBM CGA is not yet implemented"));

    for (unsigned int i = 0; i < ARRAY_SIZE(invalid); i++) {
        char *args[6] = { binary };
        g_autofree char *diagnostic = NULL;

        for (unsigned int j = 0; invalid[i].options[j]; j++) {
            args[j + 1] = (char *)invalid[i].options[j];
        }
        g_assert_true(g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH,
                                   NULL, NULL, NULL, &diagnostic,
                                   &status, &err));
        g_assert_no_error(err);
        g_assert_false(g_spawn_check_wait_status(status, &err));
        g_clear_error(&err);
        g_assert_nonnull(strstr(diagnostic, invalid[i].diagnostic));
    }

    if (qtest_has_machine("pc") && qtest_has_device("VGA")) {
        QTestState *qts = qtest_init("-M pc -nodefaults -cga compat");
        g_autofree char *tree = qtest_hmp(qts, "info qtree");

        g_assert_nonnull(strstr(tree, "dev: VGA,"));
        qtest_quit(qts);

        qts = qtest_init("-M pc -nodefaults -cga none");
        g_clear_pointer(&tree, g_free);
        tree = qtest_hmp(qts, "info qtree");
        g_assert_null(strstr(tree, "dev: VGA,"));
        g_assert_null(strstr(tree, "dev: gd5446-pci,"));
        qtest_quit(qts);
    }
}

static void test_generic_device_types(void)
{
    static const struct {
        const char *type;
        const char *old_type;
        const char *args;
    } models[] = {
        { "cirrus-vga-generic", "cirrus-vga", "-vga none" },
        { "cirrus-vga-generic-isa", "isa-cirrus-vga-generic", "-vga none" },
        { "cirrus-vga-generic-pci", NULL, "-vga none" },
        { "gd5428", "isa-cirrus-gd5428", "-vga none" },
        { "sb16-generic", NULL, "-audiodev none,id=snd" },
    };
    static const char *const retired_types[] = {
        "isa-cirrus-vga", "isa-cirrus-gd5422", "isa-cirrus-gd5426",
        "cirrus-gd5430-pci", "cirrus-gd5430-vlb", "cirrus-gd5446-pci",
        "gd5428-pci",
    };
    static const char *const retired_aliases[] = {
        "ac97", "ahci", "e1000-82540em", "motorola-mc146818",
    };
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    g_autofree char *help = qtest_hmp(qts, "device_add help");

    for (size_t i = 0; i < ARRAY_SIZE(models); i++) {
        g_autofree char *needle = NULL;
        g_autofree char *old_help = NULL;
        const char *line;
        const char *end;

        if (models[i].old_type) {
            g_assert_null(type_list_find(types, models[i].old_type));
        }
        if (!type_list_find(types, models[i].type)) {
            continue;
        }
        needle = g_strdup_printf("name \"%s\"", models[i].type);
        line = strstr(help, needle);
        g_assert_nonnull(line);
        end = strchr(line, '\n');
        g_assert_nonnull(end);
        g_assert_null(g_strstr_len(line, end - line, "alias \""));
        if (models[i].old_type) {
            old_help = qtest_hmp(qts, "device_add \"%s,help\"",
                                 models[i].old_type);
            g_assert_null(strstr(old_help, " options:"));
        } else if (!strcmp(models[i].type, "sb16-generic")) {
            g_autofree char *canonical_help = NULL;
            g_autofree char *alias_help = NULL;
            const char *ct1740 = strstr(help, "name \"sb16-ct1740\"");
            const char *line_end;

            g_assert_nonnull(type_list_find(types, "sb16-ct1740"));
            g_assert_null(type_list_find(types, "sb16"));
            g_assert_nonnull(ct1740);
            line_end = strchr(ct1740, '\n');
            g_assert_nonnull(line_end);
            g_assert_nonnull(g_strstr_len(ct1740, line_end - ct1740,
                                          "alias \"sb16\""));
            canonical_help = qtest_hmp(qts, "device_add sb16-ct1740,help");
            alias_help = qtest_hmp(qts, "device_add sb16,help");
            g_assert_nonnull(strstr(canonical_help, "sb16-ct1740 options:"));
            g_assert_cmpstr(alias_help, ==, canonical_help);
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(retired_types); i++) {
        g_assert_null(type_list_find(types, retired_types[i]));
    }
    for (size_t i = 0; i < ARRAY_SIZE(retired_aliases); i++) {
        g_autofree char *needle =
            g_strdup_printf("alias \"%s\"", retired_aliases[i]);

        g_assert_null(strstr(help, needle));
    }
    qobject_unref(types);
    qtest_quit(qts);

    if (!qtest_has_machine("pc")) {
        return;
    }
    for (size_t i = 0; i < ARRAY_SIZE(models); i++) {
        const char *audio = !strcmp(models[i].type, "sb16-generic")
                            ? ",audiodev=snd" : "";
        g_autofree char *tree = NULL;
        g_autofree char *expected = NULL;

        if (!qtest_has_device(models[i].type)) {
            continue;
        }
        qts = qtest_initf("-M pc -nodefaults %s -device %s,id=model%s",
                          models[i].args, models[i].type, audio);
        g_assert_true(qtest_qom_get_bool(qts,
                      "/machine/peripheral/model", "realized"));
        if (*audio) {
            QDict *reply;
            const char *const invalid_ids[] = { "", "missing-test-backend" };

            for (size_t j = 0; j < ARRAY_SIZE(invalid_ids); j++) {
                reply = qtest_qmp_assert_failure_ref(qts,
                    "{'execute':'qom-set','arguments':"
                    "{'path':'/machine/peripheral/model',"
                    "'property':'audiodev','value':%s}}", invalid_ids[j]);
                qobject_unref(reply);
            }
            reply = qtest_qmp(qts,
                "{'execute':'qom-get','arguments':"
                "{'path':'/machine/peripheral/model','property':'audiodev'}}");
            g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "snd");
            qobject_unref(reply);
        }
        tree = qtest_hmp(qts, "info qtree");
        expected = g_strdup_printf("dev: %s,", models[i].type);
        g_assert_nonnull(strstr(tree, expected));
        qtest_quit(qts);
    }
}

static void test_netdev_binding(void)
{
    static const struct {
        const char *path;
        const char *backend;
    } nics[] = {
        { "/machine/peripheral/empty", "" },
        { "/machine/peripheral/omitted", "" },
        { "/machine/peripheral/bound", "net0" },
    };
    QTestState *qts;
    QDict *reply;

    if (!qtest_has_machine("pc") || !qtest_has_device("rtl8139")) {
        g_test_skip("RTL8139 on PC is unavailable");
        return;
    }

    qts = qtest_init("-M pc -nodefaults "
                     "-netdev hubport,id=net0,hubid=0 "
                     "-device rtl8139,id=empty,netdev=,romfile= "
                     "-device rtl8139,id=omitted,romfile= "
                     "-device rtl8139,id=bound,netdev=net0,romfile=");

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'device_add','arguments':"
        "{'driver':'rtl8139','id':'missing','romfile':'',"
        "'netdev':'missing-test-backend'}}");
    qobject_unref(reply);

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'device_add','arguments':"
        "{'driver':'rtl8139','id':'duplicate','romfile':'','netdev':'net0'}}");
    qobject_unref(reply);

    reply = qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':"
        "{'path':'/machine/peripheral/bound','property':'netdev','value':''}}");
    qobject_unref(reply);

    for (size_t i = 0; i < ARRAY_SIZE(nics); i++) {
        g_assert_true(qtest_qom_get_bool(qts, nics[i].path, "realized"));
        reply = qtest_qmp(qts,
            "{'execute':'qom-get','arguments':"
            "{'path':%s,'property':'netdev'}}", nics[i].path);
        g_assert_cmpstr(qdict_get_str(reply, "return"), ==, nics[i].backend);
        qobject_unref(reply);
    }
    qtest_quit(qts);
}

static void test_att_kbd301_controller(void)
{
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    bool supported = type_list_find(types, "att-kbd301") != NULL;
    const char *parent = "/machine/peripheral/kbd301";
    const char *child = "/machine/peripheral/kbd301/controller";

    if (supported) {
        g_assert_nonnull(type_list_find(types, "intel-8741"));
    }
    qobject_unref(types);
    qtest_quit(qts);

    if (!supported) {
        g_test_skip("AT&T 301 keyboard is not built for this target");
        return;
    }

    qts = qtest_init("-machine none -nodefaults "
                     "-device att-kbd301,id=kbd301");
    g_assert_true(qtest_qom_get_bool(qts, parent, "realized"));
    g_assert_true(qtest_qom_get_bool(qts, child, "realized"));
    g_assert_true(qtest_qom_get_bool(qts, child, "keyboard-attached"));
    qtest_quit(qts);

    if (qtest_has_machine("pc")) {
        qts = qtest_init("-machine pc -nodefaults "
                         "-device att-kbd301,id=kbd301");
        g_assert_true(qtest_qom_get_bool(qts, parent, "realized"));
        g_assert_true(qtest_qom_get_bool(qts, child, "realized"));
        g_assert_true(qtest_qom_get_bool(qts, child, "keyboard-attached"));
        qtest_quit(qts);
    }
}


static void test_att_kbd301_io(void)
{
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    bool supported = type_list_find(types, "att-kbd301") != NULL;

    qobject_unref(types);
    qtest_quit(qts);
    if (!supported) {
        g_test_skip("AT&T 301 keyboard is unavailable");
        return;
    }

    qts = qtest_init("-machine none -nodefaults "
                     "-device att-kbd301,id=kbd,io=on");
    g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                      "irq1-connected"));
    g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                     "host-input-enabled"));
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_qmp_assert_success(qts, "{'execute':'cont'}");
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'key','data':{'down':true,"
        "'key':{'type':'qcode','data':'a'}}},"
        "{'type':'key','data':{'down':false,"
        "'key':{'type':'qcode','data':'a'}}}]}}");
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x01);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x1e);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x01);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x9e);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);

    /* The unimplemented firmware must not consume a latched command. */
    qtest_outb(qts, 0x64, 0x37);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x0a);
    qtest_outb(qts, 0x60, 0x55);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x0a);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);

    qtest_qmp_assert_success(qts, "{'execute':'cont'}");
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'key','data':{'down':true,"
        "'key':{'type':'qcode','data':'a'}}},"
        "{'type':'key','data':{'down':false,"
        "'key':{'type':'qcode','data':'a'}}}]}}");
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x01);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_quit(qts);

    qts = qtest_init("-machine none -nodefaults "
                     "-device intel-8041,id=upi "
                     "-device att-kbd301,id=kbd,controller-id=upi,io=on");
    g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                      "irq1-connected"));
    g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                     "host-input-enabled"));
    qtest_outb(qts, 0x60, 0x51);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x02);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_quit(qts);
}

static void test_att_kbd302_controller(void)
{
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    bool supported = type_list_find(types, "att-kbd302") != NULL;
    const char *parent = "/machine/peripheral/kbd302";
    const char *child = "/machine/peripheral/kbd302/controller";

    if (supported) {
        g_assert_nonnull(type_list_find(types, "intel-8741"));
    }
    qobject_unref(types);
    qtest_quit(qts);

    if (!supported) {
        g_test_skip("AT&T 302 keyboard is not built for this target");
        return;
    }

    qts = qtest_init("-machine none -nodefaults "
                     "-device att-kbd302,id=kbd302");
    g_assert_true(qtest_qom_get_bool(qts, parent, "realized"));
    g_assert_true(qtest_qom_get_bool(qts, child, "realized"));
    g_assert_true(qtest_qom_get_bool(qts, child, "keyboard-attached"));
    qtest_quit(qts);

    if (qtest_has_machine("pc")) {
        qts = qtest_init("-machine pc -nodefaults "
                         "-device att-kbd302,id=kbd302");
        g_assert_true(qtest_qom_get_bool(qts, parent, "realized"));
        g_assert_true(qtest_qom_get_bool(qts, child, "realized"));
        g_assert_true(qtest_qom_get_bool(qts, child, "keyboard-attached"));
        qtest_quit(qts);
    }
}

static void test_att_kbd302_io(void)
{
    QTestState *qts = qtest_init(common_args);
    QList *types = device_type_list(qts, false);
    bool supported = type_list_find(types, "att-kbd302") != NULL;

    qobject_unref(types);
    qtest_quit(qts);
    if (!supported) {
        g_test_skip("AT&T 302 keyboard is unavailable");
        return;
    }

    qts = qtest_init("-machine none -nodefaults "
                     "-device att-kbd302,id=kbd,io=on");
    g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                      "irq1-connected"));
    g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                     "host-input-enabled"));
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_outb(qts, 0x64, 0x37);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x0a);
    qtest_outb(qts, 0x60, 0x55);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x0a);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_quit(qts);

    qts = qtest_init("-machine none -nodefaults "
                     "-device intel-8041,id=upi "
                     "-device att-kbd302,id=kbd,controller-id=upi,io=on");
    g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                      "irq1-connected"));
    g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                     "host-input-enabled"));
    qtest_outb(qts, 0x60, 0x51);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x02);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
    qtest_quit(qts);
}

static void test_att_keyboard_isa_irq(void)
{
    static const char *const machines[] = { "pc", "q35" };
    static const char *const models[] = { "att-kbd301", "att-kbd302" };
    bool found = false;

    for (size_t i = 0; i < ARRAY_SIZE(machines); i++) {
        if (!qtest_has_machine(machines[i])) {
            continue;
        }
        for (size_t j = 0; j < ARRAY_SIZE(models); j++) {
            QTestState *qts;

            if (!qtest_has_device(models[j])) {
                continue;
            }
            found = true;
            qts = qtest_initf("-machine %s,i8042=off,vmport=off "
                              "-nodefaults -device %s,id=kbd,io=on",
                              machines[i], models[j]);
            g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                             "irq1-connected"));
            qtest_irq_intercept_in(qts, "ioapic");
            g_assert_false(qtest_get_irq(qts, 1));
            qtest_qmp_assert_success(qts, "{'execute':'cont'}");
            qtest_qmp_assert_success(qts,
                "{'execute':'input-send-event','arguments':{'events':["
                "{'type':'key','data':{'down':true,"
                "'key':{'type':'qcode','data':'a'}}}]}}");
            g_assert_true(qtest_get_irq(qts, 1));
            g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x1e);
            g_assert_false(qtest_get_irq(qts, 1));

            qtest_qmp_assert_success(qts,
                "{'execute':'input-send-event','arguments':{'events':["
                "{'type':'key','data':{'down':false,"
                "'key':{'type':'qcode','data':'a'}}}]}}");
            g_assert_true(qtest_get_irq(qts, 1));
            g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x9e);
            g_assert_false(qtest_get_irq(qts, 1));
            qtest_quit(qts);
        }
    }
    if (!found) {
        g_test_skip("AT&T keyboard with PC ISA IRQ routing is unavailable");
    }
}

static void test_articia_isa_serial(void)
{
    QTestState *qts;
    /* AmigaOne maps Articia's PCI I/O aperture at 0xfe000000. */
    const uint64_t scratch = 0xfe0003ff;

    if (!qtest_has_machine("amigaone")) {
        g_test_skip("AmigaOne machine unavailable");
        return;
    }

    qts = qtest_init("-machine amigaone -nodefaults -serial null");
    /* The onboard VIA UART must decode COM1 inside the bridge aperture. */
    qtest_writeb(qts, scratch, 0x5a);
    g_assert_cmphex(qtest_readb(qts, scratch), ==, 0x5a);
    qtest_writeb(qts, scratch, 0xa5);
    g_assert_cmphex(qtest_readb(qts, scratch), ==, 0xa5);
    qtest_quit(qts);
}

static void test_raven_isa_serial(void)
{
    QTestState *qts;
    const uint64_t scratch = 0x800003ff;

    if (!qtest_has_machine("40p") || !qtest_has_device("isa-serial")) {
        g_test_skip("Raven PReP machine or ISA serial unavailable");
        return;
    }

    qts = qtest_init("-machine 40p -nodefaults -serial none "
                     "-chardev null,id=uart "
                     "-device isa-serial,index=0,chardev=uart");
    /* Raven's forwarding aperture must not hide the local ISA UART. */
    qtest_writeb(qts, scratch, 0x5a);
    g_assert_cmphex(qtest_readb(qts, scratch), ==, 0x5a);
    qtest_writeb(qts, scratch, 0xa5);
    g_assert_cmphex(qtest_readb(qts, scratch), ==, 0xa5);
    qtest_quit(qts);
}

static void test_pnv_missing_chip(void)
{
    g_autofree char *binary = g_strdup(qtest_qemu_binary("QTEST_QEMU_BINARY"));
    g_autofree char *stderr_text = NULL;
    g_autoptr(GError) err = NULL;
    char machine[] = "-machine";
    char none[] = "none";
    char nodefaults[] = "-nodefaults";
    char display[] = "-display";
    char accel[] = "-accel";
    char qtest[] = "qtest";
    char device[] = "-device";
    char model[] = "pnv-nmmu";
    char invalid[] = "nonexistent-pnv-test-device";
    char *args[] = {
        binary, machine, none, nodefaults, display, none, accel, qtest,
        device, model, device, invalid, NULL,
    };
    int status;

    if (!qtest_has_device(model)) {
        g_test_skip("PowerNV nest MMU is unavailable");
        return;
    }

    g_assert_true(g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH,
                               NULL, NULL, NULL, &stderr_text, &status, &err));
    g_assert_no_error(err);
    g_assert_false(g_spawn_check_wait_status(status, &err));
    g_assert_error(err, G_SPAWN_EXIT_ERROR, 1);
    g_assert_nonnull(strstr(stderr_text,
                            "PowerNV nest MMU requires a chip link"));
}

static void test_att_keyboard_io_collision(void)
{
    static const char *const models[] = { "att-kbd301", "att-kbd302" };

    if (!qtest_has_device(models[0]) || !qtest_has_device(models[1])) {
        g_test_skip("Both AT&T keyboard models are required");
        return;
    }

    for (size_t i = 0; i < ARRAY_SIZE(models); i++) {
        g_autofree char *binary =
            g_strdup(qtest_qemu_binary("QTEST_QEMU_BINARY"));
        g_autofree char *first =
            g_strdup_printf("%s,id=first,io=on", models[i]);
        g_autofree char *second =
            g_strdup_printf("%s,id=second,io=on", models[1 - i]);
        g_autofree char *expected =
            g_strdup_printf("I/O port 0x60 is already in use by %s-data",
                            models[i]);
        g_autofree char *stderr_text = NULL;
        g_autoptr(GError) err = NULL;
        char machine[] = "-machine";
        char none[] = "none";
        char nodefaults[] = "-nodefaults";
        char display[] = "-display";
        char accel[] = "-accel";
        char qtest[] = "qtest";
        char device[] = "-device";
        char invalid[] = "nonexistent-att-keyboard-test";
        char *args[] = {
            binary, machine, none, nodefaults, display, none, accel, qtest,
            device, first, device, second, device, invalid, NULL,
        };
        int status;

        /* The final invalid device prevents a hang if overlap is accepted. */
        g_assert_true(g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH,
                                   NULL, NULL, NULL, &stderr_text,
                                   &status, &err));
        g_assert_no_error(err);
        g_assert_false(g_spawn_check_wait_status(status, &err));
        g_assert_nonnull(strstr(stderr_text, expected));
    }
}

static void test_att_keyboard_required_firmware(void)
{
    static const struct {
        const char *model;
        const char *controller;
        const char *diagnostic;
    } cases[] = {
        { "att-kbd301", NULL, "AT&T 301 requires a controller ROM" },
        { "att-kbd302", NULL, "AT&T 302 requires a controller ROM" },
        { "att-kbd302", "intel-8741,id=upi",
          "AT&T 302 requires a controller ROM" },
    };
    bool found = false;

    for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
        g_autofree char *binary =
            g_strdup(qtest_qemu_binary("QTEST_QEMU_BINARY"));
        g_autofree char *model = g_strdup_printf(
            "%s,id=kbd,io=on,require-controller-firmware=on%s",
            cases[i].model, cases[i].controller ? ",controller-id=upi" : "");
        g_autofree char *stderr_text = NULL;
        g_autoptr(GError) err = NULL;
        g_autofree char *controller = g_strdup(cases[i].controller);
        char machine[] = "-machine";
        char none[] = "none";
        char nodefaults[] = "-nodefaults";
        char display[] = "-display";
        char accel[] = "-accel";
        char qtest[] = "qtest";
        char device[] = "-device";
        char invalid[] = "nonexistent-att-keyboard-test";
        char *args[16] = {
            binary, machine, none, nodefaults, display, none, accel, qtest,
        };
        int status;
        size_t n = 8;

        if (!qtest_has_device(cases[i].model) ||
            (cases[i].controller && !qtest_has_device("intel-8741"))) {
            continue;
        }
        found = true;
        if (controller) {
            args[n++] = device;
            args[n++] = controller;
        }
        args[n++] = device;
        args[n++] = model;
        /* Ensure the process exits even if the required check regresses. */
        args[n++] = device;
        args[n++] = invalid;
        args[n] = NULL;
        g_assert_true(g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH,
                                   NULL, NULL, NULL, &stderr_text,
                                   &status, &err));
        g_assert_no_error(err);
        g_assert_false(g_spawn_check_wait_status(status, &err));
        g_assert_nonnull(strstr(stderr_text, cases[i].diagnostic));
    }
    if (!found) {
        g_test_skip("AT&T UPI-41 keyboard models unavailable");
    }
}

static void test_att_keyboard_firmware(void)
{
    static const struct {
        const char *controller;
        const char *keyboard;
    } cases[] = {
        { "intel-8041", "att-kbd301" },
        { "intel-8741", "att-kbd302" },
    };
    /* IN A,DBB; INC A; CLR F1; OUT DBB,A; JMP 0. */
    uint8_t rom[1024] = { 0x22, 0x17, 0xa5, 0x02, 0x04, 0x00 };
    g_autofree char *filename = NULL;
    g_autofree char *quoted = NULL;
    g_autofree char *dirname = NULL;
    g_autofree char *basename = NULL;
    g_autofree char *quoted_dir = NULL;
    g_autofree char *quoted_name = NULL;
    g_autoptr(GError) err = NULL;
    const char *path = "/machine/peripheral/upi";
    const char *private_path = "/machine/peripheral/kbd/controller";
    int fd;
    bool found = false;

    fd = g_file_open_tmp("qtest-upi41-XXXXXX", &filename, &err);
    g_assert_no_error(err);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(filename, (const char *)rom,
                                      sizeof(rom), &err));
    g_assert_no_error(err);
    quoted = g_shell_quote(filename);
    dirname = g_path_get_dirname(filename);
    basename = g_path_get_basename(filename);
    quoted_dir = g_shell_quote(dirname);
    quoted_name = g_shell_quote(basename);

    for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
        QTestState *qts;

        if (!qtest_has_device(cases[i].keyboard) ||
            !qtest_has_device(cases[i].controller)) {
            continue;
        }
        found = true;
        qts = qtest_initf("%s -L %s -device %s,id=upi,firmware=%s "
                          "-device %s,id=kbd,controller-id=upi,io=on,"
                          "require-controller-firmware=on",
                          common_args, quoted_dir, cases[i].controller,
                          i == 0 ? quoted : quoted_name, cases[i].keyboard);
        g_assert_true(qtest_qom_get_bool(qts, path, "firmware-loaded"));
        g_assert_false(qtest_qom_get_bool(qts, path, "firmware-fault"));
        g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                          "host-input-enabled"));
        g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
        qtest_outb(qts, 0x64, 0x37);
        g_assert_cmphex(qtest_inb(qts, 0x64), ==, 1);
        g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x38);
        g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
        qtest_outb(qts, 0x60, 0xff);
        g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0);
        qtest_outb(qts, 0x64, 0x20);
        qtest_system_reset(qts);
        g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
        g_assert_true(qtest_qom_get_bool(qts, path, "firmware-loaded"));
        qtest_outb(qts, 0x64, 0x41);
        g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x42);
        g_assert_false(qtest_qom_get_bool(qts, path, "firmware-fault"));
        qtest_quit(qts);

        qts = qtest_initf("%s -L %s -device %s,id=kbd,io=on,"
                          "require-controller-firmware=on,"
                          "controller-firmware=%s",
                          common_args, quoted_dir, cases[i].keyboard,
                          i == 0 ? quoted : quoted_name);
        g_assert_true(qtest_qom_get_bool(qts, private_path, "firmware-loaded"));
        g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                          "host-input-enabled"));
        qtest_outb(qts, 0x64, 0x37);
        g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0x38);
        qtest_system_reset(qts);
        g_assert_false(qtest_qom_get_bool(qts, private_path, "firmware-fault"));
        qtest_quit(qts);
    }

    g_assert_cmpint(g_unlink(filename), ==, 0);
    if (!found) {
        g_test_skip("AT&T UPI-41 keyboard models unavailable");
    }
}

/*
 * Intel manual 9800255D, Appendix A: opcode 01h is undefined on the
 * original UPI-41. Verify the fault and reset independently of valid ROMs.
 */
static void test_att_keyboard_firmware_fault(void)
{
    uint8_t rom[1024] = { 0x01 };
    g_autofree char *filename = NULL;
    g_autofree char *quoted = NULL;
    g_autoptr(GError) err = NULL;
    const char *path = "/machine/peripheral/upi";
    QTestState *qts;
    int fd;

    if (!g_test_subprocess()) {
        if (!qtest_has_device("intel-8041") ||
            !qtest_has_device("att-kbd301")) {
            g_test_skip("AT&T 301 UPI-41 models unavailable");
            return;
        }
#ifndef _WIN32
        /* Capture the intentional warning; preserve stderr on failure. */
        g_test_trap_subprocess(NULL, 60 * G_TIME_SPAN_SECOND, 0);
        g_test_trap_assert_passed();
        g_test_trap_assert_stderr("*intel-8041 firmware stopped at PC 0x000: "
                                  "unsupported opcode 0x01*");
        g_test_message("Intel 8041 undefined-opcode fault and reset verified");
        return;
#else
        /* The Windows qtest launcher does not inherit redirected handles. */
        g_test_message("Intel 8041 negative ROM test: expect opcode 0x01 "
                       "warning at PC 0x000");
#endif
    }

    fd = g_file_open_tmp("qtest-upi41-fault-XXXXXX", &filename, &err);
    g_assert_no_error(err);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(filename, (const char *)rom,
                                      sizeof(rom), &err));
    g_assert_no_error(err);
    quoted = g_shell_quote(filename);
    qts = qtest_initf("%s -device intel-8041,id=upi,firmware=%s "
                      "-device att-kbd301,id=kbd,controller-id=upi,io=on",
                      common_args, quoted);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0);
    g_assert_true(qtest_qom_get_bool(qts, path, "firmware-fault"));
    qtest_outb(qts, 0x64, 0x37);
    g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0x0a);
    qtest_system_reset(qts);
    g_assert_false(qtest_qom_get_bool(qts, path, "firmware-fault"));
    qtest_quit(qts);
    g_assert_cmpint(g_unlink(filename), ==, 0);
}

static void test_att_keyboard_explicit_controller(void)
{
    static const char *const args[] = {
        "-device intel-8741,id=upi -device att-kbd302,id=kbd",
        "-device att-kbd302,id=kbd -device intel-8741,id=upi",
        "-device att-kbd301,id=kbd -device intel-8741,id=upi",
        "-device att-kbd302,id=kbd,controller-id=upi "
        "-device intel-8741,id=other -device intel-8741,id=upi",
        "-device att-kbd302,id=kbd "
        "-device '{\"driver\":\"intel-8741\",\"id\":\"upi\"}'",
        "-device intel-8041,id=upi -device att-kbd302,id=kbd",
        "-device att-kbd302,id=kbd -device intel-8041,id=upi",
        "-device att-kbd301,id=kbd -device intel-8041,id=upi",
        "-device att-kbd302,id=kbd,controller-id=upi "
        "-device intel-8741,id=other -device intel-8041,id=upi",
        "-device intel-8041,id=upi -device att-kbd301,id=kbd,io=off",
        "-device intel-8041,id=upi -device att-kbd302,id=kbd,io=off",
    };
    gint64 discovery_start = g_get_monotonic_time();
    gint64 discovery_us, startup_us = 0, checks_us = 0, shutdown_us = 0;
    QTestState *qts;

    if (!qtest_has_device("att-kbd302")) {
        g_test_skip("AT&T keyboards are not built for this target");
        return;
    }

    discovery_us = g_get_monotonic_time() - discovery_start;
    for (unsigned int i = 0; i < ARRAY_SIZE(args); i++) {
        g_autofree char *cmd = g_strdup_printf("%s %s", common_args, args[i]);
        QDict *reply;
        gint64 start = g_get_monotonic_time();
        gint64 started, checked;

        qts = qtest_init(cmd);
        started = g_get_monotonic_time();
        g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                        "realized"));
        g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/kbd",
                                         "io"));
        g_assert_cmphex(qtest_inb(qts, 0x60), ==, 0xff);
        g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0xff);
        qtest_outb(qts, 0x64, 0x37);
        g_assert_cmphex(qtest_inb(qts, 0x64), ==, 0xff);
        g_assert_true(qtest_qom_get_bool(qts, "/machine/peripheral/upi",
                                        "keyboard-attached"));
        reply = qtest_qmp(qts,
            "{'execute':'qom-get','arguments':"
            "{'path':'/machine/peripheral/kbd','property':'active-controller'}}");
        g_assert_true(qdict_haskey(reply, "return"));
        g_assert_cmpstr(qdict_get_str(reply, "return"), ==,
                        "/machine/peripheral/upi");
        qobject_unref(reply);
        reply = qtest_qmp_assert_failure_ref(qts,
            "{'execute':'qom-get','arguments':"
            "{'path':'/machine/peripheral/kbd/controller','property':'realized'}}");
        qobject_unref(reply);
        reply = qtest_qmp(qts,
            "{'execute':'qom-get','arguments':"
            "{'path':'/machine/peripheral/upi',"
            "'property':'program-memory-type'}}");
        g_assert_true(qdict_haskey(reply, "return"));
        g_assert_cmpstr(qdict_get_str(reply, "return"), ==,
                        i < 5 ? "eprom" : "mask-rom");
        qobject_unref(reply);
        if (i == 3 || i == 8) {
            g_assert_false(qtest_qom_get_bool(qts, "/machine/peripheral/other",
                                             "keyboard-attached"));
        }
        checked = g_get_monotonic_time();
        qtest_quit(qts);
        startup_us += started - start;
        checks_us += checked - started;
        shutdown_us += g_get_monotonic_time() - checked;
    }

    g_test_message("Explicit controllers: %zu cases; discovery %.3f ms; "
                   "startup %.3f ms; checks %.3f ms; shutdown %.3f ms",
                   ARRAY_SIZE(args), discovery_us / 1000.0,
                   startup_us / 1000.0, checks_us / 1000.0,
                   shutdown_us / 1000.0);
}

/*
 * Ensure all entries returned by qom-list-types implements=<parent>
 * have <parent> as a parent.
 */
static void test_qom_list_parents(QTestState *qts, const char *parent)
{
    QList *types;
    QListEntry *e;
    QDict *index;

    types = qom_list_types(qts, parent, true);
    index = qom_type_index(types);

    QLIST_FOREACH_ENTRY(types, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));
        const char *name = qdict_get_str(d, "name");

        g_assert(qom_has_parent(index, name, parent));
    }

    qobject_unref(types);
    qobject_unref(index);
}

static void test_qom_list_fields(void)
{
    QList *all_types;
    QList *non_abstract;
    QListEntry *e;
    QTestState *qts;

    qts = qtest_init(common_args);

    all_types = qom_list_types(qts, NULL, true);
    non_abstract = qom_list_types(qts, NULL, false);

    QLIST_FOREACH_ENTRY(all_types, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));
        const char *name = qdict_get_str(d, "name");
        bool abstract = qdict_haskey(d, "abstract") ?
                        qdict_get_bool(d, "abstract") :
                        false;
        bool expected_abstract = !type_list_find(non_abstract, name);

        g_assert(abstract == expected_abstract);
    }

    test_qom_list_parents(qts, "object");
    test_qom_list_parents(qts, "device");
    test_qom_list_parents(qts, "sys-bus-device");

    qobject_unref(all_types);
    qobject_unref(non_abstract);
    qtest_quit(qts);
}

static void test_device_intro_none(void)
{
    QTestState *qts = qtest_init(common_args);
    g_autofree char *qom_tree_start = qtest_hmp(qts, "info qom-tree");
    g_autofree char *qom_tree_end = NULL;
    g_autofree char *qtree_start = qtest_hmp(qts, "info qtree");
    g_autofree char *qtree_end = NULL;

    test_one_device(qts, "nonexistent", NULL);

    /* Make sure that really nothing changed in the trees */
    qom_tree_end = qtest_hmp(qts, "info qom-tree");
    g_assert_cmpstr(qom_tree_start, ==, qom_tree_end);
    qtree_end = qtest_hmp(qts, "info qtree");
    g_assert_cmpstr(qtree_start, ==, qtree_end);

    qtest_quit(qts);
}

static void test_device_intro_abstract(void)
{
    QTestState *qts = qtest_init(common_args);
    g_autofree char *qom_tree_start = qtest_hmp(qts, "info qom-tree");
    g_autofree char *qom_tree_end = NULL;
    g_autofree char *qtree_start = qtest_hmp(qts, "info qtree");
    g_autofree char *qtree_end = NULL;

    test_one_device(qts, "device", NULL);

    /* Make sure that really nothing changed in the trees */
    qom_tree_end = qtest_hmp(qts, "info qom-tree");
    g_assert_cmpstr(qom_tree_start, ==, qom_tree_end);
    qtree_end = qtest_hmp(qts, "info qtree");
    g_assert_cmpstr(qtree_start, ==, qtree_end);

    qtest_quit(qts);
}

static void test_device_intro_concrete(const void *args)
{
    QList *types;
    QListEntry *entry;
    const char *type;
    IntrospectTiming timing = { 0 };
    gint64 start = g_get_monotonic_time();
    QTestState *qts = qtest_init(args);
    gint64 started = g_get_monotonic_time();
    g_autofree char *qom_tree_start = qtest_hmp(qts, "info qom-tree");
    g_autofree char *qom_tree_end = NULL;
    g_autofree char *qtree_start = qtest_hmp(qts, "info qtree");
    g_autofree char *qtree_end = NULL;

    gint64 before_list = g_get_monotonic_time();
    types = device_type_list(qts, false);
    gint64 listed = g_get_monotonic_time();

    QLIST_FOREACH_ENTRY(types, entry) {
        type = qdict_get_try_str(qobject_to(QDict, qlist_entry_obj(entry)),
                                 "name");
        g_assert(type);
        test_one_device(qts, type, &timing);
    }

    gint64 swept = g_get_monotonic_time();

    /*
     * Some devices leave dangling pointers in QOM behind.
     * "info qom-tree" or "info qtree" have a good chance at crashing then.
     * Also make sure that the tree did not change.
     */
    qom_tree_end = qtest_hmp(qts, "info qom-tree");
    g_assert_cmpstr(qom_tree_start, ==, qom_tree_end);

    qtree_end = qtest_hmp(qts, "info qtree");
    g_assert_cmpstr(qtree_start, ==, qtree_end);

    gint64 checked = g_get_monotonic_time();
    qtest_quit(qts);
    gint64 finished = g_get_monotonic_time();

    g_test_message("Introspection: %u devices; startup %.3f ms; "
                   "list %.3f ms; trees %.3f ms; sweep %.3f ms; "
                   "QMP %.3f ms; HMP %.3f ms; shutdown %.3f ms; "
                   "slowest %s %.3f ms; total %.3f ms",
                   timing.count, (started - start) / 1000.0,
                   (listed - before_list) / 1000.0,
                   (before_list - started + checked - swept) / 1000.0,
                   (swept - listed) / 1000.0,
                   timing.qmp_us / 1000.0, timing.hmp_us / 1000.0,
                   (finished - checked) / 1000.0,
                   timing.slowest ? timing.slowest : "none",
                   timing.max_us / 1000.0, (finished - start) / 1000.0);
    qobject_unref(types);
}

static void test_abstract_interfaces(void)
{
    QList *all_types;
    QListEntry *e;
    QDict *index;
    QTestState *qts;

    qts = qtest_init(common_args);

    all_types = qom_list_types(qts, "interface", true);
    index = qom_type_index(all_types);

    QLIST_FOREACH_ENTRY(all_types, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));
        const char *name = qdict_get_str(d, "name");

        /*
         * qom-list-types implements=interface returns all types
         * that implement _any_ interface (not just interface
         * types), so skip the ones that don't have "interface"
         * on the parent type chain.
         */
        if (!qom_has_parent(index, name, "interface")) {
            /* Not an interface type */
            continue;
        }

        g_assert(qdict_haskey(d, "abstract") && qdict_get_bool(d, "abstract"));
    }

    qobject_unref(all_types);
    qobject_unref(index);
    qtest_quit(qts);
}

static void add_machine_test_case(const char *mname)
{
    char *path, *args;

    path = g_strdup_printf("device/introspect/concrete/defaults/%s", mname);
    args = g_strdup_printf("-M %s", mname);
    qtest_add_data_func_full(path, args, test_device_intro_concrete, g_free);
    g_free(path);

    path = g_strdup_printf("device/introspect/concrete/nodefaults/%s", mname);
    args = g_strdup_printf("-nodefaults -M %s", mname);
    qtest_add_data_func_full(path, args, test_device_intro_concrete, g_free);
    g_free(path);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("device/introspect/list", test_device_intro_list);
    qtest_add_func("device/introspect/display-descriptions",
                   test_device_intro_display_descriptions);
    qtest_add_func("device/introspect/storage-descriptions",
                   test_storage_controller_descriptions);
    qtest_add_func("device/introspect/cli-help", test_device_help_cli);
    qtest_add_func("device/introspect/cga-selector", test_cga_selector);
    qtest_add_func("device/introspect/generic-types",
                   test_generic_device_types);
    qtest_add_func("device/introspect/netdev-binding", test_netdev_binding);
    qtest_add_func("device/introspect/att-kbd301-controller",
                   test_att_kbd301_controller);
    qtest_add_func("device/introspect/att-kbd301-io",
                   test_att_kbd301_io);
    qtest_add_func("device/introspect/att-kbd302-controller",
                   test_att_kbd302_controller);
    qtest_add_func("device/introspect/att-kbd302-io",
                   test_att_kbd302_io);
    qtest_add_func("device/introspect/att-keyboard-isa-irq",
                   test_att_keyboard_isa_irq);
    qtest_add_func("device/introspect/articia-isa-serial",
                   test_articia_isa_serial);
    qtest_add_func("device/introspect/raven-isa-serial",
                   test_raven_isa_serial);
    qtest_add_func("device/introspect/pnv-missing-chip",
                   test_pnv_missing_chip);
    qtest_add_func("device/introspect/att-keyboard-io-collision",
                   test_att_keyboard_io_collision);
    qtest_add_func("device/introspect/att-keyboard-required-firmware",
                   test_att_keyboard_required_firmware);
    qtest_add_func("device/introspect/att-keyboard-firmware",
                   test_att_keyboard_firmware);
    qtest_add_func("device/introspect/att-keyboard-firmware-fault",
                   test_att_keyboard_firmware_fault);
    qtest_add_func("device/introspect/att-keyboard-explicit-controller",
                   test_att_keyboard_explicit_controller);
    qtest_add_func("device/introspect/list-fields", test_qom_list_fields);
    qtest_add_func("device/introspect/balloon-property-aliases",
                   test_balloon_property_aliases);
    qtest_add_func("device/introspect/settable-only",
                   test_device_intro_settable_only);
    qtest_add_func("device/introspect/none", test_device_intro_none);
    qtest_add_func("device/introspect/abstract", test_device_intro_abstract);
    qtest_add_func("device/introspect/abstract-interfaces", test_abstract_interfaces);
    if (g_test_quick()) {
        qtest_add_data_func("device/introspect/concrete/defaults/none",
                            common_args, test_device_intro_concrete);
    } else {
        qtest_cb_for_every_machine(add_machine_test_case, true);
    }

    return g_test_run();
}
