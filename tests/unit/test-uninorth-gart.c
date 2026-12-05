/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/pci-host/uninorth-gart.h"

static uint8_t ram[0x10000];

static bool test_ram(void *opaque, uint32_t addr, void *buf,
                     size_t len, bool write)
{
    if (addr > sizeof(ram) || len > sizeof(ram) - addr) {
        return false;
    }
    if (write) {
        memcpy(ram + addr, buf, len);
    } else {
        memcpy(buf, ram + addr, len);
    }
    return true;
}

static void set_pte(unsigned index, uint32_t pte)
{
    for (unsigned i = 0; i < 4; i++) {
        ram[0x1000 + index * 4 + i] = pte >> (i * 8);
    }
}

static void test_gart(void)
{
    uint8_t buf[4] = { 1, 2, 3, 4 };
    const uint32_t table = 0x1001;
    const uint32_t base = 0x90000000;

    memset(ram, 0, sizeof(ram));
    set_pte(0, 0x3001);
    set_pte(1, 0x7001);
    g_assert_true(uninorth_gart_rw(table, base, true, base + 0xffe,
                                  buf, 4, true, test_ram, NULL));
    g_assert_cmpuint(ram[0x3ffe], ==, 1);
    g_assert_cmpuint(ram[0x3fff], ==, 2);
    g_assert_cmpuint(ram[0x7000], ==, 3);
    g_assert_cmpuint(ram[0x7001], ==, 4);
    memset(buf, 0, sizeof(buf));
    g_assert_true(uninorth_gart_rw(table, base, true, base + 0xffe,
                                  buf, 4, false, test_ram, NULL));
    g_assert_cmpmem(buf, 4, ((uint8_t[]){ 1, 2, 3, 4 }), 4);

    /* Reprogramming a PTE is visible immediately in the uncached model. */
    set_pte(0, 0x5001);
    ram[0x5000] = 0xa5;
    g_assert_true(uninorth_gart_rw(table, base, true, base,
                                  buf, 1, false, test_ram, NULL));
    g_assert_cmpuint(buf[0], ==, 0xa5);
    set_pte(0, 1); /* RAM page zero is valid. */
    ram[0] = 0x5a;
    g_assert_true(uninorth_gart_rw(table, 0, true, 0,
                                  buf, 1, false, test_ram, NULL));
    g_assert_cmpuint(buf[0], ==, 0x5a);

    set_pte(0, 0);
    g_assert_false(uninorth_gart_rw(table, base, true, base,
                                   buf, 1, false, test_ram, NULL));
    set_pte(0, 0x10001);
    g_assert_false(uninorth_gart_rw(table, base, true, base,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(table, base, false, base,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(0x1003, base, true, base,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(0x1000, base, true, base,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(0xfffff040, base, true, base,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(table, base, true, base - 1,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(table, base, true, base + 0x400000,
                                   buf, 1, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(table, base, true, base + 0x3ffffe,
                                   buf, 4, false, test_ram, NULL));
    g_assert_false(uninorth_gart_rw(table, base, true, UINT64_MAX,
                                   buf, 4, false, test_ram, NULL));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/uninorth/gart", test_gart);
    return g_test_run();
}
