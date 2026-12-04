/*
 * qtest fw_cfg test case
 *
 * Copyright IBM, Corp. 2012-2013
 *
 * Authors:
 *  Anthony Liguori   <aliguori@us.ibm.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"

#include "libqtest.h"
#include "standard-headers/linux/qemu_fw_cfg.h"
#include "libqos/fw_cfg.h"
#include "qemu/bswap.h"
#include "qemu/units.h"

static uint64_t ram_size = 128 << 20;
static uint16_t nb_cpus = 1;
static uint16_t max_cpus = 1;
static uint64_t nb_nodes = 0;
static uint16_t boot_menu = 0;

static void test_fw_cfg_signature(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;
    char buf[5];

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    qfw_cfg_get(fw_cfg, FW_CFG_SIGNATURE, buf, 4);
    buf[4] = 0;

    g_assert_cmpstr(buf, ==, "QEMU");
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

/* Selection failures and reads beyond an item must still return zeros. */
static void test_fw_cfg_read_boundaries(void)
{
    QTestState *s = qtest_init("");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t buf[8];
    static const uint8_t expected[8] = { 'Q', 'E', 'M', 'U', 0, 0, 0, 0 };
    static const uint8_t zeros[8] = { 0 };

    qfw_cfg_get(fw_cfg, FW_CFG_SIGNATURE, buf, sizeof(buf));
    g_assert_cmpmem(buf, sizeof(buf), expected, sizeof(expected));

    qfw_cfg_read_data(fw_cfg, buf, sizeof(buf));
    g_assert_cmpmem(buf, sizeof(buf), zeros, sizeof(zeros));

    qfw_cfg_get(fw_cfg, UINT16_MAX, buf, sizeof(buf));
    g_assert_cmpmem(buf, sizeof(buf), zeros, sizeof(zeros));

    /* A valid selection resets the read cursor after an invalid key. */
    qfw_cfg_get(fw_cfg, FW_CFG_SIGNATURE, buf, sizeof(buf));
    g_assert_cmpmem(buf, sizeof(buf), expected, sizeof(expected));

    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

/* Exercise the PC I/O DMA transport using SeaBIOS-style low-only writes. */
static void test_pc_fw_cfg_dma_reset(void)
{
    QTestState *s = qtest_init("-M pc -m 128M -nodefaults");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    const uint32_t desc = 0x100000, data = 0x101000;
    const uint8_t expected[] = { 'Q', 'E', 'M', 'U', 0, 0, 0, 0 };
    uint8_t actual[sizeof(expected)];
    struct fw_cfg_dma_access access = {
        .control = cpu_to_be32((FW_CFG_SIGNATURE << 16) |
                               FW_CFG_DMA_CTL_SELECT | FW_CFG_DMA_CTL_READ),
        .length = cpu_to_be32(sizeof(expected)),
        .address = cpu_to_be64(data),
    };

    g_assert(qfw_cfg_get_u32(fw_cfg, FW_CFG_ID) & FW_CFG_VERSION_DMA);

    /* Leave a high half pending, then reset before triggering DMA. */
    qtest_outl(s, 0x514, cpu_to_be32(1));
    qtest_system_reset(s);
    qtest_memwrite(s, desc, &access, sizeof(access));
    memset(actual, 0xa5, sizeof(actual));
    qtest_memwrite(s, data, actual, sizeof(actual));

    /* Firmware may use only the low half for a 32-bit descriptor. */
    qtest_outl(s, 0x518, cpu_to_be32(desc));
    qtest_memread(s, desc, &access, sizeof(access));
    g_assert_cmphex(be32_to_cpu(access.control), ==, 0);
    qtest_memread(s, data, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));

    /* Read-only items reject DMA writes; completion must report ERROR. */
    access.control = cpu_to_be32(FW_CFG_DMA_CTL_SELECT |
                                  FW_CFG_DMA_CTL_WRITE);
    access.length = cpu_to_be32(4);
    access.address = cpu_to_be64(data);
    qtest_memwrite(s, desc, &access, sizeof(access));
    qtest_outl(s, 0x514, 0);
    qtest_outl(s, 0x518, cpu_to_be32(desc));
    qtest_memread(s, desc, &access, sizeof(access));
    g_assert_cmphex(be32_to_cpu(access.control), ==, FW_CFG_DMA_CTL_ERROR);

    /* A rejected command must not change the signature. */
    qfw_cfg_get(fw_cfg, FW_CFG_SIGNATURE, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_id(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;
    uint32_t id;

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    id = qfw_cfg_get_u32(fw_cfg, FW_CFG_ID);
    g_assert((id == 1) ||
             (id == 3));
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_uuid(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;

    uint8_t buf[16];
    static const uint8_t uuid[16] = {
        0x46, 0x00, 0xcb, 0x32, 0x38, 0xec, 0x4b, 0x2f,
        0x8a, 0xcb, 0x81, 0xc6, 0xea, 0x54, 0xf2, 0xd8,
    };

    s = qtest_init("-uuid 4600cb32-38ec-4b2f-8acb-81c6ea54f2d8");
    fw_cfg = pc_fw_cfg_init(s);

    qfw_cfg_get(fw_cfg, FW_CFG_UUID, buf, 16);
    g_assert(memcmp(buf, uuid, sizeof(buf)) == 0);

    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);

}

static void test_fw_cfg_ram_size(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;

    s = qtest_init("-machine pc,max-ram-below-4g=0 -m 128M");
    fw_cfg = pc_fw_cfg_init(s);

    g_assert_cmpint(qfw_cfg_get_u64(fw_cfg, FW_CFG_RAM_SIZE), ==, ram_size);
    /* Verify RAM actually exists above the legacy ROM window. */
    qtest_writel(s, MiB, 0x12345678);
    g_assert_cmphex(qtest_readl(s, MiB), ==, 0x12345678);

    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_nographic(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    g_assert_cmpint(qfw_cfg_get_u16(fw_cfg, FW_CFG_NOGRAPHIC), ==, 0);

    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_nb_cpus(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    g_assert_cmpint(qfw_cfg_get_u16(fw_cfg, FW_CFG_NB_CPUS), ==, nb_cpus);

    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_max_cpus(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    g_assert_cmpint(qfw_cfg_get_u16(fw_cfg, FW_CFG_MAX_CPUS), ==, max_cpus);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_numa(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;
    uint64_t *cpu_mask;
    uint64_t *node_mask;

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    g_assert_cmpint(qfw_cfg_get_u64(fw_cfg, FW_CFG_NUMA), ==, nb_nodes);

    cpu_mask = g_new0(uint64_t, max_cpus);
    node_mask = g_new0(uint64_t, nb_nodes);

    qfw_cfg_read_data(fw_cfg, cpu_mask, sizeof(uint64_t) * max_cpus);
    qfw_cfg_read_data(fw_cfg, node_mask, sizeof(uint64_t) * nb_nodes);

    if (nb_nodes) {
        g_assert(cpu_mask[0] & 0x01);
        g_assert_cmpint(node_mask[0], ==, ram_size);
    }

    g_free(node_mask);
    g_free(cpu_mask);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_boot_menu(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;

    s = qtest_init("");
    fw_cfg = pc_fw_cfg_init(s);

    g_assert_cmpint(qfw_cfg_get_u16(fw_cfg, FW_CFG_BOOT_MENU), ==, boot_menu);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_reboot_timeout(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;
    uint32_t reboot_timeout = 0;
    size_t filesize;

    s = qtest_init("-boot reboot-timeout=15");
    fw_cfg = pc_fw_cfg_init(s);

    filesize = qfw_cfg_get_file(fw_cfg, "etc/boot-fail-wait",
                                &reboot_timeout, sizeof(reboot_timeout));
    g_assert_cmpint(filesize, ==, sizeof(reboot_timeout));
    reboot_timeout = le32_to_cpu(reboot_timeout);
    g_assert_cmpint(reboot_timeout, ==, 15);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_no_reboot_timeout(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;
    uint32_t reboot_timeout = 0;
    size_t filesize;

    /* Special value -1 means "don't reboot" */
    s = qtest_init("-boot reboot-timeout=-1");
    fw_cfg = pc_fw_cfg_init(s);

    filesize = qfw_cfg_get_file(fw_cfg, "etc/boot-fail-wait",
                                &reboot_timeout, sizeof(reboot_timeout));
    g_assert_cmpint(filesize, ==, sizeof(reboot_timeout));
    reboot_timeout = le32_to_cpu(reboot_timeout);
    g_assert_cmpint(reboot_timeout, ==, UINT32_MAX);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_host_battery_default_off(void)
{
    QTestState *s = qtest_init("-machine pc,host-battery=off");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t wire[8] = {0};

    /* Generic PC guests must not receive host battery information. */
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg,
                                     "opt/org.seabios/whp-laptop-apm",
                                     wire, sizeof(wire)), ==, 0);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

typedef struct PCChassisTest {
    const char *machine;
    uint8_t chassis;
} PCChassisTest;

static void test_pc_chassis(gconstpointer opaque)
{
    const PCChassisTest *profile = opaque;
    QTestState *s = qtest_initf("-M %s -nodefaults", profile->machine);
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    const char *filename = "etc/smbios/smbios-tables";
    uint8_t first;
    size_t len = qfw_cfg_get_file(fw_cfg, filename, &first, 1);
    g_autofree uint8_t *tables = NULL;
    size_t offset = 0;
    bool found = false;

    /* Even a laptop must not sample host power without explicit consent. */
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg,
                                     "opt/org.seabios/whp-laptop-apm",
                                     &first, 1), ==, 0);
    if (!len) {
        g_test_skip("SMBIOS tables unavailable in this build");
        goto out;
    }

    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, filename, tables, len), ==, len);
    while (offset + 4 <= len) {
        uint8_t size = tables[offset + 1];

        g_assert_cmpuint(size, >=, 4);
        g_assert_cmpuint(size, <=, len - offset);
        if (tables[offset] == 3) {
            g_assert_cmpuint(size, >=, 6);
            g_assert_cmphex(tables[offset + 5], ==, profile->chassis);
            found = true;
            break;
        }
        offset += size;
        while (offset + 1 < len && (tables[offset] || tables[offset + 1])) {
            offset++;
        }
        g_assert_cmpuint(offset + 1, <, len);
        offset += 2;
    }
    g_assert_true(found);

out:
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_fw_cfg_splash_time(void)
{
    QFWCFG *fw_cfg;
    QTestState *s;
    uint16_t splash_time = 0;
    size_t filesize;

    s = qtest_init("-boot splash-time=12");
    fw_cfg = pc_fw_cfg_init(s);

    filesize = qfw_cfg_get_file(fw_cfg, "etc/boot-menu-wait",
                                &splash_time, sizeof(splash_time));
    g_assert_cmpint(filesize, ==, sizeof(splash_time));
    splash_time = le16_to_cpu(splash_time);
    g_assert_cmpint(splash_time, ==, 12);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

/*
 * fw_cfg contains the unrelocated ACPI tables. SeaBIOS will fix addresses
 * and checksums later; test the actual serialized revision and flags here.
 */
static void test_acpi1_fadt(gconstpointer opaque)
{
    unsigned int flags = GPOINTER_TO_UINT(opaque);
    bool strict = flags & 1;
    bool disable_s4 = flags & 2;
    QTestState *s = qtest_initf(
        "-M pc -smp 1 -global PIIX4_PM.strict-acpi1-fadt=%s "
        "-global PIIX4_PM.disable_s4=%u",
        strict ? "on" : "off", disable_s4 ? 1 : 0);
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t rsdp[20];
    uint8_t first;
    size_t len;
    size_t off;
    uint32_t dsdt_len;
    g_autofree uint8_t *tables = NULL;

    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/rsdp",
                                      rsdp, sizeof(rsdp)), ==, sizeof(rsdp));
    g_assert_cmpmem(rsdp, 8, "RSD PTR ", 8);
    g_assert_cmpuint(rsdp[15], ==, 0);

    len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    g_assert_cmpuint(len, >=, 64 + 36 + 116);
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                      tables, len), ==, len);

    /* The PC builder emits FACS, DSDT, then FADT in this order. */
    g_assert_cmpmem(tables, 4, "FACS", 4);
    g_assert_cmpuint(ldl_le_p(tables + 4), ==, 64);
    g_assert_cmpmem(tables + 64, 4, "DSDT", 4);
    g_assert_cmpuint(tables[64 + 8], ==, 1);
    dsdt_len = ldl_le_p(tables + 64 + 4);
    g_assert_cmpuint(dsdt_len, >=, 36);
    g_assert_cmpuint(dsdt_len, <=, len - 64 - 116);
    off = 64 + dsdt_len;
    g_assert_cmpmem(tables + off, 4, "FACP", 4);
    g_assert_cmpuint(ldl_le_p(tables + off + 4), ==, 116);
    g_assert_cmpuint(tables[off + 8], ==, 1);
    /* ACPI 1.0b reserved bytes are not later boot-architecture fields. */
    g_assert_cmphex(tables[off + 45], ==, 0);
    g_assert_cmphex(tables[off + 55], ==, 0);
    g_assert_cmphex(tables[off + 95], ==, 0);
    g_assert_cmphex(tables[off + 109], ==, 0);
    g_assert_cmphex(tables[off + 110], ==, 0);
    g_assert_cmphex(tables[off + 111], ==, 0);
    g_assert_cmpuint(tables[off + 88], ==, 4); /* PM1_EVT_LEN */
    g_assert_cmpuint(tables[off + 89], ==, 2); /* PM1_CNT_LEN */
    g_assert_cmpuint(tables[off + 91], ==, 4); /* PM_TMR_LEN */
    g_assert_cmphex(ldl_le_p(tables + off + 112), ==,
                    strict ? (disable_s4 ? 0x25 : 0xa5) : 0x80a5);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

/* PCI VGA owns its legacy decoding; no independent ACPI VGA node. */
static void test_pc_pci_vga_no_legacy_hid(void)
{
    QTestState *s = qtest_init("-M pc-i440fx,acpi=on -nodefaults "
                              "-vga none -device gd5446b-pci");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t first;
    size_t len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    g_autofree uint8_t *tables = NULL;
    size_t end;
    static const uint8_t compressed[][5] = {
        { 0x0c, 0x41, 0xd0, 0x09, 0x00 },
        { 0x0c, 0x41, 0xd0, 0x09, 0x05 },
    };
    static const char *const strings[] = { "PNP0900", "PNP0905" };

    g_assert_cmpuint(len, >=, 64 + 36);
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                     tables, len), ==, len);
    g_assert_cmpmem(tables + 64, 4, "DSDT", 4);
    end = 64 + (size_t)ldl_le_p(tables + 68);
    g_assert_cmpuint(end, >=, 64 + 36);
    g_assert_cmpuint(end, <=, len);

    /* Check both AML EisaId integer and literal string encodings.
     * This is a conservative byte-level guard, not an AML parser. */
    for (size_t i = 64 + 36; i < end; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(compressed); k++) {
            if (end - i >= sizeof(compressed[k])) {
                g_assert_cmpint(memcmp(tables + i, compressed[k],
                                       sizeof(compressed[k])), !=, 0);
            }
            if (end - i >= 8) {
                g_assert_cmpint(memcmp(tables + i, strings[k], 8), !=, 0);
            }
        }
    }
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_piix_pic_resources(gconstpointer opaque)
{
    unsigned int flags = GPOINTER_TO_UINT(opaque);
    bool enabled = flags & 1;
    bool aliases = flags & 2;
    QTestState *s = qtest_initf("-M pc,pic=%s,chipset-controllers=%s "
                               "-nodefaults",
                               enabled ? "on" : "off", aliases ? "on" : "off");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    static const uint8_t hid[] = {
        0x08, '_', 'H', 'I', 'D', 0x0c, 0x41, 0xd0, 0x00, 0x00,
    };
    static const uint8_t irq[] = { 0x22, 0x04, 0x00 };
    uint8_t resources[17 * 8 + sizeof(irq)];
    unsigned int bases[17] = { 0x20, 0xa0 };
    size_t nr = 2;
    size_t resources_len;
    uint8_t marker = 0;
    uint8_t first;

    if (aliases) {
        for (unsigned int offset = 4; offset < 32; offset += 4) {
            bases[nr++] = 0x20 + offset;
            bases[nr++] = 0xa0 + offset;
        }
    }
    bases[nr++] = 0x4d0;
    for (size_t i = 0; i < nr; i++) {
        uint8_t desc[] = {
            0x47, 1, bases[i] & 0xff, bases[i] >> 8,
            bases[i] & 0xff, bases[i] >> 8, 1, 2,
        };

        memcpy(resources + i * sizeof(desc), desc, sizeof(desc));
    }
    memcpy(resources + nr * 8, irq, sizeof(irq));
    resources_len = nr * 8 + sizeof(irq);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/piix3-pic-aliases-v1",
                                     &marker, sizeof(marker)), ==,
                     enabled && aliases ? 1 : 0);
    if (enabled && aliases) {
        g_assert_cmpuint(marker, ==, 1);
    }
    size_t len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    g_autofree uint8_t *tables = NULL;
    unsigned ids = 0, descriptors = 0;
    size_t end;

    g_assert_cmpuint(len, >=, 64 + 36);
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                      tables, len), ==, len);
    g_assert_cmpmem(tables + 64, 4, "DSDT", 4);
    end = 64 + (size_t)ldl_le_p(tables + 68);
    g_assert_cmpuint(end, >=, 64 + 36);
    g_assert_cmpuint(end, <=, len);
    for (size_t i = 64 + 36; i < end; i++) {
        if (end - i >= sizeof(hid) &&
            !memcmp(tables + i, hid, sizeof(hid))) {
            ids++;
        }
        if (end - i >= resources_len &&
            !memcmp(tables + i, resources, resources_len)) {
            descriptors++;
        }
    }
    g_assert_cmpuint(ids, ==, enabled ? 1 : 0);
    g_assert_cmpuint(descriptors, ==, enabled ? 1 : 0);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_piix_dma_pit_resources(gconstpointer opaque)
{
    unsigned int flags = GPOINTER_TO_UINT(opaque);
    bool named = flags & 1;
    bool pit = flags & 2;
    QTestState *s = qtest_initf("-M pc,chipset-controllers=%s,pit=%s "
                               "-nodefaults", named ? "on" : "off",
                               pit ? "on" : "off");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    static const uint8_t dma_id[] = {
        0x08, '_', 'H', 'I', 'D', 0x0c, 0x41, 0xd0, 0x02, 0x00,
    };
    static const uint8_t pit_id[] = {
        0x08, '_', 'H', 'I', 'D', 0x0c, 0x41, 0xd0, 0x01, 0x00,
    };
    static const uint8_t dma_crs[] = {
        0x47, 1, 0x00, 0, 0x00, 0, 1, 16,
        0x47, 1, 0x81, 0, 0x81, 0, 1, 3,
        0x47, 1, 0x87, 0, 0x87, 0, 1, 1,
        0x47, 1, 0x89, 0, 0x89, 0, 1, 3,
        0x47, 1, 0x8f, 0, 0x8f, 0, 1, 1,
        0x47, 1, 0xc0, 0, 0xc0, 0, 1, 32,
        0x2a, 0x10, 0x02, 0x79, 0,
    };
    static const uint8_t pit_crs[] = {
        0x47, 1, 0x40, 0, 0x40, 0, 1, 4,
        0x22, 1, 0, 0x79, 0,
    };
    const struct {
        const uint8_t *bytes;
        size_t len;
        bool expected;
    } patterns[] = {
        { dma_id, sizeof(dma_id), named },
        { dma_crs, sizeof(dma_crs), named },
        { pit_id, sizeof(pit_id), named && pit },
        { pit_crs, sizeof(pit_crs), named && pit },
    };
    uint8_t first, core;
    size_t len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    size_t end;
    g_autofree uint8_t *tables = NULL;

    g_assert_cmpuint(len, >=, 64 + 36);
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                     tables, len), ==, len);
    g_assert_cmpmem(tables + 64, 4, "DSDT", 4);
    end = 64 + (size_t)ldl_le_p(tables + 68);
    g_assert_cmpuint(end, >=, 64 + 36);
    g_assert_cmpuint(end, <=, len);
    for (size_t j = 0; j < ARRAY_SIZE(patterns); j++) {
        unsigned int matches = 0;

        for (size_t i = 64 + 36; i < end; i++) {
            if (end - i >= patterns[j].len &&
                !memcmp(tables + i, patterns[j].bytes, patterns[j].len)) {
                matches++;
            }
        }
        g_assert_cmpuint(matches, ==, patterns[j].expected ? 1 : 0);
    }
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/isa-pnp-core-v1",
                                     &core, sizeof(core)), ==, sizeof(core));
    g_assert_cmphex(core & 6, ==, pit ? 6 : 2);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

