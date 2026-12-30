/*
 * QTest testcase for the NewWorld PowerMac KeyLargo timer
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"

#include "libqtest.h"
#include "hw/pci/pci.h"
#include "hw/pci-host/uninorth.h"
#include "qemu/bswap.h"

#define UNINORTH_CONFIG_ADDR     0xf2800000
#define UNINORTH_CONFIG_DATA     0xf2c00000
#define UNINORTH_AGP_CONFIG_ADDR 0xf0800000
#define UNINORTH_AGP_CONFIG_DATA 0xf0c00000
#define UNINORTH_REG_BASE        0xf8000000
#define UNINORTH_AGP_HOST_SLOT   11
#define MACIO_BAR_BASE       0x80000000
#define MACIO_TIMER_LOW      (MACIO_BAR_BASE + 0x15038)
#define MACIO_TIMER_HIGH     (MACIO_BAR_BASE + 0x1503c)
#define MACIO_SCREAMER_CTRL   (MACIO_BAR_BASE + 0x14000)
#define MACIO_SCREAMER_CODEC  (MACIO_BAR_BASE + 0x14010)
#define MACIO_SCREAMER_STATUS (MACIO_BAR_BASE + 0x14020)
#define MACIO_SCREAMER_SWAP   (MACIO_BAR_BASE + 0x14040)
/* KeyLargo's DB-DMA channel 0x10 drives Screamer playback. */
#define MACIO_DBDMA_TX        (MACIO_BAR_BASE + 0x08000 + (0x10U << 7))
#define MACIO_DBDMA_TX_CTRL   (MACIO_DBDMA_TX + 0x00)
#define MACIO_DBDMA_TX_STAT   (MACIO_DBDMA_TX + 0x04)
#define MACIO_DBDMA_TX_CMDPTR (MACIO_DBDMA_TX + 0x0c)
/* KeyLargo's DB-DMA channel 0x12 drives Screamer capture. */
#define MACIO_DBDMA_RX        (MACIO_BAR_BASE + 0x08000 + (0x12U << 7))
#define DBDMA_TEST_DEVSTAT    0x00ffU
#define DBDMA_TEST_RUN        0x8000U
#define DBDMA_TEST_PAUSE      0x4000U
#define DBDMA_TEST_ACTIVE     0x0400U
#define DBDMA_TEST_DEAD       0x0800U
#define SCREAMER_STATUS_FIXED  0x00403100U
#define SAWTOOTH_BRIDGE_SLOT    13
#define SAWTOOTH_SECONDARY_BUS  1
#define SAWTOOTH_MACIO_SLOT     7
#define KEYLARGO_TIMER_FREQ  18432000ULL
#define TIMER_PROBE_NS       1899

static uint32_t read_le32(QTestState *qts, uint64_t addr)
{
    uint8_t buf[4];

    qtest_memread(qts, addr, buf, sizeof(buf));
    return ldl_le_p(buf);
}

static void write_le32(QTestState *qts, uint64_t addr, uint32_t value)
{
    uint8_t buf[4];

    stl_le_p(buf, value);
    qtest_memwrite(qts, addr, buf, sizeof(buf));
}

static uint32_t read_be32(QTestState *qts, uint64_t addr)
{
    uint8_t buf[4];

    qtest_memread(qts, addr, buf, sizeof(buf));
    return ldl_be_p(buf);
}

static void write_be32(QTestState *qts, uint64_t addr, uint32_t value)
{
    uint8_t buf[4];

    stl_be_p(buf, value);
    qtest_memwrite(qts, addr, buf, sizeof(buf));
}

static void write_le16(QTestState *qts, uint64_t addr, uint16_t value)
{
    uint8_t buf[2];

    stw_le_p(buf, value);
    qtest_memwrite(qts, addr, buf, sizeof(buf));
}

static void uninorth_select(QTestState *qts, unsigned slot, unsigned reg)
{
    write_le32(qts, UNINORTH_CONFIG_ADDR,
               (1U << slot) | (reg & ~7U));
}

static void uninorth_agp_select(QTestState *qts, unsigned reg)
{
    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(UNINORTH_AGP_HOST_SLOT, 0) << 8) |
               (reg & ~3U));
}

static uint32_t uninorth_agp_read(QTestState *qts, unsigned reg)
{
    uninorth_agp_select(qts, reg);
    return read_le32(qts, UNINORTH_AGP_CONFIG_DATA + (reg & 3));
}

static void uninorth_agp_write(QTestState *qts, unsigned reg, uint32_t value)
{
    uninorth_agp_select(qts, reg);
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA + (reg & 3), value);
}

static unsigned find_keylargo_slot(QTestState *qts, uint64_t config_addr,
                                   uint64_t config_data)
{
    uint32_t keylargo_id =
        (PCI_DEVICE_ID_APPLE_UNI_N_KEYL << 16) | PCI_VENDOR_ID_APPLE;
    unsigned slot;

    for (slot = 11; slot < 32; slot++) {
        write_le32(qts, config_addr, 1U << slot);
        if (read_le32(qts, config_data) == keylargo_id) {
            return slot;
        }
    }

    g_assert_not_reached();
}

static void map_keylargo(QTestState *qts, unsigned slot,
                         uint64_t config_addr, uint64_t config_data)
{
    write_le32(qts, config_addr, (1U << slot) | PCI_BASE_ADDRESS_0);
    write_le32(qts, config_data, MACIO_BAR_BASE);

    write_le32(qts, config_addr, (1U << slot) | (PCI_COMMAND & ~7U));
    write_le16(qts, config_data + (PCI_COMMAND & 7), PCI_COMMAND_MEMORY);
}

static void uninorth_select_cfa1(QTestState *qts, unsigned bus,
                                 unsigned slot, unsigned reg)
{
    write_le32(qts, UNINORTH_CONFIG_ADDR,
               1U | (bus << 16) | (PCI_DEVFN(slot, 0) << 8) |
               (reg & ~7U));
}

static uint32_t uninorth_read_cfa1(QTestState *qts, unsigned bus,
                                   unsigned slot, unsigned reg)
{
    uninorth_select_cfa1(qts, bus, slot, reg);
    return read_le32(qts, UNINORTH_CONFIG_DATA + (reg & 7));
}

static uint32_t sawtooth_dec_read(QTestState *qts, unsigned reg)
{
    uninorth_select(qts, SAWTOOTH_BRIDGE_SLOT, reg);
    return read_le32(qts, UNINORTH_CONFIG_DATA + (reg & 7));
}

static void sawtooth_dec_write(QTestState *qts, unsigned reg, uint32_t val)
{
    uninorth_select(qts, SAWTOOTH_BRIDGE_SLOT, reg);
    write_le32(qts, UNINORTH_CONFIG_DATA + (reg & 7), val);
}

static void test_sawtooth_dec_config(void)
{
    QTestState *qts = qtest_init("-M powermac3_1 -nodefaults -vga none");

    g_assert_cmphex(sawtooth_dec_read(qts, PCI_VENDOR_ID), ==, 0x00261011);
    g_assert_cmphex(sawtooth_dec_read(qts, PCI_COMMAND) >> 16, ==, 0x02b0);
    g_assert_cmphex(sawtooth_dec_read(qts, PCI_IO_BASE), ==, 0x02a00101);
    g_assert_cmphex(sawtooth_dec_read(qts, PCI_IO_BASE_UPPER16), ==, 0);
    g_assert_cmphex(sawtooth_dec_read(qts, 0x40) >> 16, ==, 0x0200);

    /* The guest can program all ten priority bits, but not reserved bits. */
    uninorth_select(qts, SAWTOOTH_BRIDGE_SLOT, 0x42);
    write_le16(qts, UNINORTH_CONFIG_DATA + 2, 0xffff);
    g_assert_cmphex(sawtooth_dec_read(qts, 0x40) >> 16, ==, 0x03ff);
    sawtooth_dec_write(qts, PCI_IO_BASE_UPPER16, 0x12345678);
    g_assert_cmphex(sawtooth_dec_read(qts, PCI_IO_BASE_UPPER16),
                    ==, 0x12345678);
    sawtooth_dec_write(qts, 0x44, 0xffffffff);
    g_assert_cmphex(sawtooth_dec_read(qts, 0x44), ==, 0);

    qtest_system_reset(qts);
    g_assert_cmphex(sawtooth_dec_read(qts, PCI_IO_BASE_UPPER16), ==, 0);
    g_assert_cmphex(sawtooth_dec_read(qts, 0x40) >> 16, ==, 0x0200);
    g_assert_cmphex(sawtooth_dec_read(qts, PCI_IO_BASE), ==, 0x02a00101);
    qtest_quit(qts);
}

