#include "qemu/osdep.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include "qobject/qnum.h"
#include "qobject/qbool.h"
#include "libqtest-single.h"

static char *get_cpu0_qom_path(void)
{
    QDict *resp;
    QList *ret;
    QDict *cpu0;
    char *path;

    resp = qmp("{'execute': 'query-cpus-fast', 'arguments': {}}");
    g_assert(qdict_haskey(resp, "return"));
    ret = qdict_get_qlist(resp, "return");

    cpu0 = qobject_to(QDict, qlist_peek(ret));
    path = g_strdup(qdict_get_str(cpu0, "qom-path"));
    qobject_unref(resp);
    return path;
}

static QObject *qom_get(const char *path, const char *prop)
{
    QDict *resp = qmp("{ 'execute': 'qom-get',"
                      "  'arguments': { 'path': %s,"
                      "                 'property': %s } }",
                      path, prop);
    QObject *ret = qdict_get(resp, "return");
    qobject_ref(ret);
    qobject_unref(resp);
    return ret;
}

static bool qom_get_bool(const char *path, const char *prop)
{
    QBool *value = qobject_to(QBool, qom_get(path, prop));
    bool b = qbool_get_bool(value);

    qobject_unref(value);
    return b;
}

typedef struct CpuidTestArgs {
    /* test name */
    const char *name;
    /* CPU type */
    const char *cpu;
    /* CPU features (may be NULL) */
    const char *cpufeat;
    /* machine type (may be NULL to use default machine) */
    const char *machine;
    /* CPU property to read */
    const char *property;
    /* expected value of the property */
    int64_t expected_value;
} CpuidTestArgs;

static void test_cpuid_prop(const void *data)
{
    const CpuidTestArgs *args = data;
    char *cmdline;
    char *save;
    char *path;
    QNum *value;
    int64_t val;

    cmdline = g_strdup_printf("-cpu %s", args->cpu);

    if (args->cpufeat) {
        save = cmdline;
        cmdline = g_strdup_printf("%s,%s", cmdline, args->cpufeat);
        g_free(save);
    }
    if (args->machine) {
        save = cmdline;
        cmdline = g_strdup_printf("-machine %s %s", args->machine, cmdline);
        g_free(save);
    }

    qtest_start(cmdline);
    path = get_cpu0_qom_path();
    value = qobject_to(QNum, qom_get(path, args->property));
    g_assert(qnum_get_try_int(value, &val));
    g_assert_cmpint(val, ==, args->expected_value);
    qtest_end();

    qobject_unref(value);
    g_free(path);
    g_free(cmdline);
}

/* Parameters to a add_feature_test() test case */
typedef struct FeatureTestArgs {
    /* Test name */
    const char *name;
    /* CPU type */
    const char *cpu;
    /* CPU features, may be NULL */
    const char *cpufeat;
    /*
     * cpuid-input-eax and cpuid-input-ecx values to look for,
     * in "feature-words" and "filtered-features" properties.
     */
    uint32_t in_eax, in_ecx;
    /* The register name to look for, in the X86CPUFeatureWordInfo array */
    const char *reg;
    /* The bit to check in X86CPUFeatureWordInfo.features */
    int bitnr;
    /* The expected value for the bit in (X86CPUFeatureWordInfo.features) */
    bool expected_value;
} FeatureTestArgs;

/* Get the value for a feature word in a X86CPUFeatureWordInfo list */
static uint32_t get_feature_word(QList *features, uint32_t eax, uint32_t ecx,
                                 const char *reg)
{
    const QListEntry *e;

    for (e = qlist_first(features); e; e = qlist_next(e)) {
        QDict *w = qobject_to(QDict, qlist_entry_obj(e));
        const char *rreg = qdict_get_str(w, "cpuid-register");
        uint32_t reax = qdict_get_int(w, "cpuid-input-eax");
        bool has_ecx = qdict_haskey(w, "cpuid-input-ecx");
        uint32_t recx = 0;
        int64_t val;

        if (has_ecx) {
            recx = qdict_get_int(w, "cpuid-input-ecx");
        }
        if (eax == reax && (!has_ecx || ecx == recx) && !strcmp(rreg, reg)) {
            g_assert(qnum_get_try_int(qobject_to(QNum,
                                                 qdict_get(w, "features")),
                                      &val));
            return val;
        }
    }
    return 0;
}

static void test_feature_flag(const void *data)
{
    const FeatureTestArgs *args = data;
    char *path;
    char *cmdline;
    QList *present, *filtered;
    uint32_t value;

    if (args->cpufeat) {
        cmdline = g_strdup_printf("-cpu %s,%s", args->cpu, args->cpufeat);
    } else {
        cmdline = g_strdup_printf("-cpu %s", args->cpu);
    }

    qtest_start(cmdline);
    path = get_cpu0_qom_path();
    present = qobject_to(QList, qom_get(path, "feature-words"));
    filtered = qobject_to(QList, qom_get(path, "filtered-features"));
    value = get_feature_word(present, args->in_eax, args->in_ecx, args->reg);
    value |= get_feature_word(filtered, args->in_eax, args->in_ecx, args->reg);
    qtest_end();

    g_assert(!!(value & (1U << args->bitnr)) == args->expected_value);

    qobject_unref(present);
    qobject_unref(filtered);
    g_free(path);
    g_free(cmdline);
}