/* The generalized mask must reflect realized devices, not default slots. */
static void test_isa_irq_mask(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-device ne2k_isa,iobase=0x300,irq=10 "
                              "-chardev null,id=uart "
                              "-device isa-serial,index=0,irq=11,chardev=uart "
                              "-parallel null");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint16_t mask = 0;

    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/isa-reserved-irq-mask",
                                     &mask, sizeof(mask)), ==, sizeof(mask));
    g_assert_cmphex(le16_to_cpu(mask), ==,
                    (1U << 7) | (1U << 10) | (1U << 11));
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/isa-ne2000-irq-mask",
                                     &mask, sizeof(mask)), ==, sizeof(mask));
    g_assert_cmphex(le16_to_cpu(mask), ==, 1U << 10);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_isa_irq_mask_empty(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint16_t mask = UINT16_MAX;

    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/isa-reserved-irq-mask",
                                     &mask, sizeof(mask)), ==, sizeof(mask));
    g_assert_cmphex(le16_to_cpu(mask), ==, 0);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/isa-ne2000-irq-mask",
                                     &mask, sizeof(mask)), ==, 0);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_isa_pnp_core(gconstpointer data)
{
    const char *machine = data;
    QTestState *s = qtest_initf("-M %s -nodefaults", machine);
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t mask = 0xff;
    uint8_t expected = 0x0f;

    if (strstr(machine, "pic=off")) {
        expected &= ~1;
    }
    if (strstr(machine, "pit=off")) {
        expected &= ~4;
    }
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/isa-pnp-core-v1",
                                     &mask, sizeof(mask)), ==, sizeof(mask));
    g_assert_cmphex(mask, ==, expected);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