static void map_sawtooth_keylargo(QTestState *qts)
{
    /*
     * PowerMac3,1 puts KeyLargo at bus 1, device 7 behind the DEC 21154
     * at root device 13.  Program the bridge exactly far enough for qtest
     * to reach and map MacIO; firmware normally performs this enumeration.
     */
    uninorth_select(qts, SAWTOOTH_BRIDGE_SLOT, PCI_PRIMARY_BUS);
    write_le32(qts, UNINORTH_CONFIG_DATA,
               (SAWTOOTH_SECONDARY_BUS << 8) |
               (SAWTOOTH_SECONDARY_BUS << 16));

    uninorth_select(qts, SAWTOOTH_BRIDGE_SLOT, PCI_MEMORY_BASE);
    write_le32(qts, UNINORTH_CONFIG_DATA, 0x80008000U);

    uninorth_select(qts, SAWTOOTH_BRIDGE_SLOT, PCI_COMMAND);
    write_le16(qts, UNINORTH_CONFIG_DATA + (PCI_COMMAND & 7),
               PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);

    g_assert_cmphex(
        uninorth_read_cfa1(qts, SAWTOOTH_SECONDARY_BUS,
                           SAWTOOTH_MACIO_SLOT, PCI_VENDOR_ID),
        ==,
        (PCI_DEVICE_ID_APPLE_UNI_N_KEYL << 16) | PCI_VENDOR_ID_APPLE);

    uninorth_select_cfa1(qts, SAWTOOTH_SECONDARY_BUS,
                         SAWTOOTH_MACIO_SLOT, PCI_BASE_ADDRESS_0);
    write_le32(qts, UNINORTH_CONFIG_DATA, MACIO_BAR_BASE);

    uninorth_select_cfa1(qts, SAWTOOTH_SECONDARY_BUS,
                         SAWTOOTH_MACIO_SLOT, PCI_COMMAND);
    write_le16(qts, UNINORTH_CONFIG_DATA + (PCI_COMMAND & 7),
               PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);
}

static void test_keylargo_timer_precision(void)
{
    QTestState *qts;
    uint64_t expected;
    uint32_t actual;
    unsigned slot;
    bool u3 = g_str_equal(qtest_get_arch(), "ppc64");
    uint64_t config_addr = u3 ? UNINORTH_AGP_CONFIG_ADDR : UNINORTH_CONFIG_ADDR;
    uint64_t config_data = u3 ? UNINORTH_AGP_CONFIG_DATA : UNINORTH_CONFIG_DATA;

    /* Mac99 selects U3 for its default 970 CPU on ppc64. */
    qts = qtest_init("-M mac99 -nodefaults -boot c");
    slot = find_keylargo_slot(qts, config_addr, config_data);
    map_keylargo(qts, slot, config_addr, config_data);

    g_assert_cmpint(qtest_clock_set(qts, 0), ==, 0);
    g_assert_cmpint(qtest_clock_set(qts, TIMER_PROBE_NS), ==, TIMER_PROBE_NS);

    expected = TIMER_PROBE_NS * KEYLARGO_TIMER_FREQ / 1000000000ULL;
    actual = read_le32(qts, MACIO_TIMER_LOW);
    g_assert_cmpuint(actual, ==, expected);
    g_assert_cmpuint(read_le32(qts, MACIO_TIMER_HIGH), ==, 0);

    /* A write must not change the free-running counter. */
    write_le32(qts, MACIO_TIMER_LOW, UINT32_MAX);
    write_le32(qts, MACIO_TIMER_HIGH, UINT32_MAX);
    g_assert_cmpuint(read_le32(qts, MACIO_TIMER_LOW), ==, expected);
    g_assert_cmpuint(read_le32(qts, MACIO_TIMER_HIGH), ==, 0);

    if (g_test_slow()) {
        /* At 250 seconds the 32-bit low word has wrapped exactly once. */
        const int64_t ns = 250 * INT64_C(1000000000);
        uint64_t ticks = 250 * KEYLARGO_TIMER_FREQ;

        g_assert_cmpint(qtest_clock_set(qts, ns), ==, ns);
        g_assert_cmphex(read_le32(qts, MACIO_TIMER_LOW), ==, (uint32_t)ticks);
        g_assert_cmphex(read_le32(qts, MACIO_TIMER_HIGH), ==, ticks >> 32);
    }

    qtest_quit(qts);
}

/*
 * QTest MMIO accesses are not issued by a guest execution thread.  Mac99
 * nevertheless has a valid bootstrap CPU_NUMBER (zero) for its sole CPU,
 * independent of the absent current_cpu context.
 */
static void test_mac99_uninorth_boot_cpu(void)
{
    QTestState *qts = qtest_init("-M mac99 -nodefaults");

    g_assert_cmphex(read_be32(qts, UNINORTH_REG_BASE +
                                   UNINORTH_REG_CPU_NUMBER),
                    ==, UNINORTH_CPU_NUMBER_BOOT);
    g_assert_cmphex(read_be32(qts, UNINORTH_REG_BASE +
                                   UNINORTH_REG_VERSION),
                    ==, UNINORTH_VERSION_10A);
    /* Repeated accesses must not inherit a stale vCPU context. */
    g_assert_cmphex(read_be32(qts, UNINORTH_REG_BASE +
                                   UNINORTH_REG_CPU_NUMBER),
                    ==, UNINORTH_CPU_NUMBER_BOOT);

    qtest_quit(qts);
}

static void test_sawtooth_uninorth_registers(void)
{
    QTestState *qts;
    uint32_t clocks = UNINORTH_CLOCK_CNTL_PCI |
                      UNINORTH_CLOCK_CNTL_GMAC |
                      UNINORTH_CLOCK_CNTL_FW;
    uint32_t ctrl = UNINORTH_GART_CTRL_ENABLE |
                    UNINORTH_GART_CTRL_INVAL |
                    UNINORTH_GART_CTRL_2XRESET;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 uses UniNorth 1.0.10, not U3");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c");

    g_assert_cmphex(read_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_VERSION),
                    ==, UNINORTH_VERSION_10A);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_CPU_NUMBER),
                    ==, UNINORTH_CPU_NUMBER_BOOT);

    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_CLOCK_CNTL, clocks);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_CLOCK_CNTL),
                    ==, clocks);

    /*
     * Tiger's AppleUniN driver programs QAckDelay on UniNorth 1.0A.
     * Preserve unrelated arbitration bits during the read/modify/write.
     */
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_ARB_CTRL,
               0x80000000U);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_ARB_CTRL,
               (read_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_ARB_CTRL) &
                ~UNINORTH_ARB_QACK_MASK) | UNINORTH_ARB_QACK_10A);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_ARB_CTRL),
                    ==, 0x80000000U | UNINORTH_ARB_QACK_10A);

    /*
     * Tiger's platform functions toggle AACK bit zero and save/restore
     * VSP soft-reset state during UniNorth power transitions.
     */
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_AACK_CTRL),
                    ==, 0U);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_AACK_CTRL,
               0xffffffffU);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_AACK_CTRL),
                    ==, UNINORTH_AACK_DELAY_ENABLE);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_AACK_CTRL, 0U);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_AACK_CTRL),
                    ==, 0U);

    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_VSP_SOFT_RESET,
               0x12345678U);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE +
                             UNINORTH_REG_VSP_SOFT_RESET),
                    ==, 0x12345678U);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_POWER_MGMT, 2U);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_HW_INIT_STATE, 1U);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE + UNINORTH_REG_POWER_MGMT),
                    ==, 2U);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_POWER_MGMT, 0U);
    write_be32(qts, UNINORTH_REG_BASE + UNINORTH_REG_HW_INIT_STATE, 2U);
    g_assert_cmphex(read_be32(qts,
                             UNINORTH_REG_BASE +
                             UNINORTH_REG_VSP_SOFT_RESET),
                    ==, 0x12345678U);

    uninorth_agp_write(qts, UNINORTH_CFG_GART_BASE, 0x12345020U);
    g_assert_cmphex(uninorth_agp_read(qts, UNINORTH_CFG_GART_BASE),
                    ==, 0x12345020U);

    uninorth_agp_write(qts, UNINORTH_CFG_AGP_BASE, 0x9fffffffU);
    g_assert_cmphex(uninorth_agp_read(qts, UNINORTH_CFG_AGP_BASE),
                    ==, 0x90000000U);
    uninorth_agp_write(qts, UNINORTH_CFG_GART_BASE, 0x12345fffU);
    g_assert_cmphex(uninorth_agp_read(qts, UNINORTH_CFG_GART_BASE),
                    ==, 0x1234507fU);

    uninorth_agp_write(qts, UNINORTH_CFG_GART_CTRL, ctrl | 0x80000000U);
    g_assert_cmphex(uninorth_agp_read(qts, UNINORTH_CFG_GART_CTRL),
                    ==, ctrl);

    g_assert_cmphex(uninorth_agp_read(qts, UNINORTH_CFG_INTERNAL_STATUS),
                    ==, 0);
    uninorth_agp_write(qts, UNINORTH_CFG_INTERNAL_STATUS, 0xffffffffU);
    g_assert_cmphex(uninorth_agp_read(qts, UNINORTH_CFG_INTERNAL_STATUS),
                    ==, 0);

    qtest_quit(qts);
}