typedef struct VmeTestArgs {
    const char *model;
    const char *options;
    bool enabled;
    bool amd_alias;
} VmeTestArgs;

static void test_vme_feature(const void *data)
{
    const VmeTestArgs *args = data;
    g_autofree char *cmdline =
        g_strdup_printf("-cpu %s%s", args->model, args->options);
    g_autofree char *path = NULL;
    QList *present, *filtered;

    qtest_start(cmdline);
    path = get_cpu0_qom_path();
    present = qobject_to(QList, qom_get(path, "feature-words"));
    filtered = qobject_to(QList, qom_get(path, "filtered-features"));

    /* Check realized features, not the union of requested and filtered. */
    g_assert_cmphex(get_feature_word(present, 1, 0, "EDX") & 2, ==,
                    args->enabled ? 2 : 0);
    g_assert_cmphex(get_feature_word(filtered, 1, 0, "EDX") & 2, ==, 0);
    if (args->amd_alias) {
        g_assert_cmphex(get_feature_word(present, 0x80000001, 0, "EDX") & 2,
                        ==, args->enabled ? 2 : 0);
    }

    qobject_unref(present);
    qobject_unref(filtered);
    qtest_end();
}

typedef struct McaTestArgs {
    const char *model;
    const char *options;
    uint32_t expected;
} McaTestArgs;

#define MCA_CPUID_MCE (1U << 7)
#define MCA_CPUID_MCA (1U << 14)
#define MCA_CPUID_MASK (MCA_CPUID_MCE | MCA_CPUID_MCA)

static void test_mca_features(const void *data)
{
    const McaTestArgs *args = data;
    g_autofree char *cmdline =
        g_strdup_printf("-cpu %s%s", args->model, args->options);
    g_autofree char *path = NULL;
    QList *present, *filtered;

    qtest_start(cmdline);
    path = get_cpu0_qom_path();
    present = qobject_to(QList, qom_get(path, "feature-words"));
    filtered = qobject_to(QList, qom_get(path, "filtered-features"));

    g_assert_cmphex(get_feature_word(present, 1, 0, "EDX") &
                    MCA_CPUID_MASK, ==, args->expected);
    g_assert_cmphex(get_feature_word(filtered, 1, 0, "EDX") &
                    MCA_CPUID_MASK, ==, 0);

    qobject_unref(present);
    qobject_unref(filtered);
    qtest_end();
}

typedef struct PaeTestArgs {
    const char *model;
    const char *options;
    bool enabled;
    bool amd_alias;
} PaeTestArgs;

static void test_pae_features(const void *data)
{
    const PaeTestArgs *args = data;
    g_autofree char *cmdline =
        g_strdup_printf("-cpu %s%s", args->model, args->options);
    g_autofree char *path = NULL;
    QList *present, *filtered;
    const uint32_t pae = 1U << 6;
    uint32_t expected = args->enabled ? pae : 0;

    qtest_start(cmdline);
    path = get_cpu0_qom_path();
    present = qobject_to(QList, qom_get(path, "feature-words"));
    filtered = qobject_to(QList, qom_get(path, "filtered-features"));

    g_assert_cmphex(get_feature_word(present, 1, 0, "EDX") & pae,
                    ==, expected);
    g_assert_cmphex(get_feature_word(filtered, 1, 0, "EDX") & pae,
                    ==, 0);
    if (args->amd_alias) {
        g_assert_cmphex(get_feature_word(present, 0x80000001, 0, "EDX") &
                        pae, ==, expected);
    }

    qobject_unref(present);
    qobject_unref(filtered);
    qtest_end();
}

static void test_max_signature(const void *opaque)
{
    const char *options = opaque;
    bool explicit_family = !strcmp(options, ",family=5,model=4,stepping=3");
    bool lm = !options[0] && !strcmp(qtest_get_arch(), "x86_64");
    const char *const names[] = { "family", "model", "stepping" };
    const int64_t expected[] = {
        explicit_family ? 5 : lm ? 15 : 6,
        explicit_family ? 4 : lm ? 107 : 6,
        explicit_family ? 3 : lm ? 1 : 3,
    };
    const char *const types[] = { "static", "full" };
    g_autofree char *cmdline = g_strdup_printf("-cpu max%s", options);
    g_autofree char *path = NULL;

    qtest_start(cmdline);
    path = get_cpu0_qom_path();
    for (unsigned int i = 0; i < ARRAY_SIZE(names); i++) {
        QNum *value = qobject_to(QNum, qom_get(path, names[i]));
        int64_t actual;

        g_assert_true(qnum_get_try_int(value, &actual));
        g_assert_cmpint(actual, ==, expected[i]);
        qobject_unref(value);
    }

    for (unsigned int i = 0; i < ARRAY_SIZE(types); i++) {
        QDict *reply, *model, *props;

        if (explicit_family) {
            reply = qmp("{'execute':'query-cpu-model-expansion',"
                        "'arguments':{'type':%s,'model':{'name':'max',"
                        "'props':{'family':5,'model':4,'stepping':3}}}}",
                        types[i]);
        } else if (options[0]) {
            reply = qmp("{'execute':'query-cpu-model-expansion',"
                        "'arguments':{'type':%s,'model':{'name':'max',"
                        "'props':{'lm':false}}}}", types[i]);
        } else {
            reply = qmp("{'execute':'query-cpu-model-expansion',"
                        "'arguments':{'type':%s,'model':{'name':'max'}}}",
                        types[i]);
        }
        model = qdict_get_qdict(qdict_get_qdict(reply, "return"), "model");
        props = qdict_get_qdict(model, "props");
        for (unsigned int j = 0; j < ARRAY_SIZE(names); j++) {
            g_assert_cmpint(qdict_get_int(props, names[j]), ==, expected[j]);
        }
        qobject_unref(reply);
    }
    qtest_end();
}