static void test_acpi_root_uid_collision(void)
{
    if (g_test_subprocess()) {
        QTestState *s = qtest_init("-M pc-i440fx-5.1,acpi=on -nodefaults "
                                  "-device pxb,id=expander,bus_nr=1");
        qtest_quit(s);
        return;
    }

    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*ACPI: duplicate PCI root bridge _UID 1*");
}

static void test_acpi_root_uid_distinct(void)
{
    QTestState *s = qtest_init("-M pc-i440fx-5.1,acpi=on -nodefaults "
                              "-device pxb,id=expander,bus_nr=2");
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t first;

    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                     &first, sizeof(first)), >, 0);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

typedef struct BoardPortCase {
    const char *options;
    bool present;
    bool reserved;
} BoardPortCase;

static const BoardPortCase board_port_cases[] = {
    { "pc,acpi=on,vmport=off", true, true },
    { "pc,acpi=on,vmport=off,i8042=off", false, false },
    { "pc,acpi=on,vmport=off -global port92.acpi-reserve=off", true, false },
};

static void test_board_port92(gconstpointer opaque)
{
    const BoardPortCase *test = opaque;
    QTestState *s = qtest_initf("-M %s -nodefaults", test->options);
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t first;
    size_t len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    g_autofree uint8_t *tables = NULL;
    static const uint8_t identity[] = {
        'S', 'C', 'T', 'A', 0x08, '_', 'H', 'I', 'D', 0x0c,
        0x41, 0xd0, 0x0c, 0x02,
        0x08, '_', 'U', 'I', 'D', 0x0a, 0x92,
        0x08, '_', 'C', 'R', 'S',
    };
    static const uint8_t resource[] = {
        0x47, 0x01, 0x92, 0x00, 0x92, 0x00, 0x01, 0x01, 0x79, 0x00,
    };
    unsigned matches = 0;
    size_t end;

    g_assert_cmpuint(len, >=, 64 + 36);
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                      tables, len), ==, len);
    g_assert_cmpmem(tables + 64, 4, "DSDT", 4);
    end = 64 + (size_t)ldl_le_p(tables + 68);
    g_assert_cmpuint(end, >=, 64 + 36);
    g_assert_cmpuint(end, <=, len);
    for (size_t i = 64 + 36; i + sizeof(identity) <= end; i++) {
        if (!memcmp(tables + i, identity, sizeof(identity))) {
            /* BufferOp, one-byte PkgLength, BytePrefix, size, descriptors. */
            size_t pos = i + sizeof(identity);
            g_assert_cmpuint(end - pos, >=, 4 + sizeof(resource));
            g_assert_cmphex(tables[pos], ==, 0x11);
            g_assert_cmphex(tables[pos + 2], ==, 0x0a);
            g_assert_cmphex(tables[pos + 3], ==, sizeof(resource));
            g_assert_cmpmem(tables + pos + 4, sizeof(resource),
                            resource, sizeof(resource));
            matches++;
        }
    }
    g_assert_cmpuint(matches, ==, test->reserved ? 1 : 0);
    /* Avoid bit 0 (reset); compare actual I/O decode with AML presence. */
    qtest_outb(s, 0x92, 2);
    g_assert_cmphex(qtest_inb(s, 0x92), ==, test->present ? 2 : 0xff);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