static void check_uninorth_native_config(QTestState *qts, uint64_t config_addr,
                                         uint64_t config_data, unsigned slot,
                                         uint32_t expected_id)
{
    uint32_t cfa0 = 1U << slot;
    uint32_t of_bdf = (1U << 31) | (PCI_DEVFN(slot, 0) << 8);

    /* Real UniNorth selects a root slot with a one-hot CFA0 address. */
    write_le32(qts, config_addr, cfa0);
    g_assert_cmphex(read_le32(qts, config_data), ==, expected_id);

    /*
     * Native config data has eight byte lanes. Exercise a write at
     * offset four, then read the same register the OpenBIOS way.
     */
    write_le32(qts, config_addr, cfa0 | (PCI_CACHE_LINE_SIZE & ~7U));
    qtest_writeb(qts, config_data + (PCI_CACHE_LINE_SIZE & 7U), 0x20);
    write_le32(qts, config_addr, of_bdf | PCI_CACHE_LINE_SIZE);
    g_assert_cmphex(qtest_readb(qts, config_data), ==, 0x20);

    /*
     * An inactive or multiply asserted IDSEL must not select a device.
     * In particular, the second case previously reached the lower slot.
     */
    write_le32(qts, config_addr, 0);
    g_assert_cmphex(read_le32(qts, config_data), ==, UINT32_MAX);
    write_le32(qts, config_addr, cfa0 | (1U << (slot + 1)));
    g_assert_cmphex(read_le32(qts, config_data), ==, UINT32_MAX);
    write_le32(qts, config_addr,
               cfa0 | (1U << (slot + 1)) | (PCI_CACHE_LINE_SIZE & ~7U));
    qtest_writeb(qts, config_data + (PCI_CACHE_LINE_SIZE & 7U), 0x40);
    write_le32(qts, config_addr, cfa0 | (PCI_CACHE_LINE_SIZE & ~7U));
    g_assert_cmphex(qtest_readb(qts, config_data + (PCI_CACHE_LINE_SIZE & 7U)),
                    ==, 0x20);

    /* The existing OpenBIOS selector still finds the same device. */
    write_le32(qts, config_addr, of_bdf);
    g_assert_cmphex(read_le32(qts, config_data), ==, expected_id);
}

static void test_sawtooth_uninorth_native_config(void)
{
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64") ||
        !qtest_has_device("ati-rage128p")) {
        g_test_skip("Sawtooth Rage 128 Pro not available");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -vga none "
                     "-device ati-rage128p,bus=pci.0,addr=0x10");
    check_uninorth_native_config(
        qts, UNINORTH_AGP_CONFIG_ADDR, UNINORTH_AGP_CONFIG_DATA, 16,
        (PCI_DEVICE_ID_ATI_RAGE128_PF << 16) | PCI_VENDOR_ID_ATI);
    check_uninorth_native_config(
        qts, 0xf4800000, 0xf4c00000, 11,
        (PCI_DEVICE_ID_APPLE_UNI_N_I_PCI << 16) | PCI_VENDOR_ID_APPLE);
    qtest_quit(qts);
}

/* Inspect the actual rendered pixel, not just the stored CRTC bits. */
static void rage128_expect_first_pixel(QTestState *qts, uint8_t blue)
{
    g_autofree char *filename = NULL;
    g_autofree char *contents = NULL;
    gsize length;
    unsigned width, height, maxval;
    int header = 0;
    int fd = g_file_open_tmp("rage128-depth-XXXXXX", &filename, NULL);
    const uint8_t expected[] = { 0, 0, blue };

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts,
                            "{'execute':'screendump',"
                            "'arguments':{'filename':%s}}", filename);
    g_assert_true(g_file_get_contents(filename, &contents, &length, NULL));
    g_assert_cmpint(unlink(filename), ==, 0);
    g_assert_cmpint(sscanf(contents, "P6 %u %u %u%n",
                          &width, &height, &maxval, &header), ==, 3);
    g_assert_cmpuint(width, ==, 640);
    g_assert_cmpuint(height, ==, 480);
    g_assert_cmpuint(maxval, ==, 255);
    g_assert_cmpint(header, >, 0);
    g_assert_cmpuint(length, ==, header + 1 + width * height * 3);
    g_assert_cmpint(contents[header], ==, '\n');
    g_assert_cmpmem(contents + header + 1, 3, expected, sizeof(expected));
}

/*
 * A real ATI Rage 128 uses native BAR2 CRTC registers. The generic
 * OpenBIOS FCode's Bochs-VBE writes cannot bring up that display.
 */
static void test_sawtooth_rage128_firmware_mmio(void)
{
    const uint32_t ati_id =
        (PCI_DEVICE_ID_ATI_RAGE128_PF << 16) | PCI_VENDOR_ID_ATI;
    const uint32_t ati_mmio = 0xf1000000U;
    const unsigned slot = 16;
    QTestState *qts;
    uint32_t crtc;

    if (g_str_equal(qtest_get_arch(), "ppc64") ||
        !qtest_has_machine("powermac3_1") ||
        !qtest_has_device("ati-rage128p")) {
        g_test_skip("Sawtooth ATI Rage 128 Pro not available");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -vga none "
                     "-device ati-rage128p,bus=pci.0,addr=0x10");

    /* AGP root bus device 0x10: ATI 1002:5046. */
    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(slot, 0) << 8));
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==, ati_id);

    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(slot, 0) << 8) |
               PCI_BASE_ADDRESS_0);
    /* Size the real prefetchable BAR before assigning its address. */
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA, 0xffffffffU);
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==,
                    0xfc000008U);
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA, 0x90000000U);
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==,
                    0x90000008U);

    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(slot, 0) << 8) |
               PCI_BASE_ADDRESS_2);
    /* BAR2 must be a non-prefetchable 16 KiB memory aperture. */
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA, 0xffffffffU);
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==,
                    0xffffc000U);
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA, ati_mmio);
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==,
                    ati_mmio);

    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(slot, 0) << 8) | PCI_COMMAND);
    write_le16(qts, UNINORTH_AGP_CONFIG_DATA,
               PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);

    /* Both register views expose the same PCI identity and geometry. */
    g_assert_cmphex(read_le32(qts, ati_mmio + 0xf00U), ==, ati_id);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x2f00U), ==, ati_id);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x10cU), ==,
                    ati_mmio + 0x2000U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x110U), ==, 0x2000U);

    /*
     * Mac drivers can read the aperture geometry in 8/16/32-bit accesses.
     * Both mirror views must return the corresponding little-endian lane.
     */
    for (unsigned reg = 0xf8; reg <= 0x110; reg += 4) {
        if (reg == 0xfc) {
            continue;
        }
        uint32_t value = read_le32(qts, ati_mmio + reg);

        for (unsigned lane = 0; lane < 4; ++lane) {
            g_assert_cmphex(qtest_readb(qts, ati_mmio + reg + lane), ==,
                            (value >> (8 * lane)) & 0xff);
            g_assert_cmphex(qtest_readb(qts, ati_mmio + 0x2000 + reg + lane),
                            ==, (value >> (8 * lane)) & 0xff);
        }
    }

    /* Partial interrupt control must not restart or disable VBlank. */
    qtest_writeb(qts, ati_mmio + 0x40, 1);
    g_assert_cmphex(qtest_readb(qts, ati_mmio + 0x44) & 1, ==, 1);
    qtest_writeb(qts, ati_mmio + 0x44, 1);
    qtest_writeb(qts, ati_mmio + 0x41, 0x04);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x40), ==, 0x401);
    g_assert_cmphex(qtest_readb(qts, ati_mmio + 0x44) & 1, ==, 0);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(qtest_readb(qts, ati_mmio + 0x44) & 1, ==, 1);
    qtest_writeb(qts, ati_mmio + 0x44, 1);
    write_le32(qts, ati_mmio + 0x40, 0);

    /* The mirrored PCI configuration window remains read-only. */
    write_le32(qts, ati_mmio + 0x2f18U, 0x98000000U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0xf18U), ==, ati_mmio);

    crtc = read_le32(qts, ati_mmio + 0x50U);

    /* The FCode's Bochs VBE offsets have no ATI mode-enable effect. */
    write_le16(qts, ati_mmio + 0x502U, 640U);
    write_le16(qts, ati_mmio + 0x504U, 480U);
    write_le16(qts, ati_mmio + 0x506U, 8U);
    write_le16(qts, ati_mmio + 0x508U, 1U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x50U), ==, crtc);

    /*
     * The native Rage 128 FCode now programs these ATI registers. Check
     * both the framebuffer BAR and the 640x480 CRTC mode path.
     */
    write_le32(qts, 0x90000000U, 0x11223344U);
    g_assert_cmphex(read_le32(qts, 0x90000000U), ==, 0x11223344U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x100U), ==, 0x90000000U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x104U), ==, 0x92000000U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x108U), ==, 0x02000000U);
    g_assert_cmphex(read_le32(qts, 0x92000000U), ==, 0x11223344U);
    write_le32(qts, 0x92fffffcU, 0xaabbccddU);
    g_assert_cmphex(read_le32(qts, 0x90fffffcU), ==, 0xaabbccddU);

    /* BAR relocation must move both views of the same VRAM. */
    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(slot, 0) << 8) |
               PCI_BASE_ADDRESS_0);
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA, 0x94000000U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x100U), ==, 0x94000000U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x104U), ==, 0x96000000U);
    g_assert_cmphex(read_le32(qts, 0x94000000U), ==, 0x11223344U);
    g_assert_cmphex(read_le32(qts, 0x96fffffcU), ==, 0xaabbccddU);

    write_le32(qts, ati_mmio + 0x200U, 0x004f0063U);
    write_le32(qts, ati_mmio + 0x208U, 0x01df020cU);
    write_le32(qts, ati_mmio + 0x22cU, 80U);
    write_le32(qts, ati_mmio + 0x224U, 0U);
    write_le32(qts, ati_mmio + 0x0e0U, 0U);
    write_le32(qts, ati_mmio + 0x058U, 0x00000100U);
    write_le32(qts, ati_mmio + 0x050U, 0x03000200U);
    write_le32(qts, ati_mmio + 0x054U, 0U);

    g_assert_cmphex(read_le32(qts, ati_mmio + 0x200U), ==, 0x004f0063U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x208U), ==, 0x01df020cU);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x22cU), ==, 80U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x050U), ==, 0x03000200U);

    /* Register writes through aperture one must reach aperture zero. */
    write_le32(qts, ati_mmio + 0x2200U, 0x004f0067U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x200U), ==, 0x004f0067U);
    g_assert_cmphex(read_le32(qts, ati_mmio + 0x2050U), ==, 0x03000200U);

    /*
     * OpenBIOS can allocate BAR2 in the coarse AGP window too. Relocate
     * beyond the two BAR0 allocations and verify that register state and
     * self-reported addresses follow the new BAR.
     */
    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR,
               (1U << 31) | (PCI_DEVFN(slot, 0) << 8) |
               PCI_BASE_ADDRESS_2);
    write_le32(qts, UNINORTH_AGP_CONFIG_DATA, 0x98000000U);
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==,
                    0x98000000U);
    g_assert_cmphex(read_le32(qts, 0x98000f00U), ==, ati_id);
    g_assert_cmphex(read_le32(qts, 0x9800010cU), ==, 0x98002000U);
    g_assert_cmphex(read_le32(qts, 0x98002200U), ==, 0x004f0067U);

    /*
     * Keeping native scanout enabled, reinterpret the same memory first
     * as xRGB8888 (blue 31) and then as RGB565 (blue 248).
     */
    write_le32(qts, 0x94000000U, 0x0000001fU);
    write_le32(qts, 0x98000050U, 0x03000600U);
    rage128_expect_first_pixel(qts, 31);
    write_le32(qts, 0x98000050U, 0x03000400U);
    rage128_expect_first_pixel(qts, 248);

    qtest_quit(qts);
}