static void test_lmce_expansion(void)
{
    QDict *reply, *error;

    qtest_start("-cpu max,lmce=off");
    reply = qmp("{'execute':'query-cpu-model-expansion',"
                " 'arguments':{'type':'full', 'model':"
                " {'name':'max','props':{'lmce':false}}}}");
    g_assert_true(qdict_haskey(reply, "return"));
    qobject_unref(reply);

    reply = qmp("{'execute':'query-cpu-model-expansion',"
                " 'arguments':{'type':'full', 'model':"
                " {'name':'max','props':{'lmce':true}}}}");
    error = qdict_get_qdict(reply, "error");
    g_assert_nonnull(error);
    g_assert_cmpstr(qdict_get_str(error, "desc"), ==,
                    "TCG does not support LMCE");
    qobject_unref(reply);
    qtest_end();
}

typedef struct FpuOptionTest {
    const char *options;
    bool enabled;
} FpuOptionTest;

static void test_fpu_option(const void *data)
{
    const FpuOptionTest *args = data;
    g_autofree char *path = NULL;
    QList *present;

    qtest_start(args->options);
    path = get_cpu0_qom_path();
    g_assert_cmpint(qom_get_bool(path, "fpu"), ==, args->enabled);
    present = qobject_to(QList, qom_get(path, "feature-words"));
    g_assert_cmphex(get_feature_word(present, 1, 0, "EDX") & 1, ==,
                    args->enabled ? 1 : 0);
    qobject_unref(present);
    qtest_end();
}