typedef struct SerialCidCase {
    const char *machine;
    const char *device;
    const char *extra;
    bool fifo;
    bool cid;
} SerialCidCase;

static const SerialCidCase serial_cid_cases[] = {
    { "pc", "isa-serial", "", true, true },
    { "pc", "ns16450", "", false, false },
    { "pc", "isa-serial", ",acpi-legacy-cid=off", true, false },
    { "pc-i440fx-11.0", "isa-serial", "", true, false },
    { "pc-i440fx-11.0", "isa-serial", ",acpi-legacy-cid=on", true, true },
};

static void test_serial_cid(gconstpointer opaque)
{
    const SerialCidCase *test = opaque;
    QTestState *s = qtest_initf("-M %s,acpi=on -nodefaults "
                               "-chardev null,id=uart "
                               "-device %s,index=0,chardev=uart%s",
                               test->machine, test->device, test->extra);
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t first;
    size_t len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    g_autofree uint8_t *tables = NULL;
    size_t end;
    unsigned int matches = 0;
    /* COM1 followed by the HID NameOp and compressed EISA ID. */
    uint8_t identity[] = {
        'C', 'O', 'M', '1', 0x08, '_', 'H', 'I', 'D', 0x0c,
        0x41, 0xd0, 0x05, test->fifo ? 0x01 : 0x00,
    };
    static const uint8_t cid[] = {
        0x08, '_', 'C', 'I', 'D', 0x0c, 0x41, 0xd0, 0x05, 0x00,
    };
    static const uint8_t uid[] = { 0x08, '_', 'U', 'I', 'D', 0x01 };

    g_assert_cmpuint(len, >=, 64 + 36);
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                      tables, len), ==, len);
    g_assert_cmpmem(tables + 64, 4, "DSDT", 4);
    end = 64 + (size_t)ldl_le_p(tables + 68);
    g_assert_cmpuint(end, >=, 64 + 36);
    g_assert_cmpuint(end, <=, len);
    for (size_t i = 64 + 36; i + sizeof(identity) <= end; i++) {
        size_t next;

        if (memcmp(tables + i, identity, sizeof(identity))) {
            continue;
        }
        matches++;
        next = i + sizeof(identity);
        if (test->cid) {
            g_assert_cmpuint(end - next, >=, sizeof(cid));
            g_assert_cmpmem(tables + next, sizeof(cid), cid, sizeof(cid));
            next += sizeof(cid);
        }
        /* CID, when present, must be on the same node; UID stays COM1. */
        g_assert_cmpuint(end - next, >=, sizeof(uid));
        g_assert_cmpmem(tables + next, sizeof(uid), uid, sizeof(uid));
    }
    g_assert_cmpuint(matches, ==, 1);
    pc_fw_cfg_uninit(fw_cfg);
    qtest_quit(s);
}