/* Verify the boot-ready FCR state through actual KeyLargo MMIO. */
static void test_sawtooth_ohci_registers(void)
{
    const uint64_t usb = 0x80080000, firewire = 0x80090000;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }
    qts = qtest_init("-M powermac3_1 -nodefaults -usb");
    map_sawtooth_keylargo(qts);

    /* USB and IEEE-1394 are separate PCI functions behind the bridge. */
    uninorth_select_cfa1(qts, SAWTOOTH_SECONDARY_BUS, 8, PCI_BASE_ADDRESS_0);
    write_le32(qts, UNINORTH_CONFIG_DATA, usb);
    uninorth_select_cfa1(qts, SAWTOOTH_SECONDARY_BUS, 8, PCI_COMMAND);
    write_le16(qts, UNINORTH_CONFIG_DATA + (PCI_COMMAND & 7),
               PCI_COMMAND_MEMORY);
    g_assert_cmphex(read_le32(qts, usb) & 0xff, ==, 0x10);
    write_le32(qts, usb + 0x40, 0xffffffffU);
    g_assert_cmphex(read_le32(qts, usb + 0x40), ==, 0x3fff);
    write_le32(qts, usb + 0x40, 10799);
    g_assert_cmphex(read_le32(qts, usb + 0x40), ==, 10799);
    write_le32(qts, usb + 0x44, 0xffffffffU);
    g_assert_cmphex(read_le32(qts, usb + 0x44), ==, 0xfff);
    write_le32(qts, usb + 0x34, 0xa7782edfU);
    g_assert_cmphex(read_le32(qts, usb + 0x34), ==, 0xa7782edfU);
    write_le32(qts, usb + 0x34, 0x27782edfU);
    g_assert_cmphex(read_le32(qts, usb + 0x34), ==, 0x27782edfU);

    g_assert_cmphex(uninorth_read_cfa1(qts, SAWTOOTH_SECONDARY_BUS,
                                     10, PCI_VENDOR_ID),
                    ==, 0x8019104c);
    uninorth_select_cfa1(qts, SAWTOOTH_SECONDARY_BUS, 10, PCI_BASE_ADDRESS_0);
    write_le32(qts, UNINORTH_CONFIG_DATA, firewire);
    uninorth_select_cfa1(qts, SAWTOOTH_SECONDARY_BUS, 10, PCI_COMMAND);
    write_le16(qts, UNINORTH_CONFIG_DATA + (PCI_COMMAND & 7),
               PCI_COMMAND_MEMORY);
    g_assert_cmphex(read_le32(qts, firewire), ==, 0x00010000);
    /* Without a PHY, no guest write can manufacture self-ID completion. */
    write_le32(qts, firewire + 0x68, 0xffffffffU);
    g_assert_cmphex(read_le32(qts, firewire + 0x68), ==, 0);
    g_assert_cmphex(read_le32(qts, firewire + 0xec), ==, 0xffffffffU);
    qtest_quit(qts);
}

static void test_sawtooth_gmac_reset(void)
{
    const uint64_t cfg = 0xf4800000, data = 0xf4c00000;
    const uint64_t bar = 0xf5000000, swrst = bar + 0x1010;
    const uint32_t slot = 1U << 15;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }
    qts = qtest_init("-M powermac3_1 -nodefaults "
                     "-nic user,model=sungem,mac=52:54:00:12:34:56");
    write_le32(qts, cfg, slot);
    g_assert_cmphex(read_le32(qts, data), ==, 0x0021106b);
    write_le32(qts, cfg, slot | PCI_BASE_ADDRESS_0);
    write_le32(qts, data, bar);
    write_le32(qts, cfg, slot);
    write_le16(qts, data + PCI_COMMAND, PCI_COMMAND_MEMORY);
    g_assert_cmphex(read_le32(qts, bar + 0x6080), ==, 0x3456);
    g_assert_cmphex(read_le32(qts, bar + 0x6084), ==, 0x0012);
    g_assert_cmphex(read_le32(qts, bar + 0x6088), ==, 0x5254);

    /* TX, RX and combined software reset requests must all complete. */
    for (unsigned cmd = 1; cmd <= 3; cmd++) {
        write_le32(qts, swrst, cmd);
        g_assert_cmphex(read_le32(qts, swrst) & 3, ==, 0);
        write_le32(qts, swrst, cmd | 4);
        g_assert_cmphex(read_le32(qts, swrst), ==, 4);
    }
    write_le32(qts, swrst, 0);
    g_assert_cmphex(read_le32(qts, bar + 0x6080), ==, 0x3456);
    qtest_quit(qts);
}

static void test_sawtooth_fcr_reset(void)
{
    const uint64_t fcr = MACIO_BAR_BASE + 0x38;
    const uint32_t ata_mask = 0x6d800000U;
    const uint32_t sawtooth_ata = 0x61800000U;
    uint32_t initial[5];
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults");
    map_sawtooth_keylargo(qts);
    for (unsigned i = 0; i < ARRAY_SIZE(initial); i++) {
        initial[i] = read_le32(qts, fcr + i * 4);
    }
    g_assert_cmphex(initial[1] & ata_mask, ==, sawtooth_ata);
    g_assert_cmphex(initial[1] & 0x68U, ==, 0x68U);

    for (unsigned pass = 0; pass < 2; pass++) {
        /* Simulate guest power-management writes before a reboot. */
        for (unsigned i = 0; i < ARRAY_SIZE(initial); i++) {
            write_le32(qts, fcr + i * 4, i == 4 ? 1 : 0);
            g_assert_cmphex(read_le32(qts, fcr + i * 4), ==,
                            i == 4 ? 1 : 0);
        }
        qtest_system_reset(qts);
        map_sawtooth_keylargo(qts);
        for (unsigned i = 0; i < ARRAY_SIZE(initial); i++) {
            g_assert_cmphex(read_le32(qts, fcr + i * 4), ==, initial[i]);
        }
    }
    qtest_quit(qts);
}