static void test_fpu_option_invalid(const void *data)
{
    const char *args = data;

    if (g_test_subprocess()) {
        qtest_start(args);
        qtest_end();
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*FPU model*");
}

static void test_fpu_option_conflict(const void *data)
{
    const char *args = data;

    if (g_test_subprocess()) {
        qtest_start(args);
        qtest_end();
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*-fpu conflicts with explicit -cpu fpu feature*");
}

static void test_plus_minus_subprocess(void)
{
    char *path;

    if (!qtest_has_cpu_model("pentium")) {
        return;
    }

    /* Rules:
     * 1)"-foo" overrides "+foo"
     * 2) "[+-]foo" overrides "foo=..."
     * 3) Old feature names with underscores (e.g. "sse4_2")
     *    should keep working
     *
     * Note: rules 1 and 2 are planned to be removed soon, and
     * should generate a warning.
     */
    qtest_start("-cpu pentium,-fpu,+fpu,-mce,mce=on,+cx8,cx8=off,+sse4_1,sse4_2=on");
    path = get_cpu0_qom_path();

    g_assert_false(qom_get_bool(path, "fpu"));
    g_assert_false(qom_get_bool(path, "mce"));
    g_assert_true(qom_get_bool(path, "cx8"));

    /* Test both the original and the alias feature names: */
    g_assert_true(qom_get_bool(path, "sse4-1"));
    g_assert_true(qom_get_bool(path, "sse4.1"));

    g_assert_true(qom_get_bool(path, "sse4-2"));
    g_assert_true(qom_get_bool(path, "sse4.2"));

    qtest_end();
    g_free(path);
}

static void test_plus_minus(void)
{
    if (!qtest_has_cpu_model("pentium")) {
        return;
    }

    g_test_trap_subprocess("/x86/cpuid/parsing-plus-minus/subprocess", 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("*Ambiguous CPU model string. "
                              "Don't mix both \"-mce\" and \"mce=on\"*");
    g_test_trap_assert_stderr("*Ambiguous CPU model string. "
                              "Don't mix both \"+cx8\" and \"cx8=off\"*");
    g_test_trap_assert_stdout("");
}

static void test_p55c_reserved_ebx_property(const void *opaque)
{
    const char *model = opaque;
    g_autofree char *args = g_strdup_printf("-cpu %s", model);
    g_autofree char *path = NULL;

    qtest_start(args);
    path = get_cpu0_qom_path();
    g_assert_cmpint(qom_get_bool(path, "x-p5-cpuid1-reserved-ebx"), ==,
                    strcmp(model, "pentium_mmx-v1") != 0);

    /* No panic record exists for a healthy CPU, even after realization. */
    if (!strcmp(model, "pentium_mmx")) {
        QDict *reply = qmp("{'execute':'qom-get',"
                           "'arguments':{'path':%s,"
                           "'property':'crash-information'}}", path);
        QDict *error = qdict_get_qdict(reply, "error");

        g_assert_nonnull(error);
        g_assert_cmpstr(qdict_get_str(error, "desc"), ==, "No crash occurred");
        qobject_unref(reply);
    }
    qtest_end();
}

static const CpuidTestArgs cpuid_tests[] = {
    { "x86/cpuid/am486dx4/family", "am486dx4", NULL, NULL,
      "family", 4 },
    { "x86/cpuid/am486dx4/model", "am486dx4", NULL, NULL,
      "model", 8 },
    { "x86/cpuid/am486dx4/stepping", "am486dx4", NULL, NULL,
      "stepping", 4 },
    { "x86/cpuid/am486dx4/level", "am486dx4", NULL, NULL,
      "level", 1 },
    { "x86/cpuid/am486dx4/xlevel", "am486dx4", NULL, NULL,
      "xlevel", 0 },
    { "x86/cpuid/am486dx4-wb/family", "am486dx4-wb", NULL, NULL,
      "family", 4 },
    { "x86/cpuid/am486dx4-wb/model", "am486dx4-wb", NULL, NULL,
      "model", 9 },
    { "x86/cpuid/am486dx4-wb/stepping", "am486dx4-wb", NULL, NULL,
      "stepping", 4 },
    { "x86/cpuid/am486dx4-wb/level", "am486dx4-wb", NULL, NULL,
      "level", 1 },
    { "x86/cpuid/am486dx4-wb/xlevel", "am486dx4-wb", NULL, NULL,
      "xlevel", 0 },

    { "x86/cpuid/k6-2/family", "k6-2", NULL, NULL,
      "family", 5 },
    { "x86/cpuid/k6-2/model", "k6-2", NULL, NULL,
      "model", 8 },
    { "x86/cpuid/k6-2/stepping", "k6-2", NULL, NULL,
      "stepping", 0 },
    { "x86/cpuid/k6-2/level", "k6-2", NULL, NULL,
      "level", 1 },
    { "x86/cpuid/k6-2/xlevel", "k6-2", NULL, NULL,
      "xlevel", 0x80000005 },
    { "x86/cpuid/k6-iii/family", "k6-iii", NULL, NULL,
      "family", 5 },
    { "x86/cpuid/k6-iii/model", "k6-iii", NULL, NULL,
      "model", 9 },
    { "x86/cpuid/k6-iii/stepping", "k6-iii", NULL, NULL,
      "stepping", 1 },
    { "x86/cpuid/k6-iii/level", "k6-iii", NULL, NULL,
      "level", 1 },
    { "x86/cpuid/k6-iii/xlevel", "k6-iii", NULL, NULL,
      "xlevel", 0x80000006 },

    { "x86/cpuid/pentium/family", "pentium", NULL, NULL, "family", 5 },
    { "x86/cpuid/pentium/model", "pentium", NULL, NULL, "model", 2 },
    { "x86/cpuid/pentium/stepping", "pentium", NULL, NULL, "stepping", 5 },
    { "x86/cpuid/pentium-mmx/family", "pentium_mmx", NULL, NULL, "family", 5 },
    { "x86/cpuid/pentium-mmx/model", "pentium_mmx", NULL, NULL, "model", 4 },
    { "x86/cpuid/pentium-mmx-v1/model", "pentium_mmx-v1", NULL, NULL,
      "model", 4 },
    { "x86/cpuid/pentium-mmx-v2/model", "pentium_mmx-v2", NULL, NULL,
      "model", 4 },
    { "x86/cpuid/pentium-mmx-v2/level", "pentium_mmx-v2", NULL, NULL,
      "level", 1 },
    { "x86/cpuid/pentium-mmx-v1/stepping", "pentium_mmx-v1", NULL, NULL,
      "stepping", 3 },
    { "x86/cpuid/pentium-mmx/stepping", "pentium_mmx", NULL, NULL,
      "stepping", 3 },
    { "x86/cpuid/pentium-v1/model", "pentium-v1", NULL, NULL, "model", 4 },
    { "x86/cpuid/pentium-v2/model", "pentium-v2", NULL, NULL, "model", 2 },

    /* Original level values for CPU models: */
    {
        "x86/cpuid/phenom/level",
        "phenom", NULL, NULL, "level", 5,
    },
    {
        "x86/cpuid/Conroe/level",
        "Conroe", NULL, NULL, "level", 10,
    },
    {
        "x86/cpuid/SandyBridge/level",
        "SandyBridge", NULL, NULL, "level", 0xd,
    },
    {
        "x86/cpuid/486/xlevel",
        "486", NULL, NULL, "xlevel", 0,
    },
    {
        "x86/cpuid/core2duo/xlevel",
        "core2duo", NULL, NULL, "xlevel", 0x80000008,
    },
    {
        "x86/cpuid/phenom/xlevel",
        "phenom", NULL, NULL, "xlevel", 0x8000001A,
    },
    {
        "x86/cpuid/athlon/xlevel",
        "athlon", NULL, NULL, "xlevel", 0x80000008,
    },
    /* If level is not large enough, it should increase automatically: */
    /* CPUID[6].EAX: */
    {
        "x86/cpuid/auto-level/486/arat",
        "486", "arat=on", NULL, "level", 6,
    },
    /* CPUID[EAX=7,ECX=0].EBX: */
    {
        "x86/cpuid/auto-level/phenom/fsgsbase",
        "phenom", "fsgsbase=on", NULL, "level", 7,
    },
    /* CPUID[EAX=7,ECX=0].ECX: */
    {
        "x86/cpuid/auto-level/phenom/avx512vbmi",
        "phenom", "avx512vbmi=on", NULL, "level", 7,
    },
    /* CPUID[EAX=0xd,ECX=1].EAX: */
    {
        "x86/cpuid/auto-level/phenom/xsaveopt",
        "phenom", "xsaveopt=on", NULL, "level", 0xd,
    },
    /* CPUID[8000_0001].EDX: */
    {
        "x86/cpuid/auto-xlevel/486/3dnow",
        "486", "3dnow=on", NULL, "xlevel", 0x80000001,
    },
    /* CPUID[8000_0001].ECX: */
    {
        "x86/cpuid/auto-xlevel/486/sse4a",
        "486", "sse4a=on", NULL, "xlevel", 0x80000001,
    },
    /* CPUID[8000_0007].EDX: */
    {
        "x86/cpuid/auto-xlevel/486/invtsc",
        "486", "invtsc=on", NULL, "xlevel", 0x80000007,
    },
    /* CPUID[8000_000A].EDX: */
    {
        "x86/cpuid/auto-xlevel/486/npt",
        "486", "svm=on,npt=on", NULL, "xlevel", 0x8000000A,
    },
    /* CPUID[C000_0001].EDX: */
    {
        "x86/cpuid/auto-xlevel2/phenom/xstore",
        "phenom", "xstore=on", NULL, "xlevel2", 0xC0000001,
    },
    /* SVM needs CPUID[0x8000000A] */
    {
        "x86/cpuid/auto-xlevel/athlon/svm",
        "athlon", "svm=on", NULL, "xlevel", 0x8000000A,
    },
    /* If level is already large enough, it shouldn't change: */
    {
        "x86/cpuid/auto-level/SandyBridge/multiple",
        "SandyBridge", "arat=on,fsgsbase=on,avx512vbmi=on",
        NULL, "level", 0xd,
    },
    /* If level is explicitly set, it shouldn't change: */
    {
        "x86/cpuid/auto-level/486/fixed/0xF",
        "486",
        "level=0xF,arat=on,fsgsbase=on,avx512vbmi=on,xsaveopt=on",
        NULL, "level", 0xF,
    },
    {
        "x86/cpuid/auto-level/486/fixed/2",
        "486",
        "level=2,arat=on,fsgsbase=on,avx512vbmi=on,xsaveopt=on",
        NULL, "level", 2,
    },
    {
        "x86/cpuid/auto-level/486/fixed/0",
        "486",
        "level=0,arat=on,fsgsbase=on,avx512vbmi=on,xsaveopt=on",
        NULL, "level", 0,
    },
    /* if xlevel is already large enough, it shouldn't change: */
    {
        "x86/cpuid/auto-xlevel/phenom/3dnow",
        "phenom", "3dnow=on,sse4a=on,invtsc=on,npt=on,svm=on",
        NULL, "xlevel", 0x8000001A,
    },
    /* If xlevel is explicitly set, it shouldn't change: */
    {
        "x86/cpuid/auto-xlevel/486/fixed/80000002",
        "486",
        "xlevel=0x80000002,3dnow=on,sse4a=on,invtsc=on,npt=on,svm=on",
        NULL, "xlevel", 0x80000002,
    },
    {
        "x86/cpuid/auto-xlevel/486/fixed/8000001A",
        "486",
        "xlevel=0x8000001A,3dnow=on,sse4a=on,invtsc=on,npt=on,svm=on",
        NULL, "xlevel", 0x8000001A,
    },
    {
        "x86/cpuid/auto-xlevel/phenom/fixed/0",
        "486",
        "xlevel=0,3dnow=on,sse4a=on,invtsc=on,npt=on,svm=on",
        NULL, "xlevel", 0,
    },
    /* if xlevel2 is already large enough, it shouldn't change: */
    {
        "x86/cpuid/auto-xlevel2/486/fixed",
        "486", "xlevel2=0xC0000002,xstore=on",
        NULL, "xlevel2", 0xC0000002,
    },
};

/*
 * Test cases to ensure that a given feature flag is set in
 * either "feature-words" or "filtered-features", when running QEMU
 * using cmdline
 */
static const FeatureTestArgs feature_tests[] = {
    { "x86/cpuid/am486dx4/fpu", "am486dx4", NULL,
      1, 0, "EDX", 0, true },
    { "x86/cpuid/am486dx4/vme", "am486dx4", NULL,
      1, 0, "EDX", 1, false },
    { "x86/cpuid/am486dx4/pse", "am486dx4", NULL,
      1, 0, "EDX", 3, false },
    { "x86/cpuid/am486dx4/tsc", "am486dx4", NULL,
      1, 0, "EDX", 4, false },
    { "x86/cpuid/am486dx4/msr", "am486dx4", NULL,
      1, 0, "EDX", 5, false },
    { "x86/cpuid/am486dx4/mmx", "am486dx4", NULL,
      1, 0, "EDX", 23, false },
    { "x86/cpuid/am486dx4/sse", "am486dx4", NULL,
      1, 0, "EDX", 25, false },
    { "x86/cpuid/am486dx4/hypervisor", "am486dx4", NULL,
      1, 0, "ECX", 31, false },
    { "x86/cpuid/am486dx4-wb/fpu", "am486dx4-wb", NULL,
      1, 0, "EDX", 0, true },
    { "x86/cpuid/am486dx4-wb/vme", "am486dx4-wb", NULL,
      1, 0, "EDX", 1, false },
    { "x86/cpuid/am486dx4-wb/pse", "am486dx4-wb", NULL,
      1, 0, "EDX", 3, false },
    { "x86/cpuid/am486dx4-wb/tsc", "am486dx4-wb", NULL,
      1, 0, "EDX", 4, false },
    { "x86/cpuid/am486dx4-wb/msr", "am486dx4-wb", NULL,
      1, 0, "EDX", 5, false },
    { "x86/cpuid/am486dx4-wb/mmx", "am486dx4-wb", NULL,
      1, 0, "EDX", 23, false },
    { "x86/cpuid/am486dx4-wb/sse", "am486dx4-wb", NULL,
      1, 0, "EDX", 25, false },
    { "x86/cpuid/am486dx4-wb/hypervisor", "am486dx4-wb", NULL,
      1, 0, "ECX", 31, false },

    { "x86/cpuid/k6-2/mmx", "k6-2", NULL,
      1, 0, "EDX", 23, true },
    { "x86/cpuid/k6-2/sse", "k6-2", NULL,
      1, 0, "EDX", 25, false },
    { "x86/cpuid/k6-2/sse2", "k6-2", NULL,
      1, 0, "EDX", 26, false },
    { "x86/cpuid/k6-2/pae", "k6-2", NULL,
      1, 0, "EDX", 6, false },
    { "x86/cpuid/k6-2/3dnow", "k6-2", NULL,
      0x80000001, 0, "EDX", 31, true },
    { "x86/cpuid/k6-2/3dnowext", "k6-2", NULL,
      0x80000001, 0, "EDX", 30, false },
    { "x86/cpuid/k6-2/syscall", "k6-2", NULL,
      0x80000001, 0, "EDX", 11, true },
    { "x86/cpuid/k6-2/lm", "k6-2", NULL,
      0x80000001, 0, "EDX", 29, false },
    { "x86/cpuid/k6-2/hypervisor", "k6-2", NULL,
      1, 0, "ECX", 31, false },
    { "x86/cpuid/k6-iii/mmx", "k6-iii", NULL,
      1, 0, "EDX", 23, true },
    { "x86/cpuid/k6-iii/sse", "k6-iii", NULL,
      1, 0, "EDX", 25, false },
    { "x86/cpuid/k6-iii/sse2", "k6-iii", NULL,
      1, 0, "EDX", 26, false },
    { "x86/cpuid/k6-iii/pae", "k6-iii", NULL,
      1, 0, "EDX", 6, false },
    { "x86/cpuid/k6-iii/3dnow", "k6-iii", NULL,
      0x80000001, 0, "EDX", 31, true },
    { "x86/cpuid/k6-iii/3dnowext", "k6-iii", NULL,
      0x80000001, 0, "EDX", 30, false },
    { "x86/cpuid/k6-iii/syscall", "k6-iii", NULL,
      0x80000001, 0, "EDX", 11, true },
    { "x86/cpuid/k6-iii/lm", "k6-iii", NULL,
      0x80000001, 0, "EDX", 29, false },
    { "x86/cpuid/k6-iii/hypervisor", "k6-iii", NULL,
      1, 0, "ECX", 31, false },

    { "x86/cpuid/pentium/fpu", "pentium", NULL,
      1, 0, "EDX", 0, true },
    { "x86/cpuid/pentium/mmx", "pentium", NULL,
      1, 0, "EDX", 23, false },
    { "x86/cpuid/pentium-mmx/fpu", "pentium_mmx", NULL,
      1, 0, "EDX", 0, true },
    { "x86/cpuid/pentium-mmx/mmx", "pentium_mmx", NULL,
      1, 0, "EDX", 23, true },
    { "x86/cpuid/pentium-mmx-v1/mmx", "pentium_mmx-v1", NULL,
      1, 0, "EDX", 23, true },
    { "x86/cpuid/pentium-mmx/sse", "pentium_mmx", NULL,
      1, 0, "EDX", 25, false },
    { "x86/cpuid/pentium-mmx/sse2", "pentium_mmx", NULL,
      1, 0, "EDX", 26, false },
    { "x86/cpuid/pentium-v1/mmx", "pentium-v1", NULL,
      1, 0, "EDX", 23, true },
    { "x86/cpuid/pentium-v2/mmx", "pentium-v2", NULL,
      1, 0, "EDX", 23, false },
    { "x86/cpuid/pentium2/mmx", "pentium2", NULL,
      1, 0, "EDX", 23, true },
    { "x86/cpuid/pentium3/mmx", "pentium3", NULL,
      1, 0, "EDX", 23, true },

    /*
     * Legacy USB/xHCI IRQ diagnostics: preserve the CPUID differences
     * between CPU generations.  The xHCI test exercises INTx versus
     * MSI/MSI-X independently of these CPU feature bits.
     */
    { "x86/cpuid/usb/486/apic",       "486",      NULL,
      1, 0, "EDX", 9, false },
    { "x86/cpuid/usb/486/tsc",        "486",      NULL,
      1, 0, "EDX", 4, false },
    { "x86/cpuid/usb/pentium3/apic",  "pentium3", NULL,
      1, 0, "EDX", 9, true },
    { "x86/cpuid/usb/core2duo/apic",  "core2duo", NULL,
      1, 0, "EDX", 9, true },
    { "x86/cpuid/usb/core2duo/x2apic", "core2duo", NULL,
      1, 0, "ECX", 21, false },
    { "x86/cpuid/usb/qemu32/apic",    "qemu32",   NULL,
      1, 0, "EDX", 9, true },
    { "x86/cpuid/usb/qemu32/x2apic",  "qemu32",   NULL,
      1, 0, "ECX", 21, false },
    { "x86/cpuid/usb/qemu64/apic",    "qemu64",   NULL,
      1, 0, "EDX", 9, true },
    { "x86/cpuid/usb/qemu64/x2apic",  "qemu64",   NULL,
      1, 0, "ECX", 21, false },

    /* Test feature parsing */
    {
        "x86/cpuid/features/plus",
        "486", "+arat",
        6, 0, "EAX", 2, true,
    },
    {
        "x86/cpuid/features/minus",
        "pentium_mmx", "-mmx",
        1, 0, "EDX", 23, false,
    },
    {
        "x86/cpuid/features/on",
        "486", "arat=on",
        6, 0, "EAX", 2, true,
    },
    {
        "x86/cpuid/features/off",
        "pentium_mmx", "mmx=off",
        1, 0, "EDX", 23, false,
    },

    {
        "x86/cpuid/features/max-plus-invtsc",
        "max" , "+invtsc",
        0x80000007, 0, "EDX", 8, true,
    },
    {
        "x86/cpuid/features/max-invtsc-on",
        "max", "invtsc=on",
        0x80000007, 0, "EDX", 8, true,
    },
    {
        "x86/cpuid/features/max-minus-mmx",
        "max", "-mmx",
        1, 0, "EDX", 23, false,
    },
    {
        "x86/cpuid/features/max-invtsc-on,mmx=off",
        "max", "mmx=off",
        1, 0, "EDX", 23, false,
    },
};

typedef struct CanonicalCpuTest {
    const char *name;
    int64_t model;
    int64_t stepping;
} CanonicalCpuTest;

static const CanonicalCpuTest canonical_cpus[] = {
    { "SierraForest", 175, 3 },
    { "SapphireRapids", 143, 4 },
};

static void test_canonical_cpu(const void *opaque)
{
    const CanonicalCpuTest *test = opaque;
    QDict *reply;
    const QListEntry *entry;
    unsigned int seen = 0, types_seen = 0;
    g_autofree char *path = NULL;
    g_autofree char *cmd = g_strdup_printf("-cpu %s", test->name);
    g_autofree char *prefix = g_strdup_printf("%s-v", test->name);
    g_autofree char *typename = g_strdup_printf("%s-%s-cpu", test->name,
                                                 qtest_get_arch());
    QNum *value;
    int64_t actual;

    qtest_start(cmd);
    path = get_cpu0_qom_path();
    value = qobject_to(QNum, qom_get(path, "model"));
    g_assert_true(qnum_get_try_int(value, &actual));
    g_assert_cmpint(actual, ==, test->model);
    qobject_unref(value);
    value = qobject_to(QNum, qom_get(path, "stepping"));
    g_assert_true(qnum_get_try_int(value, &actual));
    g_assert_cmpint(actual, ==, test->stepping);
    qobject_unref(value);

    reply = qmp("{'execute':'query-cpu-definitions'}");
    QLIST_FOREACH_ENTRY(qdict_get_qlist(reply, "return"), entry) {
        QDict *cpu = qobject_to(QDict, qlist_entry_obj(entry));
        const char *name = qdict_get_str(cpu, "name");

        g_assert_false(g_str_has_prefix(name, prefix));
        if (!strcmp(name, test->name)) {
            seen++;
            g_assert_false(qdict_haskey(cpu, "alias-of"));
        }
    }
    g_assert_cmpuint(seen, ==, 1);
    qobject_unref(reply);

    reply = qmp("{'execute':'qom-list-types'}");
    QLIST_FOREACH_ENTRY(qdict_get_qlist(reply, "return"), entry) {
        QDict *type = qobject_to(QDict, qlist_entry_obj(entry));

        const char *name = qdict_get_str(type, "name");

        g_assert_false(g_str_has_prefix(name, prefix));
        if (!strcmp(name, typename)) {
            types_seen++;
        }
    }
    g_assert_cmpuint(types_seen, ==, 1);
    qobject_unref(reply);
    qtest_end();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    for (unsigned int i = 0; i < ARRAY_SIZE(canonical_cpus); i++) {
        if (qtest_has_cpu_model(canonical_cpus[i].name)) {
            g_autofree char *name = g_strdup_printf(
                "x86/cpuid/%s/canonical", canonical_cpus[i].name);
            qtest_add_data_func(name, &canonical_cpus[i], test_canonical_cpu);
        }
    }

    g_test_add_func("/x86/cpuid/parsing-plus-minus/subprocess",
                    test_plus_minus_subprocess);
    g_test_add_func("/x86/cpuid/parsing-plus-minus", test_plus_minus);

    if (qtest_has_cpu_model("pentium")) {
        static const FpuOptionTest fpu_tests[] = {
            { "-cpu pentium -fpu auto", true },
            { "-cpu pentium,fpu=off -fpu auto", false },
            { "-cpu pentium -fpu x87", true },
            { "-cpu pentium -fpu none", false },
            { "-fpu none -cpu pentium", false },
        };
        static const char *const names[] = {
            "/x86/fpu/auto", "/x86/fpu/auto-explicit",
            "/x86/fpu/x87", "/x86/fpu/none", "/x86/fpu/reverse-order",
        };
        for (unsigned int i = 0; i < ARRAY_SIZE(fpu_tests); i++) {
            qtest_add_data_func(names[i], &fpu_tests[i], test_fpu_option);
        }
        qtest_add_data_func("/x86/fpu/unknown", "-cpu pentium -fpu 80387",
                            test_fpu_option_invalid);
        qtest_add_data_func("/x86/fpu/conflict-assignment",
                            "-cpu pentium,fpu=off -fpu x87",
                            test_fpu_option_conflict);
        qtest_add_data_func("/x86/fpu/conflict-legacy",
                            "-cpu pentium,-fpu -fpu x87",
                            test_fpu_option_conflict);
    }

    const char *p55c_models[] = {
        "pentium_mmx", "pentium_mmx-v1", "pentium_mmx-v2",
    };
    for (unsigned i = 0; i < ARRAY_SIZE(p55c_models); i++) {
        if (qtest_has_cpu_model(p55c_models[i])) {
            g_autofree char *name = g_strdup_printf(
                "/x86/cpuid/%s/reserved-ebx", p55c_models[i]);
            qtest_add_data_func(name, p55c_models[i],
                                test_p55c_reserved_ebx_property);
        }
    }

    static const VmeTestArgs vme_tests[] = {
        { "pentium", "", true, false },
        { "pentium_mmx", "", true, false },
        { "pentium_mmx-v1", "", true, false },
        { "pentium_mmx-v2", "", true, false },
        { "pentium_mmx", ",vme=off", false, false },
        { "max", ",vendor=AuthenticAMD", true, true },
        { "max", ",vendor=AuthenticAMD,vme=off", false, true },
    };
    for (unsigned i = 0; i < ARRAY_SIZE(vme_tests); i++) {
        const VmeTestArgs *args = &vme_tests[i];

        if (qtest_has_cpu_model(args->model)) {
            g_autofree char *name = g_strdup_printf(
                "/x86/cpuid/%s/vme-%s", args->model,
                args->enabled ? "enabled" : "disabled");
            qtest_add_data_func(name, args, test_vme_feature);
        }
    }

    if (qtest_has_cpu_model("max")) {
        qtest_add_func("/x86/cpuid/max/lmce-expansion",
                       test_lmce_expansion);
        qtest_add_data_func("/x86/cpuid/max/signature-default", "",
                            test_max_signature);
        qtest_add_data_func("/x86/cpuid/max/signature-lm-off", ",lm=off",
                            test_max_signature);
        qtest_add_data_func("/x86/cpuid/max/signature-explicit",
                            ",family=5,model=4,stepping=3",
                            test_max_signature);
    }

    static const McaTestArgs mca_tests[] = {
        { "486", "", 0 },
        { "pentium", "", MCA_CPUID_MCE },
        { "pentium_mmx", "", MCA_CPUID_MCE },
        { "pentium2", "", MCA_CPUID_MASK },
        { "pentium3", "", MCA_CPUID_MASK },
        { "max", "", MCA_CPUID_MASK },
        { "max", ",mca=off,mce=off", 0 },
    };
    for (unsigned int i = 0; i < ARRAY_SIZE(mca_tests); i++) {
        const McaTestArgs *args = &mca_tests[i];

        if (qtest_has_cpu_model(args->model)) {
            g_autofree char *name = g_strdup_printf(
                "/x86/cpuid/%s/mca-%s", args->model,
                args->options[0] ? "disabled" : "default");
            qtest_add_data_func(name, args, test_mca_features);
        }
    }

    static const PaeTestArgs pae_tests[] = {
        { "486", "", false, false },
        { "pentium", "", false, false },
        { "pentium_mmx", "", false, false },
        { "pentium2", "", true, false },
        { "pentium2", ",pae=off", false, false },
        { "pentium3", "", true, false },
        { "athlon", "", true, true },
        { "max", ",vendor=AuthenticAMD", true, true },
    };
    for (unsigned int i = 0; i < ARRAY_SIZE(pae_tests); i++) {
        const PaeTestArgs *args = &pae_tests[i];

        if (qtest_has_cpu_model(args->model)) {
            g_autofree char *name = g_strdup_printf(
                "/x86/cpuid/%s/pae-%s", args->model,
                args->enabled ? "enabled" : "disabled");
            qtest_add_data_func(name, args, test_pae_features);
        }
    }

    for (int i = 0; i < ARRAY_SIZE(cpuid_tests); i++) {
        if (!qtest_has_cpu_model(cpuid_tests[i].cpu)) {
            continue;
        }
        qtest_add_data_func(cpuid_tests[i].name,
                            &cpuid_tests[i], test_cpuid_prop);
    }


    for (int i = 0; i < ARRAY_SIZE(feature_tests); i++) {
        if (!qtest_has_cpu_model(feature_tests[i].cpu)) {
            continue;
        }
        qtest_add_data_func(feature_tests[i].name,
                            &feature_tests[i], test_feature_flag);
    }

    return g_test_run();
}