typedef struct MouseProfileCase {
    const char *model;
    uint8_t wheel_id;
    uint8_t explorer_id;
    bool microsoft;
} MouseProfileCase;

static const MouseProfileCase mouse_profiles[] = {
    { "generic", 3, 4, false },
    { "microsoft-ps2", 0, 0, true },
    { "intellimouse", 3, 3, false },
};

static void mouse_send(QTestState *s, uint8_t value)
{
    qtest_outb(s, 0x64, 0xd4);
    qtest_outb(s, 0x60, value);
}

static uint8_t mouse_read(QTestState *s)
{
    g_assert_cmphex(qtest_inb(s, 0x64) & 0x21, ==, 0x21);
    return qtest_inb(s, 0x60);
}

static void mouse_ack(QTestState *s, uint8_t value)
{
    mouse_send(s, value);
    g_assert_cmphex(mouse_read(s), ==, 0xfa);
}

static void mouse_rate(QTestState *s, uint8_t value)
{
    mouse_ack(s, 0xf3);
    mouse_ack(s, value);
}

static void mouse_motion(QTestState *s, int x, int y)
{
    qtest_qmp_assert_success(s,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'rel','data':{'axis':'x','value':%d}},"
        "{'type':'rel','data':{'axis':'y','value':%d}}]}}", x, y);
}