static void test_keylargo_ata_map(gconstpointer opaque)
{
    bool sawtooth = GPOINTER_TO_INT(opaque);
    uint64_t eide = MACIO_BAR_BASE + 0x20200;
    uint64_t ultra = MACIO_BAR_BASE + 0x1f200;
    uint64_t legacy = MACIO_BAR_BASE + 0x21200;
    QTestState *qts;

    if (sawtooth && (g_str_equal(qtest_get_arch(), "ppc64") ||
                     !qtest_has_machine("powermac3_1"))) {
        g_test_skip("PowerMac3,1 not available");
        return;
    }

    qts = qtest_init(sawtooth ? "-M powermac3_1 -nodefaults" :
                               "-M mac99 -nodefaults");
    if (sawtooth) {
        map_sawtooth_keylargo(qts);
    } else {
        bool u3 = g_str_equal(qtest_get_arch(), "ppc64");
        uint64_t config_addr = u3 ? UNINORTH_AGP_CONFIG_ADDR : UNINORTH_CONFIG_ADDR;
        uint64_t config_data = u3 ? UNINORTH_AGP_CONFIG_DATA : UNINORTH_CONFIG_DATA;
        unsigned slot = find_keylargo_slot(qts, config_addr, config_data);

        map_keylargo(qts, slot, config_addr, config_data);
    }

    /* Distinct timing registers let us identify both ATA controllers. */
    write_le32(qts, eide, 0x11223344);
    write_le32(qts, legacy, 0x55667788);
    g_assert_cmphex(read_le32(qts, eide), ==, 0x11223344);
    g_assert_cmphex(read_le32(qts, legacy), ==, 0x55667788);

    if (sawtooth) {
        g_assert_cmphex(read_le32(qts, ultra), ==, 0x55667788);
        write_le32(qts, ultra, 0x0a0b0c0d);
        g_assert_cmphex(read_le32(qts, legacy), ==, 0x0a0b0c0d);
        g_assert_cmphex(read_le32(qts, eide), ==, 0x11223344);
    } else {
        write_le32(qts, ultra, 0x0a0b0c0d);
        g_assert_cmphex(read_le32(qts, legacy), ==, 0x55667788);
    }

    qtest_quit(qts);
}

static void test_sawtooth_screamer_registers(void)
{
    QTestState *qts;
    uint32_t codec_write = (1U << 24) | (1U << 12) | 0x84;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c");
    map_sawtooth_keylargo(qts);

    g_assert_cmphex(read_le32(qts, MACIO_SCREAMER_STATUS),
                    ==, SCREAMER_STATUS_FIXED);

    write_le32(qts, MACIO_SCREAMER_CTRL, 0x211);
    g_assert_cmphex(read_le32(qts, MACIO_SCREAMER_CTRL), ==, 0x211);

    write_le32(qts, MACIO_SCREAMER_CODEC, codec_write);
    g_assert_cmphex(read_le32(qts, MACIO_SCREAMER_CODEC),
                    ==, codec_write & ~(1U << 24));

    write_le32(qts, MACIO_SCREAMER_SWAP, 1);
    g_assert_cmphex(read_le32(qts, MACIO_SCREAMER_SWAP), ==, 1);

    /*
     * Screamer codec register 7 selects a single readback of register 2.
     * The next status read must return the ordinary revision/valid field.
     */
    write_le32(qts, MACIO_SCREAMER_CODEC, (2U << 12) | 0x234);
    write_le32(qts, MACIO_SCREAMER_CODEC, (7U << 12) | (2U << 1) | 1U);
    g_assert_cmphex(read_le32(qts, MACIO_SCREAMER_STATUS), ==, 0x2340);
    g_assert_cmphex(read_le32(qts, MACIO_SCREAMER_STATUS),
                    ==, SCREAMER_STATUS_FIXED);

    qtest_quit(qts);
}

static void test_sawtooth_dbdma_registers(void)
{
    const uint32_t descriptor_addr = 0x00102000;
    const uint32_t next_descriptor = 0x00103000;
    uint32_t status;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c");
    map_sawtooth_keylargo(qts);

    /* CMDPTR may be changed while stopped. */
    write_le32(qts, MACIO_DBDMA_TX_CMDPTR, descriptor_addr);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_CMDPTR),
                    ==, descriptor_addr);

    /* RUN | PAUSE is running but inactive: CMDPTR still must be locked. */
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0xc000c000U);
    status = read_le32(qts, MACIO_DBDMA_TX_STAT);
    g_assert_cmphex(status & (DBDMA_TEST_RUN | DBDMA_TEST_PAUSE |
                              DBDMA_TEST_ACTIVE),
                    ==, DBDMA_TEST_RUN | DBDMA_TEST_PAUSE);
    write_le32(qts, MACIO_DBDMA_TX_CMDPTR, next_descriptor);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_CMDPTR),
                    ==, descriptor_addr);

    /* The upper half of the channel stride is outside the register array. */
    for (unsigned int offset = 0x40; offset < 0x80; offset += 4) {
        write_le32(qts, MACIO_DBDMA_TX + offset, 0xffffffffU);
        g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX + offset), ==, 0);
    }
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_CMDPTR),
                    ==, descriptor_addr);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_STAT), ==, status);

    /* STATUS reflects hardware state; it cannot be overwritten by the CPU. */
    write_le32(qts, MACIO_DBDMA_TX_STAT, 0xffffffffU);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_STAT), ==, status);

    /* Clearing RUN releases CMDPTR for the next descriptor program. */
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0xc0000000U);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_STAT) &
                    (DBDMA_TEST_RUN | DBDMA_TEST_PAUSE | DBDMA_TEST_ACTIVE),
                    ==, 0);
    write_le32(qts, MACIO_DBDMA_TX_CMDPTR, next_descriptor);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_CMDPTR),
                    ==, next_descriptor);

    /* CONTROL updates only the selected software-defined status bits. */
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0x08a508a5U);
    status = read_le32(qts, MACIO_DBDMA_TX_STAT);
    g_assert_cmphex(status & (DBDMA_TEST_DEAD | DBDMA_TEST_DEVSTAT), ==, 0xa5);
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0x00050001U);
    status = read_le32(qts, MACIO_DBDMA_TX_STAT);
    g_assert_cmphex(status & DBDMA_TEST_DEVSTAT, ==, 0xa1);

    qtest_quit(qts);
}

/* Verify a legitimate physical buffer at address zero via Screamer DMA. */
static void test_sawtooth_dbdma_zero_address(void)
{
    const uint32_t descriptor_addr = 0x00104000;
    uint8_t descriptor[32] = { 0 };
    uint8_t complete[16];
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c");
    map_sawtooth_keylargo(qts);

    /* OUTPUT_LAST of one stereo frame from guest physical RAM address 0. */
    stw_le_p(descriptor + 0, 4);
    stw_le_p(descriptor + 2, 0x1000);
    stl_le_p(descriptor + 4, 0);
    /* End the program without executing an unrelated DMA descriptor. */
    stw_le_p(descriptor + 16 + 2, 0x7000);
    qtest_memwrite(qts, descriptor_addr, descriptor, sizeof(descriptor));

    write_le32(qts, MACIO_DBDMA_TX_CMDPTR, descriptor_addr);
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0x80008000U);
    qtest_clock_step(qts, 1000);

    qtest_memread(qts, descriptor_addr, complete, sizeof(complete));
    g_assert_cmphex(lduw_le_p(complete + 12), ==, 0);
    g_assert_cmphex(lduw_le_p(complete + 14) & DBDMA_TEST_DEAD, ==, 0);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_STAT) &
                    (DBDMA_TEST_ACTIVE | DBDMA_TEST_DEAD), ==, 0);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_CMDPTR),
                    ==, descriptor_addr + 16);

    qtest_quit(qts);
}

/* A stream bus error must leave the failed descriptor and residual visible. */
static void test_sawtooth_screamer_dma_fault(void)
{
    const uint32_t descriptor_addr = 0x00106000;
    const uint64_t channels[] = {
        MACIO_DBDMA_TX, MACIO_BAR_BASE + 0x08000 + (0x12U << 7),
    };
    const uint16_t commands[] = { 0x1000, 0x3000 };
    uint8_t descriptor[32] = { 0 };
    uint8_t result[16];
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c -m 128");
    map_sawtooth_keylargo(qts);
    for (unsigned i = 0; i < ARRAY_SIZE(channels); i++) {
        uint64_t chan = channels[i];

        memset(descriptor, 0, sizeof(descriptor));
        stw_le_p(descriptor, 4);
        stw_le_p(descriptor + 2, commands[i]);
        /* Beyond RAM and below the PCI aperture. */
        stl_le_p(descriptor + 4, 0x40000000);
        stw_le_p(descriptor + 18, 0x7000);
        qtest_memwrite(qts, descriptor_addr, descriptor, sizeof(descriptor));
        write_le32(qts, chan + 0x0c, descriptor_addr);
        write_le32(qts, chan, 0x80008000U);
        qtest_clock_step(qts, 1000000);
        g_assert_cmphex(read_le32(qts, chan + 4) &
                        (DBDMA_TEST_ACTIVE | DBDMA_TEST_DEAD),
                        ==, DBDMA_TEST_DEAD);
        g_assert_cmphex(read_le32(qts, chan + 0x0c), ==, descriptor_addr);
        qtest_memread(qts, descriptor_addr, result, sizeof(result));
        g_assert_cmphex(lduw_le_p(result + 12), ==, 4);
        g_assert_cmphex(lduw_le_p(result + 14) &
                        (DBDMA_TEST_ACTIVE | DBDMA_TEST_DEAD),
                        ==, DBDMA_TEST_DEAD);

        /* Reboot and exercise the same direction with valid memory. */
        qtest_system_reset(qts);
        map_sawtooth_keylargo(qts);
        stl_le_p(descriptor + 4, 0x2000);
        qtest_memwrite(qts, descriptor_addr, descriptor, sizeof(descriptor));
        write_le32(qts, chan + 0x0c, descriptor_addr);
        write_le32(qts, chan, 0x80008000U);
        qtest_clock_step(qts, 1000000);
        g_assert_cmphex(read_le32(qts, chan + 4) &
                        (DBDMA_TEST_ACTIVE | DBDMA_TEST_DEAD), ==, 0);
        g_assert_cmphex(read_le32(qts, chan + 0x0c), ==, descriptor_addr + 16);
        qtest_memread(qts, descriptor_addr, result, sizeof(result));
        g_assert_cmphex(lduw_le_p(result + 12), ==, 0);
        qtest_system_reset(qts);
        map_sawtooth_keylargo(qts);
    }
    qtest_quit(qts);
}

