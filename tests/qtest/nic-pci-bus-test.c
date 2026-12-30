/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct NICBusCase {
    const char *args;
    const char *error;
} NICBusCase;

static const NICBusCase cases[] = {
    {
        "-M pc -device e1000,x-strict-nic-bus=on,romfile=",
    }, {
        "-M pc -device e1000-82544gc,x-strict-nic-bus=on,romfile=",
    }, {
        "-M pc -device e1000-82545em,x-strict-nic-bus=on,romfile=",
    }, {
        "-M pc -device e1000e,x-strict-nic-bus=on,romfile=",
        "*e1000e requires a PCI Express bus*",
    }, {
        "-M q35 -device e1000,bus=pcie.0,x-strict-nic-bus=on,romfile=",
    }, {
        "-M q35 -device pcie-root-port,id=rp,chassis=1,slot=1 "
        "-device e1000e,bus=rp,x-strict-nic-bus=on,romfile=",
    }, {
        "-M q35 -device pcie-root-port,id=rp,chassis=1,slot=1 "
        "-device e1000,bus=rp,x-strict-nic-bus=on,romfile=",
        "*e1000 requires a conventional PCI bus*",
    }, {
        "-M q35 -device pcie-pci-bridge,id=br,bus=pcie.0 "
        "-device e1000,bus=br,x-strict-nic-bus=on,romfile=",
    }, {
        "-M q35 -device pcie-pci-bridge,id=br,bus=pcie.0 "
        "-device e1000e,bus=br,x-strict-nic-bus=on,romfile=",
        "*e1000e requires a PCI Express bus*",
    }, {
        "-M pc -device e1000e,romfile=",
    },
};

static void test_nic_bus(gconstpointer opaque)
{
    const NICBusCase *test = opaque;

    if (!test->error || g_test_subprocess()) {
        QTestState *qts = qtest_initf("-nodefaults %s", test->args);

        qtest_quit(qts);
        return;
    }

    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr(test->error);
}

int main(int argc, char **argv)
{
    unsigned i;

    g_test_init(&argc, &argv, NULL);
    if (!qtest_has_machine("pc") || !qtest_has_machine("q35") ||
        !qtest_has_device("e1000") || !qtest_has_device("e1000e") ||
        !qtest_has_device("pcie-root-port") ||
        !qtest_has_device("pcie-pci-bridge")) {
        return 0;
    }

    for (i = 0; i < ARRAY_SIZE(cases); i++) {
        g_autofree char *name = g_strdup_printf("/nic/pci-bus/%u", i);

        qtest_add_data_func(name, &cases[i], test_nic_bus);
    }

    return g_test_run();
}