static void mouse_expect_motion(QTestState *s, int x, int y)
{
    g_assert_cmphex(mouse_read(s), ==,
                    8 | ((x < 0) << 4) | ((y < 0) << 5));
    g_assert_cmphex(mouse_read(s), ==, x & 0xff);
    g_assert_cmphex(mouse_read(s), ==, y & 0xff);
}

static void test_mouse_profile(gconstpointer opaque)
{
    const MouseProfileCase *test = opaque;
    QTestState *s = qtest_initf("-M pc,acpi=on,vmport=off -nodefaults "
                               "-global i8042.mouse-model=%s", test->model);
    QFWCFG *fw_cfg = pc_fw_cfg_init(s);
    uint8_t first;
    size_t len = qfw_cfg_get_file(fw_cfg, "etc/acpi/tables", &first, 1);
    g_autofree uint8_t *tables = NULL;
    const uint8_t identity[] = {
        'M', 'O', 'U', '_', 0x08, '_', 'H', 'I', 'D', 0x0c,
        0x41, 0xd0, 0x0f, test->microsoft ? 0x03 : 0x13,
    };
    const uint8_t cid[] = {
        0x08, '_', 'C', 'I', 'D', 0x0c, 0x41, 0xd0, 0x0f, 0x13,
    };
    const uint8_t sta[] = { 0x08, '_', 'S', 'T', 'A' };
    unsigned int matches = 0;

    g_assert_cmpuint(len, >, sizeof(identity) + sizeof(cid) + sizeof(sta));
    g_assert_cmpuint(len, <=, 16 * MiB);
    tables = g_malloc(len);
    g_assert_cmpuint(qfw_cfg_get_file(fw_cfg, "etc/acpi/tables",
                                     tables, len), ==, len);
    for (size_t j = 0; j + sizeof(identity) <= len; j++) {
        size_t next;

        if (memcmp(tables + j, identity, sizeof(identity))) {
            continue;
        }
        matches++;
        next = j + sizeof(identity);
        if (test->microsoft) {
            g_assert_cmpuint(len - next, >=, sizeof(cid));
            g_assert_cmpmem(tables + next, sizeof(cid), cid, sizeof(cid));
            next += sizeof(cid);
        }
        g_assert_cmpuint(len - next, >=, sizeof(sta));
        g_assert_cmpmem(tables + next, sizeof(sta), sta, sizeof(sta));
    }
    g_assert_cmpuint(matches, ==, 1);
    pc_fw_cfg_uninit(fw_cfg);

    qtest_outb(s, 0x64, 0xa8);
    mouse_ack(s, 0xff);
    g_assert_cmphex(mouse_read(s), ==, 0xaa);
    g_assert_cmphex(mouse_read(s), ==, 0);
    mouse_rate(s, 200);
    mouse_rate(s, 100);
    mouse_rate(s, 80);
    mouse_ack(s, 0xf2);
    g_assert_cmphex(mouse_read(s), ==, test->wheel_id);
    mouse_rate(s, 200);
    mouse_rate(s, 200);
    mouse_rate(s, 80);
    mouse_ack(s, 0xf2);
    g_assert_cmphex(mouse_read(s), ==, test->explorer_id);
    if (strcmp(test->model, "generic")) {
        mouse_ack(s, 0xf3);
        mouse_send(s, 99);
        g_assert_cmphex(mouse_read(s), ==, 0xfe);
        mouse_ack(s, 100);
        mouse_ack(s, 0xe8);
        mouse_send(s, 4);
        g_assert_cmphex(mouse_read(s), ==, 0xfe);
        mouse_ack(s, 2);
        mouse_ack(s, 0xe9);
        g_assert_cmphex(mouse_read(s), ==, 0);
        g_assert_cmphex(mouse_read(s), ==, 2);
        g_assert_cmphex(mouse_read(s), ==, 100);
    }
    mouse_ack(s, 0xff);
    g_assert_cmphex(mouse_read(s), ==, 0xaa);
    g_assert_cmphex(mouse_read(s), ==, 0);

    /* Test nonlinear stream scaling and the unscaled Read Data path. */
    static const int scaled[] = { 0, 1, 1, 3, 6, 9, 12 };
    mouse_ack(s, 0xe7);
    mouse_ack(s, 0xf4);
    for (size_t i = 1; i < G_N_ELEMENTS(scaled); i++) {
        mouse_motion(s, i, i);
        mouse_expect_motion(s, scaled[i], -scaled[i]);
        mouse_motion(s, -(int)i, -(int)i);
        mouse_expect_motion(s, -scaled[i], scaled[i]);
    }
    /* A large delta must consume the unscaled counts exactly once. */
    mouse_motion(s, 130, -130);
    mouse_expect_motion(s, 254, 254);
    mouse_expect_motion(s, 3, 3);
    g_assert_cmphex(qtest_inb(s, 0x64) & 1, ==, 0);
    mouse_ack(s, 0xf0);
    mouse_motion(s, 5, 5);
    mouse_ack(s, 0xeb);
    mouse_expect_motion(s, 5, -5);
    mouse_ack(s, 0xea);
    mouse_ack(s, 0xe6);
    mouse_motion(s, 5, 5);
    mouse_expect_motion(s, 5, -5);

    /* Exercise the diagnostic echo path with reporting still enabled. */
    mouse_ack(s, 0xf4);
    mouse_ack(s, 0xee);
    qtest_qmp_assert_success(s,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'rel','data':{'axis':'x','value':7}}]}}");
    g_assert_cmphex(qtest_inb(s, 0x64) & 1, ==, 0);
    mouse_send(s, 0xf2);
    g_assert_cmphex(mouse_read(s), ==, 0xf2);
    mouse_ack(s, 0xec);

    /* The movement during wrap must not appear in the next poll. */
    mouse_ack(s, 0xf0);
    mouse_ack(s, 0xeb);
    g_assert_cmphex(mouse_read(s), ==, 0x08);
    g_assert_cmphex(mouse_read(s), ==, 0);
    g_assert_cmphex(mouse_read(s), ==, 0);

    /* F6 discards pending remote-mode movement and restores defaults. */
    qtest_qmp_assert_success(s,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'rel','data':{'axis':'x','value':9}}]}}");
    g_assert_cmphex(qtest_inb(s, 0x64) & 1, ==, 0);
    mouse_ack(s, 0xf6);
    mouse_ack(s, 0xe9);
    g_assert_cmphex(mouse_read(s), ==, 0);
    g_assert_cmphex(mouse_read(s), ==, 2);
    g_assert_cmphex(mouse_read(s), ==, 100);
    mouse_ack(s, 0xeb);
    g_assert_cmphex(mouse_read(s), ==, 0x08);
    g_assert_cmphex(mouse_read(s), ==, 0);
    g_assert_cmphex(mouse_read(s), ==, 0);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    static const PCChassisTest chassis[] = {
        { "pc", 0x01 },
        { "generic-pc", 0x01 },
        { "laptop-pc", 0x09 },
    };

    for (size_t i = 0; i < ARRAY_SIZE(chassis); i++) {
        if (qtest_has_machine(chassis[i].machine)) {
            g_autofree char *path = g_strdup_printf("fw_cfg/chassis/%s",
                                                     chassis[i].machine);

            qtest_add_data_func(path, &chassis[i], test_pc_chassis);
        }
    }
    qtest_add_func("fw_cfg/signature", test_fw_cfg_signature);
    if (qtest_has_machine("pc") && qtest_has_device("PIIX4_PM")) {
        for (size_t i = 0; i < G_N_ELEMENTS(board_port_cases); i++) {
            g_autofree char *name =
                g_strdup_printf("fw_cfg/board-port92/case-%zu", i);

            qtest_add_data_func(name, &board_port_cases[i], test_board_port92);
        }
    }
    if (qtest_has_machine("pc") && qtest_has_device("i8042")) {
        for (size_t j = 0; j < G_N_ELEMENTS(mouse_profiles); j++) {
            g_autofree char *name = g_strdup_printf("fw_cfg/ps2-mouse/%s",
                                                    mouse_profiles[j].model);
            qtest_add_data_func(name, &mouse_profiles[j], test_mouse_profile);
        }
    }
    for (size_t i = 0; i < G_N_ELEMENTS(serial_cid_cases); i++) {
        const SerialCidCase *test = &serial_cid_cases[i];

        if (qtest_has_machine(test->machine) &&
            qtest_has_device(test->device)) {
            g_autofree char *name =
                g_strdup_printf("fw_cfg/serial-cid/case-%zu", i);
            qtest_add_data_func(name, test, test_serial_cid);
        }
    }
    if (qtest_has_machine("pc-i440fx-5.1") && qtest_has_device("pxb")) {
        qtest_add_func("fw_cfg/acpi-root-uid/collision",
                       test_acpi_root_uid_collision);
        qtest_add_func("fw_cfg/acpi-root-uid/distinct",
                       test_acpi_root_uid_distinct);
    }
    if (qtest_has_machine("pc") && qtest_has_device("PIIX4_PM")) {
        qtest_add_func("fw_cfg/isa-irq-mask/empty", test_isa_irq_mask_empty);
        qtest_add_data_func("fw_cfg/isa-pnp-core/all", "pc,pic=on,pit=on",
                            test_isa_pnp_core);
        qtest_add_data_func("fw_cfg/isa-pnp-core/no-pic", "pc,pic=off,pit=on",
                            test_isa_pnp_core);
        qtest_add_data_func("fw_cfg/isa-pnp-core/no-pit", "pc,pic=on,pit=off",
                            test_isa_pnp_core);
        qtest_add_data_func("fw_cfg/isa-pnp-core/no-pic-pit",
                            "pc,pic=off,pit=off", test_isa_pnp_core);
        if (qtest_has_device("ne2k_isa") &&
            qtest_has_device("isa-serial") &&
            qtest_has_device("isa-parallel")) {
            qtest_add_func("fw_cfg/isa-irq-mask/devices", test_isa_irq_mask);
        }
    }
    if (qtest_has_machine("pc") && qtest_has_device("PIIX4_PM")) {
        qtest_add_data_func("fw_cfg/acpi1-fadt/default", GINT_TO_POINTER(0),
                            test_acpi1_fadt);
        qtest_add_data_func("fw_cfg/acpi1-fadt/strict", GINT_TO_POINTER(1),
                            test_acpi1_fadt);
        qtest_add_data_func("fw_cfg/acpi1-fadt/strict-no-s4",
                            GINT_TO_POINTER(3), test_acpi1_fadt);
        qtest_add_data_func("fw_cfg/acpi1-fadt/compat-no-s4",
                            GINT_TO_POINTER(2), test_acpi1_fadt);
        qtest_add_data_func("fw_cfg/piix-pic/present", GINT_TO_POINTER(1),
                            test_piix_pic_resources);
        qtest_add_data_func("fw_cfg/piix-pic/aliases", GINT_TO_POINTER(3),
                            test_piix_pic_resources);
        qtest_add_data_func("fw_cfg/piix-pic/aliases-absent",
                            GINT_TO_POINTER(2), test_piix_pic_resources);
        qtest_add_data_func("fw_cfg/piix-dma-pit/named", GINT_TO_POINTER(3),
                            test_piix_dma_pit_resources);
        qtest_add_data_func("fw_cfg/piix-dma-pit/no-pit", GINT_TO_POINTER(1),
                            test_piix_dma_pit_resources);
        qtest_add_data_func("fw_cfg/piix-dma-pit/compat", GINT_TO_POINTER(2),
                            test_piix_dma_pit_resources);
        qtest_add_data_func("fw_cfg/piix-pic/absent", GINT_TO_POINTER(0),
                            test_piix_pic_resources);
    }
    if (qtest_has_machine("pc-i440fx") && qtest_has_device("PIIX4_PM") &&
        qtest_has_device("gd5446b-pci")) {
        qtest_add_func("fw_cfg/pci-vga/no-legacy-hid",
                       test_pc_pci_vga_no_legacy_hid);
    }
    qtest_add_func("fw_cfg/read_boundaries", test_fw_cfg_read_boundaries);
    if (qtest_has_machine("pc")) {
        qtest_add_func("fw_cfg/pc-dma-reset", test_pc_fw_cfg_dma_reset);
    }
    qtest_add_func("fw_cfg/id", test_fw_cfg_id);
    qtest_add_func("fw_cfg/uuid", test_fw_cfg_uuid);
    qtest_add_func("fw_cfg/ram_size", test_fw_cfg_ram_size);
    qtest_add_func("fw_cfg/nographic", test_fw_cfg_nographic);
    qtest_add_func("fw_cfg/nb_cpus", test_fw_cfg_nb_cpus);
    qtest_add_func("fw_cfg/max_cpus", test_fw_cfg_max_cpus);
    qtest_add_func("fw_cfg/numa", test_fw_cfg_numa);
    qtest_add_func("fw_cfg/boot_menu", test_fw_cfg_boot_menu);
    qtest_add_func("fw_cfg/reboot_timeout", test_fw_cfg_reboot_timeout);
    qtest_add_func("fw_cfg/no_reboot_timeout", test_fw_cfg_no_reboot_timeout);
    qtest_add_func("fw_cfg/splash_time", test_fw_cfg_splash_time);
    qtest_add_func("fw_cfg/host_battery_default_off",
                   test_host_battery_default_off);

    return g_test_run();
}