/* Reset while Screamer capture is waiting for its sample timer. */
static void test_sawtooth_screamer_rx_reset(void)
{
    const uint32_t descriptor_addr = 0x00107000;
    const uint32_t buffer_addr = 0x00108000;
    uint8_t descriptor[32] = { 0 };
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c");
    map_sawtooth_keylargo(qts);

    stw_le_p(descriptor, 4096);
    stw_le_p(descriptor + 2, 0x3000); /* INPUT_LAST */
    stl_le_p(descriptor + 4, buffer_addr);
    stw_le_p(descriptor + 18, 0x7000); /* STOP */
    qtest_memwrite(qts, descriptor_addr, descriptor, sizeof(descriptor));
    write_le32(qts, buffer_addr, 0xdeadbeefU);
    write_le32(qts, MACIO_DBDMA_RX + 0x0c, descriptor_addr);
    write_le32(qts, MACIO_DBDMA_RX, 0x80008000U);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_RX + 0x0c), ==, descriptor_addr);
    g_assert_cmphex(read_le32(qts, buffer_addr), ==, 0xdeadbeefU);

    qtest_system_reset(qts);
    map_sawtooth_keylargo(qts);

    stw_le_p(descriptor, 4);
    qtest_memwrite(qts, descriptor_addr, descriptor, sizeof(descriptor));
    write_le32(qts, buffer_addr, 0xdeadbeefU);
    write_le32(qts, MACIO_DBDMA_RX + 0x0c, descriptor_addr);
    write_le32(qts, MACIO_DBDMA_RX, 0x80008000U);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(read_le32(qts, buffer_addr), ==, 0);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_RX + 0x0c),
                    ==, descriptor_addr + 16);
    qtest_quit(qts);
}

static void test_sawtooth_dbdma_fetch_and_fault(void)
{
    const uint32_t addr = 0x00105000;
    uint8_t descriptor[32] = { 0 };
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -boot c");
    map_sawtooth_keylargo(qts);

    /* Publish CMDPTR before finalizing the descriptor program. */
    stw_le_p(descriptor + 2, 0x7000);
    stw_le_p(descriptor + 18, 0x7000);
    qtest_memwrite(qts, addr, descriptor, sizeof(descriptor));
    write_le32(qts, MACIO_DBDMA_TX_CMDPTR, addr);
    stw_le_p(descriptor + 2, 0x6000);
    qtest_memwrite(qts, addr, descriptor, sizeof(descriptor));

    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0x80008000U);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_CMDPTR), ==, addr + 16);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_STAT) &
                    (DBDMA_TEST_ACTIVE | DBDMA_TEST_DEAD), ==, 0);

    /* A reserved opcode must fault rather than leave the channel active. */
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0x80000000U);
    stw_le_p(descriptor + 2, 0xf000);
    qtest_memwrite(qts, addr, descriptor, sizeof(descriptor));
    write_le32(qts, MACIO_DBDMA_TX_CMDPTR, addr);
    write_le32(qts, MACIO_DBDMA_TX_CTRL, 0x80008000U);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(read_le32(qts, MACIO_DBDMA_TX_STAT) &
                    (DBDMA_TEST_ACTIVE | DBDMA_TEST_DEAD),
                    ==, DBDMA_TEST_DEAD);

    qtest_quit(qts);
}

static void test_sawtooth_ata_dma_latch(void)
{
    const uint64_t reg[] = {
        MACIO_BAR_BASE + 0x20300,
        MACIO_BAR_BASE + 0x1f300,
    };
    const uint32_t dma = 0x80000000U;
    const uint32_t intrq = 0x40000000U;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults");
    map_sawtooth_keylargo(qts);

    for (unsigned i = 0; i < ARRAY_SIZE(reg); i++) {
        g_autofree char *path = g_strdup_printf("ide[%u]", i);

        g_assert_cmphex(read_le32(qts, reg[i]), ==, 0);
        qtest_set_irq_in(qts, path, NULL, 0, 1);
        qtest_set_irq_in(qts, path, NULL, 0, 0);
        g_assert_cmphex(read_le32(qts, reg[i]), ==, dma);
        g_assert_cmphex(read_le32(qts, reg[i ^ 1]), ==, 0);

        qtest_set_irq_in(qts, path, NULL, 1, 1);
        g_assert_cmphex(read_le32(qts, reg[i]), ==, dma | intrq);
        write_le32(qts, reg[i], 0);
        g_assert_cmphex(read_le32(qts, reg[i]), ==, dma | intrq);
        write_le32(qts, reg[i], dma);
        g_assert_cmphex(read_le32(qts, reg[i]), ==, intrq);
        qtest_set_irq_in(qts, path, NULL, 1, 0);
        g_assert_cmphex(read_le32(qts, reg[i]), ==, 0);
    }

    /* A hardware reset discards outstanding DMA status on both channels. */
    for (unsigned i = 0; i < ARRAY_SIZE(reg); i++) {
        g_autofree char *path = g_strdup_printf("ide[%u]", i);

        qtest_set_irq_in(qts, path, NULL, 0, 1);
        qtest_set_irq_in(qts, path, NULL, 0, 0);
    }
    qtest_system_reset(qts);
    map_sawtooth_keylargo(qts);
    for (unsigned i = 0; i < ARRAY_SIZE(reg); i++) {
        g_assert_cmphex(read_le32(qts, reg[i]), ==, 0);
    }
    qtest_quit(qts);
}

static void test_sawtooth_ata_intrq(void)
{
    const uint64_t base[] = {
        MACIO_BAR_BASE + 0x20000,
        MACIO_BAR_BASE + 0x1f000,
    };
    const uint32_t intrq = 0x40000000U;
    const uint8_t nien = 0x02;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults "
                     "-drive if=ide,index=0,format=raw,file.driver=null-co,"
                     "file.size=1048576,file.read-zeroes=on "
                     "-drive if=ide,index=2,format=raw,file.driver=null-co,"
                     "file.size=1048576,file.read-zeroes=on");
    map_sawtooth_keylargo(qts);

    for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
        uint64_t ata = base[i];

        /* IDENTIFY completes while INTRQ is masked. */
        qtest_writeb(qts, ata + 0x160, nien);
        qtest_writeb(qts, ata + 0x60, 0xe0);
        qtest_writeb(qts, ata + 0x70, 0xec);
        g_assert_cmphex(qtest_readb(qts, ata + 0x160) & 0x08, ==, 0x08);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);

        /* Unmasking restores the pending line; alternate status is passive. */
        qtest_writeb(qts, ata + 0x160, 0);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, intrq);
        qtest_readb(qts, ata + 0x160);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, intrq);

        /* The separate DMA latch acknowledgement must not clear ATA INTRQ. */
        write_le32(qts, ata + 0x300, 0x80000000U);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, intrq);

        qtest_writeb(qts, ata + 0x160, nien);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);
        qtest_writeb(qts, ata + 0x160, 0);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, intrq);

        /* A normal status read acknowledges even with nIEN set. */
        qtest_writeb(qts, ata + 0x160, nien);
        qtest_readb(qts, ata + 0x70);
        qtest_writeb(qts, ata + 0x160, 0);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);
        for (unsigned j = 0; j < 256; j++) {
            qtest_readw(qts, ata);
        }

        /* Leave a pending interrupt on each channel for the reset test. */
        qtest_writeb(qts, ata + 0x70, 0xec);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, intrq);
    }

    /* Reset one channel without acknowledging the other. */
    for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
        uint64_t ata = base[i];

        qtest_writeb(qts, ata + 0x160, nien | 0x04);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);
        if (i == 0) {
            g_assert_cmphex(read_le32(qts, base[1] + 0x300) & intrq,
                            ==, intrq);
        }
        qtest_clock_step(qts, 5000);
        /* The reset BH must not release the guest-driven SRST bit. */
        g_assert_cmphex(qtest_readb(qts, ata + 0x160), ==, 0x80);
        g_assert_cmphex(qtest_readb(qts, ata + 0x70), ==, 0x80);
        qtest_writeb(qts, ata + 0x160, 0x04); /* unmask with SRST held */
        qtest_writeb(qts, ata + 0x70, 0xec); /* IDENTIFY must be ignored */
        qtest_clock_step(qts, 5000);
        g_assert_cmphex(qtest_readb(qts, ata + 0x160), ==, 0x80);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);

        qtest_writeb(qts, ata + 0x160, 0);
        qtest_clock_step(qts, 2000000);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);
        qtest_writeb(qts, ata + 0x60, 0xe0);
        qtest_writeb(qts, ata + 0x70, 0xec);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, intrq);
        qtest_readb(qts, ata + 0x70);
        g_assert_cmphex(read_le32(qts, ata + 0x300) & intrq, ==, 0);
    }

    qtest_quit(qts);
}

static void test_sawtooth_openpic_arbitration(void)
{
    const uint64_t pic = MACIO_BAR_BASE + 0x40000;
    const uint64_t ctpr = pic + 0x20080;
    const uint64_t iack = pic + 0x200a0;
    const uint64_t eoi = pic + 0x200b0;
    const uint64_t src0 = pic + 0x10000 + 13 * 0x20;
    const uint64_t src1 = pic + 0x10000 + 14 * 0x20;
    const uint64_t ata0 = MACIO_BAR_BASE + 0x20000;
    const uint64_t ata1 = MACIO_BAR_BASE + 0x1f000;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults "
                     "-drive if=ide,index=0,format=raw,file.driver=null-co,"
                     "file.size=1048576,file.read-zeroes=on "
                     "-drive if=ide,index=2,format=raw,file.driver=null-co,"
                     "file.size=1048576,file.read-zeroes=on");
    map_sawtooth_keylargo(qts);

    /* Queue an edge with no destination, then route it to CPU 0. */
    write_le32(qts, src0, 0x00850031);
    write_le32(qts, src0 + 0x10, 0);
    write_le32(qts, ctpr, 0);
    qtest_writeb(qts, ata0 + 0x60, 0xe0);
    qtest_writeb(qts, ata0 + 0x70, 0xec);
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    write_le32(qts, src0 + 0x10, 1);

    /* A blocked IACK must not discard the edge. */
    write_le32(qts, ctpr, 5);
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    write_le32(qts, ctpr, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0x31);
    qtest_readb(qts, ata0 + 0x70);
    for (unsigned j = 0; j < 256; j++) {
        qtest_readw(qts, ata0);
    }

    /* A lower-priority level source waits behind the in-service edge. */
    write_le32(qts, src1, 0x00c30032);
    write_le32(qts, src1 + 0x10, 1);
    qtest_writeb(qts, ata1 + 0x60, 0xe0);
    qtest_writeb(qts, ata1 + 0x70, 0xec);
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    write_le32(qts, ctpr, 3);
    write_le32(qts, eoi, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    write_le32(qts, ctpr, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0x32);

    /* An asserted level may be delivered again after EOI, not before. */
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    write_le32(qts, eoi, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0x32);
    qtest_readb(qts, ata1 + 0x70);
    write_le32(qts, eoi, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    qtest_quit(qts);
}

static void test_sawtooth_via_port_a(gconstpointer opaque)
{
    bool pmu = GPOINTER_TO_INT(opaque);
    const char *via = pmu ? "mos6522-pmu" : "mos6522-cuda";
    const uint64_t base = MACIO_BAR_BASE + 0x16000;
    const uint64_t ora = base + 0x200;
    const uint64_t ddra = base + 0x600;
    const uint64_t pcr = base + 0x1800;
    const uint64_t ifr = base + 0x1a00;
    const uint64_t anh = base + 0x1e00;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init(pmu ? "-M powermac3_1,via=pmu -nodefaults" :
                          "-M powermac3_1,via=cuda -nodefaults");
    map_sawtooth_keylargo(qts);

    /* Preload ORA while all pins are inputs, then enable output bits. */
    qtest_writeb(qts, ddra, 0);
    qtest_writeb(qts, anh, 0xa5);
    qtest_writeb(qts, ddra, 0xff);
    g_assert_cmphex(qtest_readb(qts, anh), ==, 0xa5);
    qtest_writeb(qts, ddra, 0x0f);
    qtest_writeb(qts, ora, 0x3c);
    g_assert_cmphex(qtest_readb(qts, anh) & 0x0f, ==, 0x0c);
    qtest_writeb(qts, ddra, 0xff);
    g_assert_cmphex(qtest_readb(qts, anh), ==, 0x3c);

    /* CA1 and CA2 positive-edge inputs. */
    qtest_writeb(qts, pcr, 0x05);
    qtest_set_irq_in(qts, via, NULL, 0, 0);
    qtest_set_irq_in(qts, via, NULL, 1, 0);
    qtest_writeb(qts, ifr, 0x03);
    qtest_set_irq_in(qts, via, NULL, 0, 1);
    qtest_set_irq_in(qts, via, NULL, 1, 1);
    g_assert_cmphex(qtest_readb(qts, ifr) & 3, ==, 3);
    qtest_readb(qts, anh);
    qtest_writeb(qts, anh, 0x5a);
    g_assert_cmphex(qtest_readb(qts, ifr) & 3, ==, 3);
    g_assert_cmphex(qtest_readb(qts, ora), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, ifr) & 3, ==, 0);

    /* CA2 independent positive-edge input must not be acknowledged by ORA. */
    qtest_writeb(qts, pcr, 0x07);
    qtest_set_irq_in(qts, via, NULL, 0, 0);
    qtest_set_irq_in(qts, via, NULL, 1, 0);
    qtest_set_irq_in(qts, via, NULL, 0, 1);
    qtest_set_irq_in(qts, via, NULL, 1, 1);
    qtest_writeb(qts, ora, 0);
    g_assert_cmphex(qtest_readb(qts, ifr) & 3, ==, 1);

    qtest_quit(qts);
}

static void test_sawtooth_via_cb2(gconstpointer opaque)
{
    bool pmu = GPOINTER_TO_INT(opaque);
    const char *via = pmu ? "mos6522-pmu" : "mos6522-cuda";
    const uint64_t base = MACIO_BAR_BASE + 0x16000;
    const uint64_t orb = base;
    const uint64_t sr = base + 0x1400;
    const uint64_t acr = base + 0x1600;
    const uint64_t pcr = base + 0x1800;
    const uint64_t ifr = base + 0x1a00;
    const uint64_t ier = base + 0x1c00;
    const uint8_t cb2 = 0x08, shift = 0x04;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64") ||
        !qtest_has_machine("powermac3_1")) {
        g_test_skip("PowerMac3,1 unavailable");
        return;
    }

    qts = qtest_init(pmu ? "-M powermac3_1,via=pmu -nodefaults" :
                          "-M powermac3_1,via=cuda -nodefaults");
    map_sawtooth_keylargo(qts);
    qtest_writeb(qts, acr, 0);
    qtest_writeb(qts, ier, 0x80 | cb2);

    /* Test both edges for all eight PCR modes. */
    for (unsigned mode = 0; mode < 8; mode++) {
        qtest_writeb(qts, pcr, mode << 5);
        qtest_set_irq_in(qts, via, NULL, 3, 0);
        qtest_writeb(qts, ifr, 0x7f);
        qtest_set_irq_in(qts, via, NULL, 3, 1);
        g_assert_cmphex(qtest_readb(qts, ifr) & (0x80 | cb2), ==,
                        mode < 4 && (mode & 2) ? 0x80 | cb2 : 0);
        qtest_writeb(qts, ifr, cb2);
        qtest_set_irq_in(qts, via, NULL, 3, 0);
        g_assert_cmphex(qtest_readb(qts, ifr) & (0x80 | cb2), ==,
                        mode < 4 && !(mode & 2) ? 0x80 | cb2 : 0);
    }

    /* Reading ORB acknowledges normal input, but not independent input. */
    for (unsigned mode = 2; mode <= 3; mode++) {
        qtest_writeb(qts, pcr, mode << 5);
        qtest_set_irq_in(qts, via, NULL, 3, 0);
        qtest_writeb(qts, ifr, cb2);
        qtest_set_irq_in(qts, via, NULL, 3, 1);
        qtest_readb(qts, orb);
        g_assert_cmphex(qtest_readb(qts, ifr) & cb2, ==,
                        mode == 3 ? cb2 : 0);
    }

    /* Serial data edges do not generate PCR-controlled CB2 interrupts. */
    qtest_writeb(qts, pcr, 0x40);
    for (unsigned mode = 1; mode < 8; mode++) {
        qtest_writeb(qts, acr, mode << 2);
        qtest_set_irq_in(qts, via, NULL, 3, 0);
        qtest_writeb(qts, ifr, 0x7f);
        qtest_set_irq_in(qts, via, NULL, 3, 1);
        g_assert_cmphex(qtest_readb(qts, ifr) & cb2, ==, 0);
    }

    /* Board-level byte completion still uses SR_INT, not CB2_INT. */
    qtest_writeb(qts, ier, 0x80 | shift);
    qtest_set_irq_in(qts, via, NULL, 2, 1);
    g_assert_cmphex(qtest_readb(qts, ifr) & (0x80 | shift | cb2), ==,
                    0x80 | shift);
    qtest_writeb(qts, sr, 0x5a);
    g_assert_cmphex(qtest_readb(qts, ifr) & (0x80 | shift | cb2), ==, 0);
    qtest_set_irq_in(qts, via, NULL, 2, 1);
    g_assert_cmphex(qtest_readb(qts, sr), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, ifr) & (0x80 | shift | cb2), ==, 0);

    /* Returning to parallel mode restores CB2 edge detection. */
    qtest_writeb(qts, acr, 0);
    qtest_set_irq_in(qts, via, NULL, 3, 0);
    qtest_set_irq_in(qts, via, NULL, 3, 1);
    g_assert_cmphex(qtest_readb(qts, ifr) & cb2, ==, cb2);
    qtest_quit(qts);
}

static void test_sawtooth_via_clock(gconstpointer opaque)
{
    bool pmu = GPOINTER_TO_INT(opaque);
    const uint64_t base = MACIO_BAR_BASE + 0x16000;
    const uint64_t t2lo = base + 0x1000;
    const uint64_t t2hi = base + 0x1200;
    const uint64_t acr = base + 0x1600;
    const uint64_t ifr = base + 0x1a00;
    const uint64_t ier = base + 0x1c00;
    uint16_t count;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit NewWorld machine");
        return;
    }

    qts = qtest_init(pmu ? "-M powermac3_1,via=pmu -nodefaults" :
                          "-M powermac3_1,via=cuda -nodefaults");
    map_sawtooth_keylargo(qts);

    /* A nonzero epoch catches timebase ticks used as nanoseconds. */
    qtest_clock_step(qts, 2000000000LL);
    qtest_writeb(qts, acr, 0);
    qtest_writeb(qts, ier, 0xa0);
    qtest_writeb(qts, t2lo, 0xff);
    qtest_writeb(qts, t2hi, 0xff);

    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readb(qts, ifr) & 0xa0, ==, 0);
    count = qtest_readb(qts, t2hi) << 8;
    count |= qtest_readb(qts, t2lo);
    g_assert_cmpuint(count, >=, 65535 - 785);
    g_assert_cmpuint(count, <=, 65535 - 782);

    /* CUDA's former 64-bit product overflowed before this sample. */
    qtest_clock_step(qts, 59000000);
    g_assert_cmphex(qtest_readb(qts, ifr) & 0xa0, ==, 0);
    count = qtest_readb(qts, t2hi) << 8;
    count |= qtest_readb(qts, t2lo);
    g_assert_cmpuint(count, >=, 65535 - 47005);
    g_assert_cmpuint(count, <=, 65535 - 46998);

    qtest_clock_step(qts, 30000000);
    g_assert_cmphex(qtest_readb(qts, ifr) & 0x20, ==, 0x20);
    qtest_readb(qts, t2lo);
    g_assert_cmphex(qtest_readb(qts, ifr) & 0x20, ==, 0);
    qtest_quit(qts);
}

static void test_sawtooth_agp_selection(gconstpointer opaque)
{
    const char *vga = opaque;
    const uint32_t ati_id =
        (PCI_DEVICE_ID_ATI_RAGE128_PF << 16) | PCI_VENDOR_ID_ATI;
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64") ||
        !qtest_has_device("ati-rage128p")) {
        g_test_skip("Sawtooth Rage 128 unavailable");
        return;
    }

    qts = qtest_initf("-M powermac3_1 -nodefaults -vga %s", vga);
    /* Native CFA0 on AGP, then the same slot on the main PCI root. */
    write_le32(qts, UNINORTH_AGP_CONFIG_ADDR, 1U << 16);
    g_assert_cmphex(read_le32(qts, UNINORTH_AGP_CONFIG_DATA), ==, ati_id);
    write_le32(qts, UNINORTH_CONFIG_ADDR, 1U << 16);
    g_assert_cmphex(read_le32(qts, UNINORTH_CONFIG_DATA), !=, ati_id);
    qtest_quit(qts);
}

static void test_sawtooth_agp_shared_irq(void)
{
    const uint64_t pic = MACIO_BAR_BASE + 0x40000;
    const uint64_t src = pic + 0x10000 + 0x1b * 0x20;
    const uint64_t ctpr = pic + 0x20080;
    const uint64_t iack = pic + 0x200a0;
    const uint64_t eoi = pic + 0x200b0;
    const char *gate = "/machine/pci-irq-or0";
    QTestState *qts;

    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        g_test_skip("PowerMac3,1 is a 32-bit machine");
        return;
    }

    qts = qtest_init("-M powermac3_1 -nodefaults -vga none");
    map_sawtooth_keylargo(qts);
    write_le32(qts, src, 0x00c50041);
    write_le32(qts, src + 0x10, 1);
    write_le32(qts, ctpr, 0);

    /* Simulate two root outputs sharing one level-sensitive IRQ. */
    qtest_set_irq_in(qts, gate, NULL, 1, 1); /* AGP */
    qtest_set_irq_in(qts, gate, NULL, 0, 1); /* main PCI */
    g_assert_cmphex(read_le32(qts, iack), ==, 0x41);
    qtest_set_irq_in(qts, gate, NULL, 0, 0);
    write_le32(qts, eoi, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0x41);

    /* Internal PCI still holds the line when AGP deasserts. */
    qtest_set_irq_in(qts, gate, NULL, 2, 1);
    qtest_set_irq_in(qts, gate, NULL, 1, 0);
    write_le32(qts, eoi, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0x41);
    qtest_set_irq_in(qts, gate, NULL, 2, 0);
    write_le32(qts, eoi, 0);
    g_assert_cmphex(read_le32(qts, iack), ==, 0xff);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("mac99")) {
        qtest_add_func("/ppc/macio/keylargo-timer-precision",
                       test_keylargo_timer_precision);
        qtest_add_func("/ppc/uninorth/mac99-boot-cpu",
                       test_mac99_uninorth_boot_cpu);
    }
    if (qtest_has_machine("powermac3_1")) {
        qtest_add_func("/ppc/uninorth/sawtooth-dec-config",
                       test_sawtooth_dec_config);
        qtest_add_func("/ppc/uninorth/sawtooth-registers",
                       test_sawtooth_uninorth_registers);
        qtest_add_func("/ppc/uninorth/sawtooth-native-config",
                       test_sawtooth_uninorth_native_config);
        qtest_add_func("/ppc/display/sawtooth-rage128-firmware-mmio",
                       test_sawtooth_rage128_firmware_mmio);
        qtest_add_data_func("/ppc/display/sawtooth-agp-std", "std",
                            test_sawtooth_agp_selection);
        qtest_add_data_func("/ppc/display/sawtooth-agp-ati", "ati",
                            test_sawtooth_agp_selection);
        qtest_add_func("/ppc/uninorth/sawtooth-agp-shared-irq",
                       test_sawtooth_agp_shared_irq);
        qtest_add_data_func("/ppc/macio/mac99-ata-map", GINT_TO_POINTER(0),
                            test_keylargo_ata_map);
        qtest_add_data_func("/ppc/macio/sawtooth-ata-map", GINT_TO_POINTER(1),
                            test_keylargo_ata_map);
        qtest_add_func("/ppc/macio/sawtooth-ohci-registers",
                       test_sawtooth_ohci_registers);
        qtest_add_func("/ppc/macio/sawtooth-gmac-reset",
                       test_sawtooth_gmac_reset);
        qtest_add_func("/ppc/macio/sawtooth-fcr-reset",
                       test_sawtooth_fcr_reset);
        qtest_add_func("/ppc/macio/sawtooth-screamer-registers",
                       test_sawtooth_screamer_registers);
        qtest_add_func("/ppc/macio/sawtooth-screamer-dma-fault",
                       test_sawtooth_screamer_dma_fault);
        qtest_add_func("/ppc/macio/sawtooth-screamer-rx-reset",
                       test_sawtooth_screamer_rx_reset);
        qtest_add_func("/ppc/macio/sawtooth-dbdma-registers",
                       test_sawtooth_dbdma_registers);
        qtest_add_func("/ppc/macio/sawtooth-dbdma-zero-address",
                       test_sawtooth_dbdma_zero_address);
        qtest_add_func("/ppc/macio/sawtooth-dbdma-fetch-and-fault",
                       test_sawtooth_dbdma_fetch_and_fault);
        qtest_add_func("/ppc/macio/sawtooth-ata-intrq",
                       test_sawtooth_ata_intrq);
        qtest_add_func("/ppc/macio/sawtooth-ata-dma-latch",
                       test_sawtooth_ata_dma_latch);
        qtest_add_func("/ppc/openpic/sawtooth-arbitration",
                       test_sawtooth_openpic_arbitration);
        qtest_add_data_func("/ppc/macio/sawtooth-via-port-a-pmu",
                            GINT_TO_POINTER(1), test_sawtooth_via_port_a);
        qtest_add_data_func("/ppc/macio/sawtooth-via-port-a-cuda",
                            GINT_TO_POINTER(0), test_sawtooth_via_port_a);
        qtest_add_data_func("/ppc/macio/sawtooth-via-cb2-pmu",
                            GINT_TO_POINTER(1), test_sawtooth_via_cb2);
        qtest_add_data_func("/ppc/macio/sawtooth-via-cb2-cuda",
                            GINT_TO_POINTER(0), test_sawtooth_via_cb2);
        qtest_add_data_func("/ppc/macio/sawtooth-via-clock-pmu",
                            GINT_TO_POINTER(1), test_sawtooth_via_clock);
        qtest_add_data_func("/ppc/macio/sawtooth-via-clock-cuda",
                            GINT_TO_POINTER(0), test_sawtooth_via_clock);
    }
    return g_test_run();
}
