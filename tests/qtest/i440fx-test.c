/*
 * qtest I440FX test case
 *
 * Copyright IBM, Corp. 2012-2013
 * Copyright Red Hat, Inc. 2013
 *
 * Authors:
 *  Anthony Liguori   <aliguori@us.ibm.com>
 *  Laszlo Ersek      <lersek@redhat.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"

#include "libqtest-single.h"
#include "libqos/pci.h"
#include "libqos/pci-pc.h"
#include "hw/pci/pci_regs.h"
#include "hw/pci/pci_ids.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define BROKEN 1

typedef struct TestData
{
    int num_cpus;
} TestData;

typedef struct FirmwareTestFixture {
    /* decides whether we're testing -bios or -pflash */
    bool is_bios;
} FirmwareTestFixture;

static QPCIBus *test_start_get_bus(const TestData *s)
{
    char *cmdline;

    cmdline = g_strdup_printf("-machine pc -smp %d", s->num_cpus);
    qtest_start(cmdline);
    g_free(cmdline);
    return qpci_new_pc(global_qtest, NULL);
}

static void test_i440fx_defaults(gconstpointer opaque)
{
    const TestData *s = opaque;
    QPCIBus *bus;
    QPCIDevice *dev;
    uint32_t value;

    bus = test_start_get_bus(s);
    dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    g_assert(dev != NULL);

    /* 3.2.2 */
    g_assert_cmpint(qpci_config_readw(dev, PCI_VENDOR_ID), ==, 0x8086);
    /* 3.2.3 */
    g_assert_cmpint(qpci_config_readw(dev, PCI_DEVICE_ID), ==, 0x1237);
    /* 3.2.4 */
    g_assert_cmpint(qpci_config_readw(dev, PCI_COMMAND), ==, 0x0006);
    /* 3.2.5 */
    g_assert_cmpint(qpci_config_readw(dev, PCI_STATUS), ==, 0x0280);
    /* 3.2.7 */
    g_assert_cmpint(qpci_config_readb(dev, PCI_CLASS_PROG), ==, 0x00);
    g_assert_cmpint(qpci_config_readw(dev, PCI_CLASS_DEVICE), ==, 0x0600);
    /* 3.2.8 */
    g_assert_cmpint(qpci_config_readb(dev, PCI_LATENCY_TIMER), ==, 0x00);
    /* 3.2.9 */
    g_assert_cmpint(qpci_config_readb(dev, PCI_HEADER_TYPE), ==, 0x00);
    /* 3.2.10 */
    g_assert_cmpint(qpci_config_readb(dev, PCI_BIST), ==, 0x00);

    /* 3.2.11 */
    value = qpci_config_readw(dev, 0x50); /* PMCCFG */
    if (s->num_cpus == 1) { /* WPE */
        g_assert(!(value & (1 << 15)));
    } else {
        g_assert((value & (1 << 15)));
    }

    g_assert(!(value & (1 << 6))); /* EPTE */

    /* 3.2.12 */
    g_assert_cmpint(qpci_config_readb(dev, 0x52), ==, 0x00); /* DETURBO */
    /* 3.2.13 */
#ifndef BROKEN
    g_assert_cmpint(qpci_config_readb(dev, 0x53), ==, 0x80); /* DBC */
#endif
    /* 3.2.14 */
    g_assert_cmpint(qpci_config_readb(dev, 0x54), ==, 0x00); /* AXC */
    /* 3.2.15 */
    g_assert_cmpint((qpci_config_readb(dev, 0x55) |
                     (qpci_config_readb(dev, 0x56) << 8)), ==, 0x0000); /* DRT */
#ifndef BROKEN
    /* 3.2.16 */
    g_assert_cmpint(qpci_config_readb(dev, 0x57), ==, 0x01); /* DRAMC */
    /* 3.2.17 */
    g_assert_cmpint(qpci_config_readb(dev, 0x58), ==, 0x10); /* DRAMT */
#endif
    /* 3.2.18 */
    g_assert_cmpint(qpci_config_readb(dev, 0x59), ==, 0x00); /* PAM0 */
    g_assert_cmpint(qpci_config_readb(dev, 0x5A), ==, 0x00); /* PAM1 */
    g_assert_cmpint(qpci_config_readb(dev, 0x5B), ==, 0x00); /* PAM2 */
    g_assert_cmpint(qpci_config_readb(dev, 0x5C), ==, 0x00); /* PAM3 */
    g_assert_cmpint(qpci_config_readb(dev, 0x5D), ==, 0x00); /* PAM4 */
    g_assert_cmpint(qpci_config_readb(dev, 0x5E), ==, 0x00); /* PAM5 */
    g_assert_cmpint(qpci_config_readb(dev, 0x5F), ==, 0x00); /* PAM6 */
#ifndef BROKEN
    /* 3.2.19 */
    g_assert_cmpint(qpci_config_readb(dev, 0x60), ==, 0x01); /* DRB0 */
    g_assert_cmpint(qpci_config_readb(dev, 0x61), ==, 0x01); /* DRB1 */
    g_assert_cmpint(qpci_config_readb(dev, 0x62), ==, 0x01); /* DRB2 */
    g_assert_cmpint(qpci_config_readb(dev, 0x63), ==, 0x01); /* DRB3 */
    g_assert_cmpint(qpci_config_readb(dev, 0x64), ==, 0x01); /* DRB4 */
    g_assert_cmpint(qpci_config_readb(dev, 0x65), ==, 0x01); /* DRB5 */
    g_assert_cmpint(qpci_config_readb(dev, 0x66), ==, 0x01); /* DRB6 */
    g_assert_cmpint(qpci_config_readb(dev, 0x67), ==, 0x01); /* DRB7 */
#endif
    /* 3.2.20 */
    g_assert_cmpint(qpci_config_readb(dev, 0x68), ==, 0x00); /* FDHC */
    /* 3.2.21 */
    g_assert_cmpint(qpci_config_readb(dev, 0x70), ==, 0x00); /* MTT */
#ifndef BROKEN
    /* 3.2.22 */
    g_assert_cmpint(qpci_config_readb(dev, 0x71), ==, 0x10); /* CLT */
#endif
    /* 3.2.23 */
    g_assert_cmpint(qpci_config_readb(dev, 0x72), ==, 0x02); /* SMRAM */
    /* 3.2.24 */
    g_assert_cmpint(qpci_config_readb(dev, 0x90), ==, 0x00); /* ERRCMD */
    /* 3.2.25 */
    g_assert_cmpint(qpci_config_readb(dev, 0x91), ==, 0x00); /* ERRSTS */
    /* 3.2.26 */
    g_assert_cmpint(qpci_config_readb(dev, 0x93), ==, 0x00); /* TRC */

    g_free(dev);
    qpci_free_pc(bus);
    qtest_end();
}

#define PAM_RE 1
#define PAM_WE 2

static void pam_set(QPCIDevice *dev, int index, int flags)
{
    int regno = 0x59 + (index / 2);
    uint8_t reg;

    reg = qpci_config_readb(dev, regno);
    if (index & 1) {
        reg = (reg & 0x0F) | (flags << 4);
    } else {
        reg = (reg & 0xF0) | flags;
    }
    qpci_config_writeb(dev, regno, reg);
}

static gboolean verify_area(uint32_t start, uint32_t end, uint8_t value)
{
    uint32_t size = end - start + 1;
    gboolean ret = TRUE;
    uint8_t *data;
    int i;

    data = g_malloc0(size);
    memread(start, data, size);

    g_test_message("verify_area: data[0] = 0x%x", data[0]);

    for (i = 0; i < size; i++) {
        if (data[i] != value) {
            ret = FALSE;
            break;
        }
    }

    g_free(data);

    return ret;
}

static void write_area(uint32_t start, uint32_t end, uint8_t value)
{
    uint32_t size = end - start + 1;
    uint8_t *data;

    data = g_malloc(size);
    memset(data, value, size);
    memwrite(start, data, size);

    g_free(data);
}

static void test_i440fx_fixed_dram_hole(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(strict ? "-M pc -m 32M -nodefaults" :
        "-M pc -m 32M -nodefaults -global i440FX.strict-fixed-dram-hole=off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    static const uint32_t start[] = { 0x80000, 0xf00000 };
    static const uint32_t end[] = { 0x9ffff, 0xffffff };

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readb(dev, 0x68), ==, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(start); i++) {
        qtest_writeb(qts, start[i] - 1, 0x11);
        qtest_writeb(qts, start[i], 0x5a);
        qtest_writeb(qts, end[i], 0xa5);
    }
    qtest_writeb(qts, 0x1000000, 0x22);

    for (unsigned i = 0; i < ARRAY_SIZE(start); i++) {
        qpci_config_writeb(dev, 0x68, ((i + 1) << 6) | 0x3f);
        if (strict) {
            g_assert_cmphex(qpci_config_readb(dev, 0x68), ==, (i + 1) << 6);
        }
        g_assert_cmphex(qtest_readb(qts, start[i]), ==, strict ? 0 : 0x5a);
        g_assert_cmphex(qtest_readb(qts, end[i]), ==, strict ? 0 : 0xa5);
        g_assert_cmphex(qtest_readb(qts, start[1 - i]), ==, 0x5a);
        g_assert_cmphex(qtest_readb(qts, end[1 - i]), ==, 0xa5);
        g_assert_cmphex(qtest_readb(qts, start[i] - 1), ==, 0x11);
        g_assert_cmphex(qtest_readb(qts, 0x1000000), ==, 0x22);
        if (strict) {
            qtest_writeb(qts, start[i], 0x33);
            qtest_writeb(qts, end[i], 0x44);
        }
    }

    qtest_system_reset(qts);
    if (strict) {
        g_assert_cmphex(qpci_config_readb(dev, 0x68), ==, 0);
    }
    for (unsigned i = 0; i < ARRAY_SIZE(start); i++) {
        g_assert_cmphex(qtest_readb(qts, start[i]), ==, 0x5a);
        g_assert_cmphex(qtest_readb(qts, end[i]), ==, 0xa5);
    }
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_pam(gconstpointer opaque)
{
    const TestData *s = opaque;
    QPCIBus *bus;
    QPCIDevice *dev;
    int i;
    static struct {
        uint32_t start;
        uint32_t end;
    } pam_area[] = {
        { 0, 0 },             /* Reserved */
        { 0xF0000, 0xFFFFF }, /* BIOS Area */
        { 0xC0000, 0xC3FFF }, /* Option ROM */
        { 0xC4000, 0xC7FFF }, /* Option ROM */
        { 0xC8000, 0xCBFFF }, /* Option ROM */
        { 0xCC000, 0xCFFFF }, /* Option ROM */
        { 0xD0000, 0xD3FFF }, /* Option ROM */
        { 0xD4000, 0xD7FFF }, /* Option ROM */
        { 0xD8000, 0xDBFFF }, /* Option ROM */
        { 0xDC000, 0xDFFFF }, /* Option ROM */
        { 0xE0000, 0xE3FFF }, /* BIOS Extension */
        { 0xE4000, 0xE7FFF }, /* BIOS Extension */
        { 0xE8000, 0xEBFFF }, /* BIOS Extension */
        { 0xEC000, 0xEFFFF }, /* BIOS Extension */
    };

    bus = test_start_get_bus(s);
    dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    g_assert(dev != NULL);

    for (i = 0; i < ARRAY_SIZE(pam_area); i++) {
        if (pam_area[i].start == pam_area[i].end) {
            continue;
        }

        g_test_message("Checking area 0x%05x..0x%05x",
                       pam_area[i].start, pam_area[i].end);
        /* Switch to RE for the area */
        pam_set(dev, i, PAM_RE);
        /* Verify the RAM is all zeros */
        g_assert(verify_area(pam_area[i].start, pam_area[i].end, 0));

        /* Switch to WE for the area */
        pam_set(dev, i, PAM_RE | PAM_WE);
        /* Write out a non-zero mask to the full area */
        write_area(pam_area[i].start, pam_area[i].end, 0x42);

        /* Rewriting an unchanged PAM value must preserve the active alias. */
        for (int repeat = 0; repeat < 4; repeat++) {
            pam_set(dev, i, PAM_RE | PAM_WE);
        }
        g_assert(verify_area(pam_area[i].start, pam_area[i].end, 0x42));

        /* With RE clear, reads must still come from PCI, not shadow RAM. */
        pam_set(dev, i, PAM_WE);
        g_assert(!verify_area(pam_area[i].start, pam_area[i].end, 0x42));

        /* Writes reach shadow RAM while PCI reads remain visible. */
        write_area(pam_area[i].start, pam_area[i].end, 0x82);
        g_assert(!verify_area(pam_area[i].start, pam_area[i].end, 0x82));
        pam_set(dev, i, PAM_RE | PAM_WE);
        /* Verify the area is our new mask */
        g_assert(verify_area(pam_area[i].start, pam_area[i].end, 0x82));

        /* Reset area */
        pam_set(dev, i, 0);

        /* Verify the area is not our new mask */
        g_assert(!verify_area(pam_area[i].start, pam_area[i].end, 0x82));
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_end();
}

#define ISA_BIOS_MAXSZ ((size_t)(128 * 1024))

static uint8_t firmware_pattern(size_t offset)
{
    /* Distinguish each 64 KiB bank as well as each byte within a bank. */
    return (uint8_t)(offset ^ (offset >> 16));
}

/*
 * Create a blob file, and return its absolute pathname as a dynamically
 * allocated string.
 * The file is closed before the function returns.
 * In case of error, the function aborts and prints the error message.
 */
static char *create_blob_file(size_t size)
{
    int fd;
    char *pathname;
    GError *error = NULL;
    g_autofree uint8_t *buf = g_malloc(size);

    fd = g_file_open_tmp("blob_XXXXXX", &pathname, &error);
    g_assert_no_error(error);
    close(fd);

    for (size_t i = 0; i < size; i++) {
        buf[i] = firmware_pattern(i);
    }

    g_file_set_contents(pathname, (char *)buf, size, &error);
    g_assert_no_error(error);

    return pathname;
}

static void test_i440fx_firmware(FirmwareTestFixture *fixture,
                                 gconstpointer user_data)
{
    char *fw_pathname, *cmdline;
    uint8_t *buf;
    size_t i, isa_bios_size;
    size_t size = GPOINTER_TO_UINT(user_data);

    fw_pathname = create_blob_file(size);
    g_assert(fw_pathname != NULL);

    /* Better hope the user didn't put metacharacters in TMPDIR and co. */
    cmdline = g_strdup_printf("-S -machine pc,max-fw-size=%zu %s%s",
                              size, fixture->is_bios
                                    ? "-bios "
                                    : "-drive if=pflash,format=raw,file=",
                              fw_pathname);
    g_test_message("qemu cmdline: %s", cmdline);
    qtest_start(cmdline);
    g_free(cmdline);

    /* QEMU has loaded the firmware (because qtest_start() only returns after
     * the QMP handshake completes). We must unlink the firmware blob right
     * here, because any assertion firing below would leak it in the
     * filesystem. This is also the reason why we recreate the blob every time
     * this function is invoked.
     */
    unlink(fw_pathname);
    g_free(fw_pathname);

    /* check below 4G */
    buf = g_malloc0(size);
    memread(0x100000000ULL - size, buf, size);
    for (i = 0; i < size; ++i) {
        g_assert_cmphex(buf[i], ==, firmware_pattern(i));
    }

    /* Check that ISA space aliases the top banks, not the first banks. */
    memset(buf, 0, size);
    isa_bios_size = MIN(ISA_BIOS_MAXSZ, size);
    memread(0x100000 - isa_bios_size, buf, isa_bios_size);
    for (i = 0; i < isa_bios_size; ++i) {
        g_assert_cmphex(buf[i], ==,
                        firmware_pattern(size - isa_bios_size + i));
    }

    /* Both firmware windows must still expose the same bytes after reset. */
    qtest_system_reset(global_qtest);
    memread(0x100000000ULL - size, buf, size);
    for (i = 0; i < size; ++i) {
        g_assert_cmphex(buf[i], ==, firmware_pattern(i));
    }
    memread(0x100000 - isa_bios_size, buf, isa_bios_size);
    for (i = 0; i < isa_bios_size; ++i) {
        g_assert_cmphex(buf[i], ==,
                        firmware_pattern(size - isa_bios_size + i));
    }

    g_free(buf);
    qtest_end();
}

/*
 * Execute a minimal, deterministic 256 KiB ROM through the Pentium reset
 * vector. A far jump must reload CS and reach the low BIOS alias, not the
 * corresponding high address. The two stores distinguish the stages.
 */
static void test_pc_bios_decode(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    const size_t size = 256 * 1024;
    g_autofree char *filename = create_blob_file(size);
    g_autofree char *quoted = g_shell_quote(filename);
    QTestState *qts = qtest_initf("-M %s -nodefaults -bios %s",
                                strict ? "pc" : "generic-pc", quoted);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *host = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QPCIDevice *piix = qpci_device_find(bus, QPCI_DEVFN(1, 0));
    const uint64_t upper = 0xffff0000ULL + 0x5a;
    const uint64_t lower = 0xfffe0000ULL + 0x5a;
    const uint64_t ext = 0xfffc0000ULL + 0x5a;
    const uint32_t low_legacy = 0xe005a;
    const uint8_t upper_byte = firmware_pattern(size - 0x10000 + 0x5a);
    const uint8_t lower_byte = firmware_pattern(size - 0x20000 + 0x5a);
    const uint8_t ext_byte = firmware_pattern(0x5a);

    unlink(filename);
    g_assert_nonnull(host);
    g_assert_nonnull(piix);
    g_assert_cmphex(qpci_config_readb(piix, 0x4e), ==,
                    strict ? 0xc3 : 0x03);
    g_assert_cmphex(qtest_readb(qts, upper), ==, upper_byte);
    g_assert_cmphex(qtest_readb(qts, 0xf005a), ==, upper_byte);
    g_assert_cmphex(qtest_readb(qts, lower), ==, lower_byte);
    g_assert_cmphex(qtest_readb(qts, low_legacy), ==, lower_byte);
    g_assert_cmphex(qtest_readb(qts, ext), ==, ext_byte);

    qpci_config_writeb(piix, 0x4e, 0x03);
    g_assert_cmphex(qtest_readb(qts, upper), ==, upper_byte);
    g_assert_cmphex(qtest_readb(qts, 0xf005a), ==, upper_byte);
    if (strict) {
        g_assert_cmphex(qtest_readb(qts, lower), !=, lower_byte);
        g_assert_cmphex(qtest_readb(qts, low_legacy), !=, lower_byte);
        g_assert_cmphex(qtest_readb(qts, ext), !=, ext_byte);
    } else {
        g_assert_cmphex(qtest_readb(qts, lower), ==, lower_byte);
        g_assert_cmphex(qtest_readb(qts, low_legacy), ==, lower_byte);
        g_assert_cmphex(qtest_readb(qts, ext), ==, ext_byte);
    }

    /* PAM5 low nibble controls E0000-E3FFF independently of BIOSCS#. */
    pam_set(host, 10, PAM_RE | PAM_WE);
    qtest_writeb(qts, low_legacy, 0x96);
    g_assert_cmphex(qtest_readb(qts, low_legacy), ==, 0x96);

    qpci_config_writew(piix, 0x4e, 0x0043);
    g_assert_cmphex(qtest_readb(qts, lower), ==, lower_byte);
    g_assert_cmphex(qtest_readb(qts, low_legacy), ==, 0x96);
    if (strict) {
        g_assert_cmphex(qtest_readb(qts, ext), !=, ext_byte);
    }
    pam_set(host, 10, 0);
    g_assert_cmphex(qtest_readb(qts, low_legacy), ==, lower_byte);

    qpci_config_writeb(piix, 0x4e, 0x83);
    g_assert_cmphex(qtest_readb(qts, ext), ==, ext_byte);
    if (strict) {
        g_assert_cmphex(qtest_readb(qts, lower), !=, lower_byte);
        g_assert_cmphex(qtest_readb(qts, low_legacy), !=, lower_byte);
    }
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(piix, 0x4e), ==,
                    strict ? 0xc3 : 0x03);
    g_assert_cmphex(qtest_readb(qts, upper), ==, upper_byte);
    g_assert_cmphex(qtest_readb(qts, lower), ==, lower_byte);
    g_assert_cmphex(qtest_readb(qts, low_legacy), ==, lower_byte);
    g_assert_cmphex(qtest_readb(qts, ext), ==, ext_byte);
    g_free(piix);
    g_free(host);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_bios_entry(gconstpointer opaque)
{
    unsigned variant = GPOINTER_TO_UINT(opaque);
    bool pflash = variant & 1;
    bool protected = variant & 2;
    const size_t size = 256 * 1024;
    static const uint8_t reset_code[] = {
        0xc6, 0x06, 0x00, 0x05, 0x52, /* mov byte [0x500], 'R' */
        0xea, 0x5b, 0xe0, 0x00, 0xf0, /* ljmp 0xf000:0xe05b */
    };
    static const uint8_t post_code[] = {
        0xc6, 0x06, 0x01, 0x05, 0x50, /* mov byte [0x501], 'P' */
        0xfa,                         /* cli */
        0xf4,                         /* hlt */
        0xeb, 0xfd,                   /* jmp back to hlt */
    };
    /* SeaBIOS-style transition from real mode into a flat 32-bit GDT.
     * The test supplies the GDT in writable RAM with A initially clear.
     */
    static const uint8_t enter_pm[] = {
        0xc6, 0x06, 0x01, 0x05, 0x50, /* mov byte [0x501], 'P' */
        0xfa,                         /* cli */
        0x0f, 0x01, 0x16, 0x00, 0x06, /* lgdt [0x600] */
        0x0f, 0x20, 0xc0,             /* mov eax, cr0 */
        0x0c, 0x01,                   /* or al, 1 */
        0x0f, 0x22, 0xc0,             /* mov cr0, eax */
        0x66, 0xea, 0x00, 0xe1, 0x0f, 0x00, 0x08, 0x00,
                                      /* ljmp 0x08:0x000fe100 */
    };
    static const uint8_t pm_code[] = {
        0x66, 0xb8, 0x10, 0x00,       /* mov ax, 0x10 */
        0x8e, 0xd8,                   /* mov ds, ax */
        0x8e, 0xd0,                   /* mov ss, ax */
        0x8e, 0xc0,                   /* mov es, ax */
        0xbc, 0x00, 0x70, 0x00, 0x00, /* mov esp, 0x7000 */
        0xc6, 0x05, 0x02, 0x05, 0x00, 0x00, 0x4d,
                                      /* mov byte [0x502], 'M' */
        0xfa, 0xf4, 0xeb, 0xfd,       /* cli; hlt; jmp to hlt */
    };
    g_autofree uint8_t *image = NULL;
    g_autofree char *filename = NULL;
    g_autofree char *quoted = NULL;
    g_autofree char *drive = NULL;
    g_autofree char *regs = NULL;
    GError *error = NULL;
    QTestState *qts;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("Reset-vector execution requires TCG");
        return;
    }

    image = g_malloc(size);
    memset(image, 0xff, size);
    memcpy(image + size - 16, reset_code, sizeof(reset_code));
    if (protected) {
        memcpy(image + size - 0x10000 + 0xe05b, enter_pm, sizeof(enter_pm));
        memcpy(image + size - 0x10000 + 0xe100, pm_code, sizeof(pm_code));
    } else {
        memcpy(image + size - 0x10000 + 0xe05b, post_code, sizeof(post_code));
    }
    fd = g_file_open_tmp("qtest-pc-entry-XXXXXX", &filename, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_file_set_contents(filename, (const char *)image, size, &error);
    g_assert_no_error(error);

    drive = pflash ? g_strdup_printf("if=pflash,format=raw,file=%s",
                                    filename) : g_strdup(filename);
    quoted = g_shell_quote(drive);
    qts = qtest_initf("-M pc,hpet=off -cpu pentium -smp 1 -nodefaults "
                      "-accel tcg -S %s %s",
                      pflash ? "-drive" : "-bios", quoted);

    for (unsigned pass = 0; pass < 2; pass++) {
        int64_t deadline;

        if (pass) {
            qtest_system_reset(qts);
        }
        g_clear_pointer(&regs, g_free);
        regs = qtest_hmp(qts, "info registers");
        g_assert_nonnull(strstr(regs, "EIP=0000fff0"));
        g_assert_nonnull(strstr(regs, "CS =f000 ffff0000"));

        qtest_writeb(qts, 0x500, 0);
        qtest_writeb(qts, 0x501, 0);
        qtest_writeb(qts, 0x502, 0);
        if (protected) {
            qtest_writew(qts, 0x600, 23);
            qtest_writel(qts, 0x602, 0x610);
            qtest_writeq(qts, 0x610, 0);
            qtest_writeq(qts, 0x618, UINT64_C(0x00cf9a000000ffff));
            qtest_writeq(qts, 0x620, UINT64_C(0x00cf92000000ffff));
        }
        g_assert_cmphex(qtest_readb(qts, 0xfffffff0ULL), ==, reset_code[0]);
        g_assert_cmphex(qtest_readb(qts, 0xfe05b), ==, post_code[0]);
        qtest_qmp_assert_success(qts, "{'execute':'cont'}");

        deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
        while (g_get_monotonic_time() < deadline &&
               qtest_readb(qts, protected ? 0x502 : 0x501) !=
                   (protected ? 'M' : 'P')) {
            g_usleep(1000);
        }
        qtest_qmp_assert_success(qts, "{'execute':'stop'}");
        g_assert_cmphex(qtest_readb(qts, 0x500), ==, 'R');
        g_assert_cmphex(qtest_readb(qts, 0x501), ==, 'P');
        g_clear_pointer(&regs, g_free);
        regs = qtest_hmp(qts, "info registers");
        if (protected) {
            g_assert_cmphex(qtest_readb(qts, 0x502), ==, 'M');
            g_assert_cmphex(qtest_readb(qts, 0x61d), ==, 0x9b);
            g_assert_cmphex(qtest_readb(qts, 0x625), ==, 0x93);
            g_assert_nonnull(strstr(regs, "CS =0008 00000000"));
        } else {
            g_assert_nonnull(strstr(regs, "CS =f000 000f0000"));
        }
    }

    qtest_quit(qts);
    unlink(filename);
}

/*
 * Test precise real-mode #GP delivery for an out-of-limit far target.
 * The vector handler records success; the otherwise executable target
 * records failure. Inspect the original CS:IP on the exception stack.
 */
static void test_pc_cs_limit(gconstpointer opaque)
{
    unsigned kind = GPOINTER_TO_UINT(opaque);
    static const uint8_t reset_code[] = { 0xea, 0x00, 0xe0, 0x00, 0xf0 };
    static const uint8_t prologue[] = { 0xfa, 0xbc, 0x00, 0x70 };
    static const uint8_t jumps[][10] = {
        { 0x66, 0xea, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00 },
        { 0x66, 0x9a, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00 },
        /* push dword selector; push dword offset; retfd appended below */
        { 0x66, 0x6a, 0x00, 0x66, 0x68, 0x00, 0x00, 0x01, 0x00 },
    };
    static const uint8_t handler[] = {
        0xc6, 0x06, 0x03, 0x05, 0x47, 0xfa, 0xf4, 0xeb, 0xfd,
    };
    static const uint8_t bad_target[] = {
        0xc6, 0x06, 0x03, 0x05, 0x42, 0xfa, 0xf4, 0xeb, 0xfd,
    };
    const size_t size = 256 * 1024;
    g_autofree uint8_t *image = g_malloc(size);
    g_autofree char *filename = NULL;
    g_autofree char *quoted = NULL;
    GError *error = NULL;
    QTestState *qts;
    unsigned offset = size - 0x2000;
    unsigned fault_ip = 0xe004;
    unsigned frame_sp = 0x6ffa;
    int fd;
    int64_t deadline;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("CS limit execution requires TCG");
        return;
    }
    memset(image, 0xff, size);
    memcpy(image + size - 16, reset_code, sizeof(reset_code));
    memcpy(image + offset, prologue, sizeof(prologue));
    if (kind == 2) {
        memcpy(image + offset + 4, jumps[kind], 9);
        image[offset + 13] = 0x66;
        image[offset + 14] = 0xcb;
        fault_ip += 9;
        frame_sp -= 8;
    } else {
        memcpy(image + offset + 4, jumps[kind], 8);
    }
    fd = g_file_open_tmp("qtest-pc-cs-limit-XXXXXX", &filename, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_file_set_contents(filename, (const char *)image, size, &error);
    g_assert_no_error(error);
    quoted = g_shell_quote(filename);
    qts = qtest_initf("-M pc,hpet=off -cpu pentium -smp 1 -nodefaults "
                      "-accel tcg -S -bios %s", quoted);

    qtest_writel(qts, 13 * 4, 0x00000800); /* #GP real-mode vector */
    qtest_memwrite(qts, 0x800, handler, sizeof(handler));
    qtest_memwrite(qts, 0x10000, bad_target, sizeof(bad_target));
    qtest_writeb(qts, 0x503, 0);
    qtest_qmp_assert_success(qts, "{'execute':'cont'}");
    deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (g_get_monotonic_time() < deadline &&
           !qtest_readb(qts, 0x503)) {
        g_usleep(1000);
    }
    qtest_qmp_assert_success(qts, "{'execute':'stop'}");
    g_assert_cmphex(qtest_readb(qts, 0x503), ==, 'G');
    g_assert_cmphex(qtest_readw(qts, frame_sp), ==, fault_ip);
    g_assert_cmphex(qtest_readw(qts, frame_sp + 2), ==, 0xf000);
    qtest_quit(qts);
    unlink(filename);
}

/*
 * INT 2Fh transports DOS/Windows multiplex calls; the handler is guest
 * code. An invalid stack must fault before any of its frame is written.
 */
static void test_pc_int2f(gconstpointer opaque)
{
    bool bad_stack = GPOINTER_TO_INT(opaque);
    static const uint8_t reset_code[] = {
        0xea, 0x00, 0xe0, 0x00, 0xf0,
    };
    static const uint8_t code[] = {
        0xfa,                         /* cli */
        0x80, 0x3e, 0x03, 0x05, 0x00, /* cmp byte [0x503], 0 */
        0x75, 0x18,                   /* jne second boot */
        0xc6, 0x06, 0x03, 0x05, 0x53, /* marker = 'S' */
        0xbc, 0x00, 0x70,             /* mov sp, 0x7000 (or 5) */
        0xb8, 0x00, 0x16,             /* mov ax, 0x1600 */
        0xcd, 0x2f,                   /* int 0x2f */
        0xa3, 0x04, 0x05,             /* mov [0x504], ax */
        0xc6, 0x06, 0x03, 0x05, 0x42, /* marker = 'B' */
        0xf4, 0xeb, 0xfd,             /* hlt loop */
        0xc6, 0x06, 0x03, 0x05, 0x52, /* second boot: marker = 'R' */
        0xf4, 0xeb, 0xfd,
    };
    static const uint8_t handler[] = {
        0xb8, 0x03, 0x0a,             /* synthetic AX response */
        0xcf,                         /* iret */
    };
    const size_t size = 256 * 1024;
    const size_t off = size - 0x2000;
    g_autofree uint8_t *image = g_malloc(size);
    g_autofree char *filename = NULL;
    g_autofree char *quoted = NULL;
    GError *error = NULL;
    QTestState *qts;
    int fd;
    int64_t deadline;
    uint8_t marker;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("INT 2Fh execution requires TCG");
        return;
    }
    memset(image, 0xff, size);
    memcpy(image + size - 16, reset_code, sizeof(reset_code));
    memcpy(image + off, code, sizeof(code));
    if (bad_stack) {
        image[off + 14] = 5;
        image[off + 15] = 0;
    }
    fd = g_file_open_tmp("qtest-pc-int2f-XXXXXX", &filename, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_file_set_contents(filename, (const char *)image, size, &error);
    g_assert_no_error(error);
    quoted = g_shell_quote(filename);
    qts = qtest_initf("-M pc,hpet=off -cpu pentium -smp 1 -nodefaults "
                      "-accel tcg -S -bios %s", quoted);

    qtest_writel(qts, 0x2f * 4, 0x00000800);
    qtest_writel(qts, 12 * 4, 0x00000800);
    qtest_writel(qts, 8 * 4, 0x00000800);
    qtest_memwrite(qts, 0x800, handler, sizeof(handler));
    qtest_writeb(qts, 0x503, 0);
    qtest_writew(qts, 0x504, 0);
    qtest_writew(qts, 1, 0xaaaa);
    qtest_writew(qts, 3, 0xbbbb);
    qtest_writew(qts, 0xffff, 0xcccc);
    qtest_qmp_assert_success(qts, "{'execute':'cont'}");
    deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    do {
        marker = qtest_readb(qts, 0x503);
        if (marker == 'B' || marker == 'R') {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);
    qtest_qmp_assert_success(qts, "{'execute':'stop'}");
    if (bad_stack) {
        /* #SS, then #DF, then shutdown/reset; no partial stack frame. */
        g_assert_cmphex(marker, ==, 'R');
        g_assert_cmphex(qtest_readw(qts, 1), ==, 0xaaaa);
        g_assert_cmphex(qtest_readw(qts, 3), ==, 0xbbbb);
        g_assert_cmphex(qtest_readw(qts, 0xffff), ==, 0xcccc);
        g_assert_cmphex(qtest_readw(qts, 0x504), ==, 0);
    } else {
        g_assert_cmphex(marker, ==, 'B');
        g_assert_cmphex(qtest_readw(qts, 0x504), ==, 0x0a03);
        g_assert_cmphex(qtest_readw(qts, 0x6ffa), ==, 0xe015);
        g_assert_cmphex(qtest_readw(qts, 0x6ffc), ==, 0xf000);
    }
    qtest_quit(qts);
    unlink(filename);
}

/*
 * RETF imm16 releases bytes, not words. A 32-bit return frame in a
 * 16-bit stack segment still updates only SP, preserving upper ESP.
 */
static void test_pc_retf_immediate(gconstpointer opaque)
{
    unsigned variant = GPOINTER_TO_UINT(opaque);
    bool wide = variant & 1;
    static const uint16_t adjustments[] = { 0, 8, 0x8000, 0xffff };
    uint16_t adjust = adjustments[variant >> 1];
    const uint32_t initial_esp = 0x12347000;
    uint32_t expected_esp = (initial_esp & 0xffff0000) |
        (uint16_t)(initial_esp + (wide ? 8 : 4) + adjust);
    static const uint8_t reset_code[] = {
        0xea, 0x00, 0xe0, 0x00, 0xf0,
    };
    static const uint8_t prologue[] = {
        0xfa,                         /* cli */
        0x66, 0xbc, 0x00, 0x70, 0x34, 0x12, /* mov esp, 0x12347000 */
    };
    static const uint8_t handler[] = {
        0x66, 0x89, 0x26, 0x04, 0x05, /* mov [0x504], esp */
        0xc6, 0x06, 0x08, 0x05, 0x52, /* mov byte [0x508], 'R' */
        0xfa, 0xf4, 0xeb, 0xfd,
    };
    const size_t size = 256 * 1024;
    g_autofree uint8_t *image = g_malloc(size);
    g_autofree char *filename = NULL;
    g_autofree char *quoted = NULL;
    GError *error = NULL;
    QTestState *qts;
    size_t off = size - 0x2000;
    int fd;
    int64_t deadline;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("RETF execution requires TCG");
        return;
    }
    memset(image, 0xff, size);
    memcpy(image + size - 16, reset_code, sizeof(reset_code));
    memcpy(image + off, prologue, sizeof(prologue));
    off += sizeof(prologue);
    if (wide) {
        image[off++] = 0x66;
    }
    image[off++] = 0xca;
    image[off++] = adjust & 0xff;
    image[off] = adjust >> 8;

    fd = g_file_open_tmp("qtest-pc-retf-XXXXXX", &filename, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_file_set_contents(filename, (const char *)image, size, &error);
    g_assert_no_error(error);
    quoted = g_shell_quote(filename);
    qts = qtest_initf("-M pc,hpet=off -cpu pentium -smp 1 -nodefaults "
                      "-accel tcg -S -bios %s", quoted);

    if (wide) {
        qtest_writel(qts, 0x7000, 0x800);
        qtest_writel(qts, 0x7004, 0xabcd0000);
    } else {
        qtest_writew(qts, 0x7000, 0x800);
        qtest_writew(qts, 0x7002, 0);
    }
    qtest_memwrite(qts, 0x800, handler, sizeof(handler));
    qtest_writel(qts, 0x504, 0);
    qtest_writeb(qts, 0x508, 0);
    qtest_qmp_assert_success(qts, "{'execute':'cont'}");
    deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (g_get_monotonic_time() < deadline &&
           !qtest_readb(qts, 0x508)) {
        g_usleep(1000);
    }
    qtest_qmp_assert_success(qts, "{'execute':'stop'}");
    g_assert_cmphex(qtest_readb(qts, 0x508), ==, 'R');
    g_assert_cmphex(qtest_readl(qts, 0x504), ==, expected_esp);
    qtest_quit(qts);
    unlink(filename);
}

static void add_firmware_test(const char *testpath,
                              void (*setup_fixture)(FirmwareTestFixture *f,
                                                    gconstpointer test_data))
{
    static const unsigned sizes[] = { 65536, 131072, 262144, 524288 };

    for (size_t i = 0; i < ARRAY_SIZE(sizes); i++) {
        g_autofree char *case_path =
            g_strdup_printf("%s/%uKiB", testpath, sizes[i] / 1024);

        qtest_add(case_path, FirmwareTestFixture, GUINT_TO_POINTER(sizes[i]),
                  setup_fixture, test_i440fx_firmware, NULL);
    }
}

static void request_bios(FirmwareTestFixture *fixture,
                         gconstpointer user_data)
{
    fixture->is_bios = true;
}

static void request_pflash(FirmwareTestFixture *fixture,
                           gconstpointer user_data)
{
    fixture->is_bios = false;
}

typedef struct SSTTest {
    const char *model;
    uint32_t capacity;
    uint8_t id;
} SSTTest;

static const SSTTest sst_tests[] = {
    { "sst39sf010a", 128 * 1024, 0xb5 },
    { "sst39sf020a", 256 * 1024, 0xb6 },
    { "sst39sf040", 512 * 1024, 0xb7 },
};

static void sst_unlock(QTestState *qts, uint64_t base, uint8_t cmd)
{
    qtest_writeb(qts, base + 0x5555, 0xaa);
    qtest_writeb(qts, base + 0x2aaa, 0x55);
    qtest_writeb(qts, base + 0x5555, cmd);
}

static void test_sst_rom(gconstpointer opaque)
{
    const SSTTest *test = opaque;
    uint64_t base = 0x100000000ULL - test->capacity;
    uint64_t last = base + test->capacity - 1;
    g_autofree char *image = create_blob_file(65536);
    g_autofree char *quoted = g_shell_quote(image);
    QTestState *qts = qtest_initf("-machine pc,rom-chip=%s -nodefaults "
                                  "-bios %s", test->model, quoted);
    uint8_t status;

    unlink(image);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xff);
    g_assert_cmphex(qtest_readb(qts, last), ==, firmware_pattern(65535));
    g_assert_cmphex(qtest_readb(qts, 0xf0000), ==, firmware_pattern(0));
    g_assert_cmphex(qtest_readb(qts, 0xe0000), ==, 0xff);

    /* Generic AMD unlock addresses must not identify this SST device. */
    qtest_writeb(qts, base + 0x555, 0xaa);
    qtest_writeb(qts, base + 0x2aa, 0x55);
    qtest_writeb(qts, base + 0x555, 0x90);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xff);
    sst_unlock(qts, base, 0x90);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xbf);
    g_assert_cmphex(qtest_readb(qts, base + 1), ==, test->id);
    qtest_writeb(qts, base, 0xf0);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xff);

    /* Reset must also leave identification mode and restore both aliases. */
    sst_unlock(qts, base, 0x90);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xbf);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readb(qts, base), ==, 0xff);
    g_assert_cmphex(qtest_readb(qts, last), ==, firmware_pattern(65535));
    g_assert_cmphex(qtest_readb(qts, 0xfffff), ==, firmware_pattern(65535));

    /* Direct stores are ignored; a complete unlock permits byte program. */
    qtest_writeb(qts, base + 0x1000, 0);
    g_assert_cmphex(qtest_readb(qts, base + 0x1000), ==, 0xff);
    sst_unlock(qts, base, 0xa0);
    qtest_writeb(qts, base + 0x1000, 0x12);
    status = qtest_readb(qts, base + 0x1000);
    g_assert_cmphex(status & 0x80, ==, 0x80);
    g_assert_cmphex((status ^ qtest_readb(qts, base + 0x1000)) & 0x40,
                    ==, 0x40);
    qtest_writeb(qts, base, 0xf0);
    qtest_clock_step(qts, 14000);
    g_assert_cmphex(qtest_readb(qts, base + 0x1000), ==, 0x12);

    sst_unlock(qts, base, 0xa0);
    qtest_writeb(qts, base + 0x2000, 0x34);
    qtest_clock_step(qts, 14000);
    g_assert_cmphex(qtest_readb(qts, base + 0x2000), ==, 0x34);

    /* Complete programming without polling, then check both aliases. */
    sst_unlock(qts, base, 0xa0);
    qtest_writeb(qts, last - 0x100, 0x12);
    qtest_clock_step(qts, 14000);
    g_assert_cmphex(qtest_readb(qts, last - 0x100), ==, 0x12);
    g_assert_cmphex(qtest_readb(qts, 0xffeff), ==, 0x12);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readb(qts, 0xffeff), ==, 0x12);
    g_assert_cmphex(qtest_readb(qts, last - 0x100), ==, 0x12);

    /* Erasing one sector must leave its neighbor and the BIOS untouched. */
    sst_unlock(qts, base, 0x80);
    qtest_writeb(qts, base + 0x5555, 0xaa);
    qtest_writeb(qts, base + 0x2aaa, 0x55);
    qtest_writeb(qts, base + 0x1001, 0x30);
    g_assert_cmphex(qtest_readb(qts, base + 0x1000) & 0x80, ==, 0);
    qtest_clock_step(qts, 18000000);
    g_assert_cmphex(qtest_readb(qts, base + 0x1000), ==, 0xff);
    g_assert_cmphex(qtest_readb(qts, base + 0x2000), ==, 0x34);
    g_assert_cmphex(qtest_readb(qts, 0xf0000), ==, 0);

    sst_unlock(qts, base, 0x80);
    sst_unlock(qts, base, 0x10);
    qtest_clock_step(qts, 70000000);
    g_assert_cmphex(qtest_readb(qts, base + 0x2000), ==, 0xff);
    g_assert_cmphex(qtest_readb(qts, 0xf0000), ==, 0xff);
    qtest_quit(qts);
}

static void test_pc_pam_read_routing(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    g_autofree char *image = create_blob_file(65536);
    g_autofree char *quoted = g_shell_quote(image);
    QTestState *qts = qtest_initf(
        "-M pc,rom-chip=sst39sf010a -nodefaults -bios %s "
        "-global i440FX.strict-pam-read-routing=%s",
        quoted, strict ? "on" : "off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *host = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    const uint64_t high = 0xffff0000ULL;
    const uint32_t low = 0xf0000;
    const uint32_t off = 0x1234;
    uint8_t original = firmware_pattern(off);
    uint8_t expected = strict ? original & 0x10 : original;

    unlink(image);
    g_assert_nonnull(host);
    g_assert_cmphex(qtest_readb(qts, high + off), ==, original);

    /* Populate shadow DRAM, then steer writes to PCI and reads to DRAM. */
    pam_set(host, 1, PAM_RE | PAM_WE);
    qtest_writel(qts, low + off, 0x12345678);
    pam_set(host, 1, PAM_RE);
    g_assert_cmphex(qtest_readl(qts, low + off), ==, 0x12345678);

    /* Execute a real x8 flash command through the legacy memory window. */
    sst_unlock(qts, low, 0xa0);
    qtest_writeb(qts, low + off, 0x10);
    qtest_clock_step(qts, 14000);
    g_assert_cmphex(qtest_readl(qts, low + off), ==, 0x12345678);
    g_assert_cmphex(qtest_readb(qts, high + off), ==, expected);

    pam_set(host, 1, 0);
    g_assert_cmphex(qtest_readb(qts, low + off), ==, expected);
    pam_set(host, 1, PAM_RE);
    g_assert_cmphex(qtest_readl(qts, low + off), ==, 0x12345678);
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(host, 0x59), ==, 0);
    g_assert_cmphex(qtest_readb(qts, low + off), ==, expected);

    g_free(host);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_cmos_fpu(gconstpointer opaque)
{
    bool fpu = GPOINTER_TO_INT(opaque);
    g_autofree char *args = g_strdup_printf(
        "-M pc -nodefaults -cpu pentium,mmx=off,fpu=%s",
        fpu ? "on" : "off");
    QTestState *qts = qtest_init(args);

    /* The equipment byte must reflect the requested CPU's FPU feature. */
    qtest_outb(qts, 0x70, 0x14);
    g_assert_cmphex(qtest_inb(qts, 0x71) & 0x02, ==, fpu ? 0x02 : 0);

    qtest_quit(qts);
}

static void test_i440fx_isa_serial_indices(void)
{
    QTestState *qts = qtest_init(
        "-M pc -nodefaults -serial none "
        "-chardev null,id=com2 -device isa-serial,index=1,chardev=com2 "
        "-chardev null,id=comauto -device isa-serial,chardev=comauto");

    /* A sparse explicit index must not be reused by an automatic one. */
    qtest_outb(qts, 0x2ff, 0x55);
    qtest_outb(qts, 0x3ff, 0xaa);
    g_assert_cmphex(qtest_inb(qts, 0x2ff), ==, 0x55);
    g_assert_cmphex(qtest_inb(qts, 0x3ff), ==, 0xaa);

    qtest_quit(qts);
}

static void test_i440fx_uart_profile(gconstpointer opaque)
{
    const char *type = opaque;
    bool has_fifo = !strcmp(type, "ns16550a") ||
                    !strcmp(type, "isa-serial");
    QTestState *qts = qtest_initf(
        "-M pc -nodefaults -serial none "
        "-chardev null,id=com1 -device %s,index=0,chardev=com1 "
        "-chardev null,id=com2 -device isa-serial,chardev=com2", type);

    /* Both older parts have the scratch register. The automatic port
     * must select COM2 even when COM1 uses a derived UART type. */
    qtest_outb(qts, 0x3ff, 0x55);
    qtest_outb(qts, 0x2ff, 0xaa);
    g_assert_cmphex(qtest_inb(qts, 0x3ff), ==, 0x55);
    g_assert_cmphex(qtest_inb(qts, 0x2ff), ==, 0xaa);

    /* FIFO enable and disable probe, independent of the scratch test. */
    qtest_outb(qts, 0x3fa, 0xc7);
    g_assert_cmphex(qtest_inb(qts, 0x3fa) & 0xc0, ==,
                    has_fifo ? 0xc0 : 0);
    qtest_outb(qts, 0x3fa, 0);
    g_assert_cmphex(qtest_inb(qts, 0x3fa) & 0xc0, ==, 0);

    /* DLAB retains independent divisor access. */
    qtest_outb(qts, 0x3fb, 0x80);
    qtest_outb(qts, 0x3f8, 12);
    qtest_outb(qts, 0x3f9, 0);
    g_assert_cmphex(qtest_inb(qts, 0x3f8), ==, 12);
    g_assert_cmphex(qtest_inb(qts, 0x3f9), ==, 0);
    qtest_outb(qts, 0x3fb, 3);

    /* In character mode, FCR writes must not clear received data on
     * the two UARTs that do not implement FCR. */
    if (!has_fifo) {
        qtest_outb(qts, 0x3fc, 0x10);
        qtest_outb(qts, 0x3f8, 0x5a);
        g_assert_cmphex(qtest_inb(qts, 0x3fd) & 1, ==, 1);
        qtest_outb(qts, 0x3fa, 7);
        g_assert_cmphex(qtest_inb(qts, 0x3fd) & 1, ==, 1);
        g_assert_cmphex(qtest_inb(qts, 0x3f8), ==, 0x5a);
    }

    qtest_outb(qts, 0x3fa, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x3fa) & 0xc0, ==, 0);
    qtest_quit(qts);
}

/* Read each response as the guest consumes it, allowing the character
 * backend to deliver the next byte. No real network or phone line.
 */
static void modem_command_at(QTestState *qts, uint16_t base,
                             const char *command, const char *expected)
{
    GString *response = g_string_new(NULL);

    for (const char *p = command; *p; p++) {
        qtest_outb(qts, base, *p);
        while (qtest_inb(qts, base + 5) & 1) {
            g_assert_cmpuint(response->len, <, 256);
            g_string_append_c(response, qtest_inb(qts, base));
        }
    }
    g_assert_nonnull(strstr(response->str, expected));
    g_string_free(response, true);
}

static void modem_command(QTestState *qts, const char *command,
                          const char *expected)
{
    modem_command_at(qts, 0x2f8, command, expected);
}

static void test_i440fx_dataport_3740_ports(gconstpointer opaque)
{
    static const uint16_t bases[] = { 0x3f8, 0x2f8, 0x3e8, 0x2e8 };
    unsigned index = GPOINTER_TO_UINT(opaque);
    unsigned other = index ^ 1;
    uint16_t base = bases[index];
    uint16_t other_base = bases[other];
    QTestState *qts = qtest_initf(
        "-M pc -nodefaults -serial none "
        "-chardev modem,id=m,model=att-paradyne-3740,host=127.0.0.1,port=54321 "
        "-device ns16550a,index=%u,chardev=m "
        "-chardev null,id=other -device ns16550a,index=%u,chardev=other",
        index, other);

    /* The line endpoint is fixed; only the computer's UART moves. */
    qtest_outb(qts, base + 7, 0x55);
    qtest_outb(qts, other_base + 7, 0xaa);
    g_assert_cmphex(qtest_inb(qts, base + 7), ==, 0x55);
    g_assert_cmphex(qtest_inb(qts, other_base + 7), ==, 0xaa);

    qtest_outb(qts, base + 3, 3);
    qtest_outb(qts, other_base + 3, 3);
    qtest_outb(qts, other_base + 4, 3);
    g_assert_cmphex(qtest_inb(qts, base + 6) & 0x10, ==, 0);
    qtest_outb(qts, base + 4, 3);
    g_assert_cmphex(qtest_inb(qts, base + 6) & 0x10, ==, 0x10);

    /* No ATD is sent: the test never opens a TCP connection. */
    modem_command_at(qts, base, "ATE0\r", "OK");
    modem_command_at(qts, base, "ATI0\r", "28800");
    g_assert_cmphex(qtest_inb(qts, other_base + 5) & 1, ==, 0);
    qtest_quit(qts);
}

static void test_i440fx_dataport_3740_cable(gconstpointer opaque)
{
    bool full = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf(
        "-M pc -nodefaults -serial none "
        "-chardev modem,id=m,model=att-paradyne-3740,cable=%s "
        "-device ns16550a,index=1,chardev=m",
        full ? "full" : "three-wire");

    qtest_irq_intercept_in(qts, "ioapic");
    qtest_outb(qts, 0x2fb, 3);
    qtest_outb(qts, 0x2fc, 8);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, full ? 0x20 : 0);
    qtest_outb(qts, 0x2f9, 8);
    qtest_outb(qts, 0x2fc, 0x0b);
    g_assert_cmpint(qtest_get_irq(qts, 3), ==, full);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf1, ==, full ? 0x31 : 0);

    modem_command(qts, "ATE0\r", "OK");
    modem_command(qts, "ATI0\r", "28800");
    modem_command(qts, "AT&C0\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0x88, ==, full ? 0x88 : 0);
    modem_command(qts, "AT&C1\r", "OK");
    qtest_inb(qts, 0x2fe);

    /* UART diagnostic loopback is independent of the external cable. */
    qtest_outb(qts, 0x2fc, 0x1f);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0xf0);
    qtest_outb(qts, 0x2fc, 0x0b);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, full ? 0x30 : 0);
    qtest_quit(qts);
}

static void test_i440fx_isa_modem(gconstpointer opaque)
{
    const char *model = opaque;
    QTestState *qts = qtest_initf(
        "-M pc -nodefaults -serial none -device %s,index=1,id=modem "
        "-chardev null,id=other -device ns16550a,chardev=other", model);

    /* Modem occupies COM2; a separately attached UART gets COM1. */
    qtest_outb(qts, 0x2ff, 0x55);
    qtest_outb(qts, 0x3ff, 0xaa);
    g_assert_cmphex(qtest_inb(qts, 0x2ff), ==, 0x55);
    g_assert_cmphex(qtest_inb(qts, 0x3ff), ==, 0xaa);

    qtest_outb(qts, 0x2fb, 3);
    qtest_outb(qts, 0x2fc, 0x0b);
    modem_command(qts, "AT\r", "\r\nOK\r\n");
    modem_command(qts, "ATE0\r", "\r\nOK\r\n");
    modem_command(qts, "ATI3\r",
                  !strcmp(model, "hayes-accura-2400") ? "Hayes Accura 2400" :
                  !strcmp(model, "rockwell-voice-14400") ? "Rockwell-compatible" :
                  !strcmp(model, "att-paradyne-dataport-3711") ? "3711" :
                  "3740");
    modem_command(qts, "ATD0\r", "NO DIALTONE");
    modem_command(qts, "ATA\r", "NO CARRIER");
    qtest_system_reset(qts);
    qtest_outb(qts, 0x2fb, 3);
    modem_command(qts, "AT\r", "AT\r\r\nOK");
    qtest_quit(qts);
}

static void test_i440fx_dataport_3740_line(gconstpointer opaque)
{
    bool integrated = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(integrated ?
        "-M pc -nodefaults -serial none "
        "-device att-paradyne-3740,index=1" :
        "-M pc -nodefaults -serial none "
        "-chardev modem,id=m,model=att-paradyne-3740 "
        "-device ns16550a,index=1,chardev=m");

    qtest_outb(qts, 0x2fb, 3);
    /* Factory CTS follows DTR; DSR remains high, DCD and RI low. */
    qtest_outb(qts, 0x2fc, 8);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x20);
    qtest_outb(qts, 0x2fc, 9);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x30);

    modem_command(qts, "ATE0\r", "OK");
    modem_command(qts, "AT\\N7\\Q3%C1S7=60\r", "OK");
    modem_command(qts, "AT\\N8\r", "ERROR");
    modem_command(qts, "AT\\D0\r", "OK");
    qtest_outb(qts, 0x2fc, 8);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x30);
    modem_command(qts, "AT\\D2\r", "ERROR");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x30);
    modem_command(qts, "AT\\D1\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x20);

    modem_command(qts, "AT&C0\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0x80, ==, 0x80);
    modem_command(qts, "AT&C1\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0x80, ==, 0);

    /* DCE output changes must latch without a clock step or MSR read. */
    qtest_irq_intercept_in(qts, "ioapic");
    qtest_outb(qts, 0x2f9, 8);
    modem_command(qts, "AT&C0\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fa) & 0xf, ==, 0);
    g_assert_true(qtest_get_irq(qts, 3));
    modem_command(qts, "AT&C1\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0x88, ==, 0x08);
    g_assert_false(qtest_get_irq(qts, 3));

    modem_command(qts, "AT\\D0\r", "OK");
    g_assert_true(qtest_get_irq(qts, 3));
    modem_command(qts, "AT\\D1\r", "OK");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0x11, ==, 0x01);
    g_assert_false(qtest_get_irq(qts, 3));
    qtest_outb(qts, 0x2f9, 0);

    modem_command(qts, "ATX4D0\r", "NO DIALTONE");
    modem_command(qts, "ATX0D0\r", "NO CARRIER");
    modem_command(qts, "ATX1D0\r", "NO CARRIER");
    modem_command(qts, "ATX2D0\r", "NO DIALTONE");
    modem_command(qts, "ATX3D0\r", "NO CARRIER");
    modem_command(qts, "ATA\r", "NO CARRIER");
    modem_command(qts, "ATO\r", "NO CARRIER");
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xc0, ==, 0);

    if (integrated) {
        qtest_outb(qts, 0x2fc, 9);
        modem_command(qts, "AT\\D0\r", "OK");
        qtest_system_reset(qts);
        g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x20);
    }
    qtest_quit(qts);
}

/*
 * The UART interrupt threshold is not its receive capacity. Enter
 * loopback before reading to prevent the backend from refilling the
 * FIFO and hiding a stall at the threshold.
 */
static void test_i440fx_dataport_3740_fifo(gconstpointer opaque)
{
    bool integrated = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(integrated ?
        "-M pc -nodefaults -serial none "
        "-device att-paradyne-3740,index=1" :
        "-M pc -nodefaults -serial none "
        "-chardev modem,id=m,model=att-paradyne-3740 "
        "-device ns16550a,index=1,chardev=m");
    static const char reply[] = "\r\nOK\r\n";
    static const char probe[] = "AT\r";

    qtest_outb(qts, 0x2fb, 0x83);
    qtest_outb(qts, 0x2f8, 12);
    qtest_outb(qts, 0x2f9, 0);
    qtest_outb(qts, 0x2fb, 3);
    qtest_outb(qts, 0x2fc, 0x0b);
    modem_command(qts, "AT\r", "AT\r\r\nOK\r\n");
    modem_command(qts, "AT\r", "AT\r\r\nOK\r\n");
    modem_command(qts, "ATH\r", "OK");
    modem_command(qts, "AT\r", "OK");
    modem_command(qts, "ATEQV1\r", "OK");

    for (unsigned trigger = 0; trigger < 4; trigger++) {
        qtest_outb(qts, 0x2fa, 0x07 | (trigger << 6));
        for (unsigned i = 0; i < sizeof(probe) - 1; i++) {
            qtest_outb(qts, 0x2f8, probe[i]);
        }
        qtest_outb(qts, 0x2fc, 0x1b);
        for (unsigned i = 0; i < sizeof(reply) - 1; i++) {
            g_assert_cmphex(qtest_inb(qts, 0x2fd) & 0x03, ==, 1);
            g_assert_cmphex(qtest_inb(qts, 0x2f8), ==, (uint8_t)reply[i]);
        }
        g_assert_cmphex(qtest_inb(qts, 0x2fd) & 1, ==, 0);
        qtest_outb(qts, 0x2fc, 0x0b);
    }

    /* With a long reply, the remaining bytes must stay in the backend
     * while loopback is active, then resume as soon as it ends. */
    static const char ident[] = "ATI3\r";
    GString *response = g_string_new(NULL);

    for (unsigned i = 0; i < sizeof(ident) - 1; i++) {
        qtest_outb(qts, 0x2f8, ident[i]);
    }
    qtest_outb(qts, 0x2fc, 0x1b);
    for (unsigned i = 0; i < 16; i++) {
        g_assert_cmphex(qtest_inb(qts, 0x2fd) & 0x03, ==, 1);
        g_string_append_c(response, qtest_inb(qts, 0x2f8));
    }
    g_assert_cmphex(qtest_inb(qts, 0x2fd) & 1, ==, 0);
    qtest_outb(qts, 0x2f8, 0x5a);
    g_assert_cmphex(qtest_inb(qts, 0x2f8), ==, 0x5a);
    qtest_outb(qts, 0x2fc, 0x0b);
    while (qtest_inb(qts, 0x2fd) & 1) {
        g_assert_cmpuint(response->len, <, 256);
        g_string_append_c(response, qtest_inb(qts, 0x2f8));
    }
    g_assert_cmpstr(response->str, ==,
                    "\r\nAT&T DataPort Express 3740 V.34 V.FC "
                    "(QEMU emulation)\r\n\r\nOK\r\n");
    /*
     * Clearing or switching the receive FIFO discards bytes already in
     * the UART, not the remainder of the modem's pending reply.
     */
    static const char full_reply[] =
        "\r\nAT&T DataPort Express 3740 V.34 V.FC "
        "(QEMU emulation)\r\n\r\nOK\r\n";
    static const struct {
        uint8_t initial_fcr;
        uint8_t next_fcr;
        unsigned discarded;
    } cases[] = {
        { 0x07, 0x03, 16 },
        { 0x07, 0x00, 16 },
        { 0x00, 0x01, 1 },
    };

    for (size_t n = 0; n < ARRAY_SIZE(cases); n++) {
        qtest_outb(qts, 0x2fa, cases[n].initial_fcr);
        for (unsigned i = 0; i < sizeof(ident) - 1; i++) {
            qtest_outb(qts, 0x2f8, ident[i]);
        }
        g_assert_cmphex(qtest_inb(qts, 0x2fd) & 0x03, ==, 1);
        qtest_outb(qts, 0x2fa, cases[n].next_fcr);
        g_string_truncate(response, 0);
        while (qtest_inb(qts, 0x2fd) & 1) {
            g_assert_cmpuint(response->len, <, sizeof(full_reply));
            g_string_append_c(response, qtest_inb(qts, 0x2f8));
        }
        g_assert_cmpstr(response->str, ==, full_reply + cases[n].discarded);
    }

    g_string_free(response, true);
    qtest_quit(qts);
}

static void test_i440fx_dataport_3740_rs232(gconstpointer opaque)
{
    bool integrated = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(integrated ?
        "-M pc -nodefaults -serial none "
        "-device att-paradyne-3740,index=1" :
        "-M pc -nodefaults -serial none "
        "-chardev modem,id=m,model=att-paradyne-3740 "
        "-device ns16550a,index=1,chardev=m");

    g_assert_cmphex(qtest_inb(qts, 0x2fb), ==, 0);
    qtest_outb(qts, 0x2fb, 3);
    qtest_outb(qts, 0x2fc, 0x0b);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x30);
    qtest_outb(qts, 0x2f9, 8); /* Modem-status interrupts only. */
    qtest_outb(qts, 0x2fc, 0x10);
    g_assert_cmphex(qtest_inb(qts, 0x2fa) & 0x0f, ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x2fe), ==, 0x03);
    g_assert_cmphex(qtest_inb(qts, 0x2fa) & 0x0f, ==, 1);
    qtest_outb(qts, 0x2fc, 0x1f);
    g_assert_cmphex(qtest_inb(qts, 0x2fe), ==, 0xfb);
    /* RI falling then rising before MSR is read must retain TERI. */
    qtest_outb(qts, 0x2fc, 0x1b);
    qtest_outb(qts, 0x2fc, 0x1f);
    qtest_outb(qts, 0x2fc, 0x17);
    g_assert_cmphex(qtest_inb(qts, 0x2fe), ==, 0x7c);
    g_assert_cmphex(qtest_inb(qts, 0x2fe), ==, 0x70);
    qtest_outb(qts, 0x2f9, 0);

    for (unsigned fifo = 0; fifo <= 1; fifo++) {
        qtest_outb(qts, 0x2fa, fifo ? 7 : 0);
        for (unsigned width = 5; width <= 8; width++) {
            qtest_outb(qts, 0x2fb, width - 5);
            qtest_outb(qts, 0x2f8, 0xff);
            g_assert_cmphex(qtest_inb(qts, 0x2fd) & 3, ==, 1);
            g_assert_cmphex(qtest_inb(qts, 0x2f8), ==, (1U << width) - 1);
        }
    }
    qtest_outb(qts, 0x2fa, 0);
    qtest_outb(qts, 0x2fc, 0x0b);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x30);

    /* At 7N1 the high bits of writes never reach the modem. */
    qtest_outb(qts, 0x2fb, 0x82);
    qtest_outb(qts, 0x2f8, 96);
    qtest_outb(qts, 0x2f9, 0);
    qtest_outb(qts, 0x2fb, 2);
    modem_command(qts, "\xc1\xd4\x8d", "AT\r\r\nOK\r\n");
    qtest_outb(qts, 0x2fb, 0x83);
    qtest_outb(qts, 0x2f8, 1);
    qtest_outb(qts, 0x2f9, 0);
    qtest_outb(qts, 0x2fb, 3);
    modem_command(qts, "ATE0Q0V1\r", "OK");
    modem_command(qts, "ATI0\r", "28800");

    /* BREAK forces spacing while THRE/TEMT still indicate an empty TX. */
    for (unsigned fifo = 0; fifo <= 1; fifo++) {
        qtest_outb(qts, 0x2fa, fifo ? 7 : 0);
        qtest_outb(qts, 0x2fb, 0x43);
        qtest_outb(qts, 0x2f8, 'A');
        qtest_outb(qts, 0x2f8, 'T');
        qtest_outb(qts, 0x2f8, '\r');
        g_assert_cmphex(qtest_inb(qts, 0x2fd) & 0x61, ==, 0x60);

        /* Rewriting LCR must not release BREAK. */
        qtest_outb(qts, 0x2fb, 0x43);
        qtest_outb(qts, 0x2f8, 'A');
        g_assert_cmphex(qtest_inb(qts, 0x2fd) & 0x61, ==, 0x60);
        qtest_outb(qts, 0x2fb, 3);
        modem_command(qts, "AT\r", "OK");
    }
    qtest_outb(qts, 0x2fb, 0x43);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x2fb) & 0x40, ==, 0);
    qtest_outb(qts, 0x2fb, 3);
    modem_command(qts, "AT\r", "OK");
    qtest_quit(qts);
}

static void test_i440fx_dataport_3740_scan(gconstpointer opaque)
{
    bool integrated = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(integrated ?
        "-M pc -nodefaults -serial none "
        "-device att-paradyne-3740,index=1,acpi-legacy-irq=on" :
        "-M pc -nodefaults -serial none "
        "-chardev modem,id=m,model=att-paradyne-3740 "
        "-device ns16550a,index=1,chardev=m,acpi-legacy-irq=on");

    /* Exercise the serial enumeration framing and DTR/RTS transitions. */
    qtest_outb(qts, 0x2fb, 0x82); /* DLAB, 7N1 */
    qtest_outb(qts, 0x2f8, 96);   /* 1200 baud */
    qtest_outb(qts, 0x2f9, 0);
    qtest_outb(qts, 0x2fb, 2);
    qtest_outb(qts, 0x2fc, 8);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x20);
    qtest_clock_step(qts, 200000000);
    qtest_outb(qts, 0x2fc, 9);
    qtest_clock_step(qts, 200000000);
    qtest_outb(qts, 0x2fc, 0x0b);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x30);

    /* A legacy AT probe must still work after enumeration framing. */
    qtest_outb(qts, 0x2fb, 0x83);
    qtest_outb(qts, 0x2f8, 12);   /* 9600 baud */
    qtest_outb(qts, 0x2f9, 0);
    qtest_outb(qts, 0x2fb, 3);
    modem_command(qts, "ATE0Q0V1\r", "OK");
    /* No extra clock step should be needed to drain identification replies. */
    for (unsigned i = 0; i <= 10; i++) {
        g_autofree char *command = g_strdup_printf("ATI%u\r", i);
        const char *expected = i == 0 ? "28800" :
                               i == 3 ? "3740 V.34 V.FC" : "ERROR";

        modem_command(qts, command, expected);
    }
    modem_command(qts, "AT%V\r", "QEMU DataPort Express 3740 profile");
    modem_command(qts, "AT+FCLASS=?\r", "0,1,2");
    modem_command(qts, "AT+FCLASS=1\r", "OK");
    modem_command(qts, "AT+FTM=?\r", "145,146");
    modem_command(qts, "AT+FCLASS=2\r", "OK");
    modem_command(qts, "AT+FMDL?\r", "DataPort Express 3740");
    modem_command(qts, "AT+FDCC?\r", "0,5,0,2,0,0,0,0");
    modem_command(qts, "AT+FCLASS=0\r", "OK");

    /* Actual AOL 4.0 setup observed by the user, CR terminated. */
    modem_command(qts, "AT&F&D0X4\r", "\r\nOK\r\n");
    modem_command(qts, "AT\r", "AT\r\r\nOK\r\n");
    modem_command(qts, "ATE0Q0V1\r", "OK");
    modem_command(qts, "AT%A20\r", "OK");
    modem_command(qts, "AT%A128\r", "ERROR");
    modem_command(qts, "AT%A0\r", "OK");
    modem_command(qts, "ATI0\r", "28800");

    /* UART reset must drop DTR even on a separately attached backend. */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x2fc) & 3, ==, 0);
    g_assert_cmphex(qtest_inb(qts, 0x2fe) & 0xf0, ==, 0x20);
    qtest_quit(qts);
}

static void test_i440fx_cmos_mouse(gconstpointer opaque)
{
    bool enabled = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(enabled ?
        "-M pc,i8042=on,vmport=off -nodefaults" :
        "-M pc,i8042=off,vmport=off -nodefaults");

    qtest_outb(qts, 0x70, 0x14);
    g_assert_cmphex(qtest_inb(qts, 0x71) & 0x04, ==, enabled ? 0x04 : 0);
    qtest_quit(qts);
}

static void test_i440fx_hpet_intcap(void)
{
    QTestState *qts = qtest_init("-M pc,hpet=on -nodefaults "
                                "-global hpet.hpet-intcap=0x10000");

    /* Timer 0 configuration, upper dword: interrupt routing capability. */
    g_assert_cmphex(qtest_readl(qts, 0xfed00104), ==, 0x10000);
    qtest_quit(qts);
}

static void test_pc_pmc_header(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readw(dev, PCI_VENDOR_ID), ==, 0x8086);
    g_assert_cmphex(qpci_config_readw(dev, PCI_DEVICE_ID), ==, 0x1237);
    g_assert_cmphex(qpci_config_readw(dev, PCI_COMMAND), ==, 6);
    g_assert_cmphex(qpci_config_readw(dev, PCI_STATUS), ==, 0x0280);

    qpci_config_writew(dev, PCI_COMMAND, 0xffff);
    g_assert_cmphex(qpci_config_readw(dev, PCI_COMMAND), ==, 0x0146);
    qpci_config_writew(dev, PCI_STATUS, 0xffff);
    g_assert_cmphex(qpci_config_readw(dev, PCI_STATUS), ==, 0x0280);
    qpci_config_writew(dev, PCI_COMMAND, 0);
    g_assert_cmphex(qpci_config_readw(dev, PCI_COMMAND), ==, 6);
    qpci_config_writew(dev, PCI_COMMAND, 0x0140);
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readw(dev, PCI_COMMAND), ==, 6);
    g_assert_cmphex(qpci_config_readw(dev, PCI_STATUS), ==, 0x0280);
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_confadd(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none");

    /* Reserved bits cannot select a byte or affect address readback. */
    qtest_outl(qts, 0xcf8, 0xff000003U);
    g_assert_cmphex(qtest_inl(qts, 0xcf8), ==, 0x80000000U);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x12378086U);
    g_assert_cmphex(qtest_inw(qts, 0xcfc), ==, 0x8086);
    g_assert_cmphex(qtest_inw(qts, 0xcfe), ==, 0x1237);
    g_assert_cmphex(qtest_inb(qts, 0xcfd), ==, 0x80);

    /* A byte write must use the CONFDATA lane, not reserved CONFADD bits. */
    qtest_outl(qts, 0xcf8, 0x8000005bU);
    qtest_outb(qts, 0xcfd, 0x30);
    g_assert_cmphex(qtest_inb(qts, 0xcfd), ==, 0x30);
    g_assert_cmphex(qtest_inb(qts, 0xcff), ==, 0);

    /* Disabled configuration cycles cannot modify the selected device. */
    qtest_outl(qts, 0xcf8, 0x7f00005bU);
    g_assert_cmphex(qtest_inl(qts, 0xcf8), ==, 0x58);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, UINT32_MAX);
    qtest_outb(qts, 0xcfd, 0);
    qtest_outl(qts, 0xcf8, 0x80000058U);
    g_assert_cmphex(qtest_inb(qts, 0xcfd), ==, 0x30);

    /* A system reset clears the latch and restores the PAM registers. */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inl(qts, 0xcf8), ==, 0);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, UINT32_MAX);
    qtest_outl(qts, 0xcf8, 0x80000058U);
    g_assert_cmphex(qtest_inb(qts, 0xcfd), ==, 0);

    qtest_quit(qts);
}

static void test_pc_libqos_config_lanes(gconstpointer opaque)
{
    const char *machine = opaque;
    QTestState *qts = qtest_initf("-M %s -nodefaults -vga none", machine);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *host = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QPCIDevice *ide = qpci_device_find(bus, QPCI_DEVFN(1, 1));
    const uint8_t id[] = { 0x86, 0x80, 0x10, 0x70 };

    g_assert_nonnull(host);
    g_assert_nonnull(ide);
    g_assert_cmphex(qpci_config_readl(ide, PCI_VENDOR_ID), ==, 0x70108086);
    g_assert_cmphex(qpci_config_readw(ide, PCI_VENDOR_ID), ==, 0x8086);
    g_assert_cmphex(qpci_config_readw(ide, PCI_DEVICE_ID), ==, 0x7010);
    for (unsigned i = 0; i < ARRAY_SIZE(id); i++) {
        g_assert_cmphex(qpci_config_readb(ide, PCI_VENDOR_ID + i), ==, id[i]);
    }

    /* Independently inspect the dword via raw CAM after subword writes. */
    qtest_outl(qts, 0xcf8, 0x80000058);
    uint32_t old = qtest_inl(qts, 0xcfc);
    qpci_config_writeb(host, 0x59, 0x30);
    qpci_config_writew(host, 0x5a, 0x3130);
    qtest_outl(qts, 0xcf8, 0x80000058);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==,
                    (old & 0xff) | 0x31303000);
    g_assert_cmphex(qpci_config_readb(host, 0x59), ==, 0x30);
    g_assert_cmphex(qpci_config_readw(host, 0x5a), ==, 0x3130);

    g_free(ide);
    g_free(host);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_pam_write_only(void)
{
    QTestState *qts = qtest_init("-M pc -m 64M -nodefaults -vga none");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));

    g_assert_nonnull(dev);
    for (unsigned i = 1; i <= 13; i++) {
        uint32_t start = i == 1 ? 0xf0000 : 0xc0000 + (i - 2) * 0x4000;
        uint32_t size = i == 1 ? 0x10000 : 0x4000;
        uint32_t original = qtest_readl(qts, start);
        uint8_t last = qtest_readb(qts, start + size - 1);
        uint32_t shadow = original ^ UINT32_MAX;

        pam_set(dev, i, PAM_WE);
        qtest_writel(qts, start, shadow);
        qtest_writeb(qts, start + size - 1, last ^ 0xff);
        /* The original ROM must remain readable throughout the copy. */
        g_assert_cmphex(qtest_readl(qts, start), ==, original);
        g_assert_cmphex(qtest_readb(qts, start + size - 1), ==, last);

        pam_set(dev, i, PAM_RE | PAM_WE);
        g_assert_cmphex(qtest_readl(qts, start), ==, shadow);
        g_assert_cmphex(qtest_readb(qts, start + size - 1), ==, last ^ 0xff);
        pam_set(dev, i, PAM_RE);
        g_assert_cmphex(qtest_readl(qts, start), ==, shadow);
        pam_set(dev, i, 0);
        g_assert_cmphex(qtest_readl(qts, start), ==, original);
    }

    /* Reset from the write-only state restores ROM forwarding. */
    uint32_t original = qtest_readl(qts, 0xf0000);
    pam_set(dev, 1, PAM_WE);
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(dev, 0x59), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0xf0000), ==, original);

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

/*
 * The native FX model exposes only implemented PAM attribute bits.
 * Verify both nibble independence and byte/word/dword config writes;
 * the older compatibility policy intentionally retains reserved storage.
 */
static void test_pc_pam_reserved(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf(
        "-M pc -nodefaults -vga none "
        "-global i440FX.strict-reserved-config=%s",
        strict ? "on" : "off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));

    g_assert_nonnull(dev);
    for (unsigned reg = 0x59; reg <= 0x5f; reg++) {
        uint8_t mask = strict ? (reg == 0x59 ? 0x30 : 0x33) : 0xff;

        g_assert_cmphex(qpci_config_readb(dev, reg), ==, 0);
        for (unsigned bit = 0; bit < 8; bit++) {
            uint8_t value = 1u << bit;

            qpci_config_writeb(dev, reg, value);
            g_assert_cmphex(qpci_config_readb(dev, reg), ==, value & mask);
        }
        qpci_config_writeb(dev, reg, 0xff);
        g_assert_cmphex(qpci_config_readb(dev, reg), ==, mask);
        qpci_config_writeb(dev, reg, 0);
    }

    /* Distinct fields across adjacent registers, including reserved bits. */
    qpci_config_writew(dev, 0x5a, 0xdea7);
    g_assert_cmphex(qpci_config_readw(dev, 0x5a), ==,
                    strict ? (0xdea7 & 0x3333) : 0xdea7);
    qpci_config_writel(dev, 0x5c, 0x8fc5a7de);
    g_assert_cmphex(qpci_config_readl(dev, 0x5c), ==,
                    strict ? (0x8fc5a7de & 0x33333333) : 0x8fc5a7de);

    /* Independently select the two 16 KiB windows in PAM3. */
    qpci_config_writeb(dev, 0x5c, 0x33);
    qtest_writel(qts, 0xd0000, 0x11223344);
    qtest_writel(qts, 0xd4000, 0x55667788);
    pam_set(dev, 6, PAM_RE);
    g_assert_cmphex(qpci_config_readb(dev, 0x5c), ==, 0x31);
    g_assert_cmphex(qtest_readl(qts, 0xd0000), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, 0xd4000), ==, 0x55667788);
    pam_set(dev, 7, PAM_RE);
    g_assert_cmphex(qpci_config_readb(dev, 0x5c), ==, 0x11);

    qtest_system_reset(qts);
    for (unsigned reg = 0x59; reg <= 0x5f; reg++) {
        g_assert_cmphex(qpci_config_readb(dev, reg), ==, 0);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_pam_endian(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults "
                                "-global i440FX.strict-pam-read-routing=on");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *host = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    const uint32_t addr = 0xf0101;
    uint8_t rom[15], actual[15];
    static const uint8_t expected[] = {
        0xa5, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12,
        0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
    };

    g_assert_nonnull(host);
    qtest_memread(qts, addr, rom, sizeof(rom));
    pam_set(host, 1, PAM_WE);
    qtest_writeb(qts, addr, 0xa5);
    qtest_writew(qts, addr + 1, 0x1234);
    qtest_writel(qts, addr + 3, 0x12345678);
    qtest_writeq(qts, addr + 7, UINT64_C(0x0123456789abcdef));
    qtest_memread(qts, addr, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), rom, sizeof(rom));

    pam_set(host, 1, PAM_RE | PAM_WE);
    qtest_memread(qts, addr, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));

    pam_set(host, 1, PAM_RE);
    g_assert_cmphex(qtest_readb(qts, addr), ==, 0xa5);
    g_assert_cmphex(qtest_readw(qts, addr + 1), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, addr + 3), ==, 0x12345678);
    g_assert_cmphex(qtest_readq(qts, addr + 7), ==,
                    UINT64_C(0x0123456789abcdef));
    /* A genuinely unaligned dword crosses two earlier write widths. */
    g_assert_cmphex(qtest_readl(qts, addr + 2), ==, 0x34567812);
    pam_set(host, 1, 0);
    qtest_memread(qts, addr, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), rom, sizeof(rom));

    g_free(host);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_shadow_reset(void)
{
    QTestState *qts = qtest_init("-M pc -m 64M -nodefaults -vga none");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    const uint32_t addresses[] = { 0xc0000, 0xe0000, 0xffff0 };
    uint8_t original[ARRAY_SIZE(addresses)];
    uint8_t reset_vector = qtest_readb(qts, 0xfffffff0ULL);
    uint8_t vga_original = qtest_readb(qts, 0xa0000);

    g_assert_nonnull(dev);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        original[i] = qtest_readb(qts, addresses[i]);
    }

    for (unsigned pass = 0; pass < 8; pass++) {
        qpci_config_writeb(dev, 0x59, 0x30);
        for (unsigned reg = 0x5a; reg <= 0x5f; reg++) {
            qpci_config_writeb(dev, reg, 0x33);
        }
        for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
            qtest_writeb(qts, addresses[i], original[i] ^ 0xff);
            g_assert_cmphex(qtest_readb(qts, addresses[i]), ==,
                            original[i] ^ 0xff);
        }

        /* Expose SMRAM in the VGA address range before resetting. */
        qpci_config_writeb(dev, 0x72, 0x4a);
        qtest_writeb(qts, 0xa0000, vga_original ^ 0xff);
        g_assert_cmphex(qtest_readb(qts, 0xa0000), ==, vga_original ^ 0xff);

        /* Exercise each reboot route twice with dirty chipset state. */
        switch (pass % 4) {
        case 0:
            qtest_system_reset(qts);
            break;
        case 1:
            qtest_outb(qts, 0xcf9, 0x02);
            qtest_outb(qts, 0xcf9, 0x06);
            qtest_qmp_eventwait(qts, "RESET");
            break;
        case 2:
            qtest_outb(qts, 0x92, qtest_inb(qts, 0x92) | 1);
            qtest_qmp_eventwait(qts, "RESET");
            g_assert_cmphex(qtest_inb(qts, 0x92) & 1, ==, 0);
            break;
        case 3:
            qtest_outb(qts, 0x64, 0xfe);
            qtest_qmp_eventwait(qts, "RESET");
            break;
        }
        g_assert_cmphex(qtest_readb(qts, 0xfffffff0ULL), ==, reset_vector);
        for (unsigned reg = 0x59; reg <= 0x5f; reg++) {
            g_assert_cmphex(qpci_config_readb(dev, reg), ==, 0);
        }
        g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x02);
        for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
            g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, original[i]);
        }
        g_assert_cmphex(qtest_readb(qts, 0xa0000), ==, vga_original);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_smram_control(void)
{
    QTestState *qts = qtest_init("-M pc -m 64M -nodefaults -vga none");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    const uint32_t addresses[] = { 0xa0000, 0xaffff, 0xb0000, 0xbffff };
    uint8_t hidden[ARRAY_SIZE(addresses)];

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x02);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        hidden[i] = qtest_readb(qts, addresses[i]);
    }

    /* SeaBIOS opens the window before installing its SMM entry. */
    qpci_config_writeb(dev, 0x72, 0x4a);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        qtest_writeb(qts, addresses[i], hidden[i] ^ 0xff);
        g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, hidden[i] ^ 0xff);
    }

    /* D_OPEN without G_SMRAME must not expose SMRAM. */
    qpci_config_writeb(dev, 0x72, 0x42);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, hidden[i]);
    }

    /* Reserved fields read back the defined A/B-segment selection. */
    qpci_config_writeb(dev, 0x72, 0xcf);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x4a);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, hidden[i] ^ 0xff);
    }

    /* Closing the window must preserve its contents. */
    qpci_config_writeb(dev, 0x72, 0x0a);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, hidden[i]);
    }
    qpci_config_writeb(dev, 0x72, 0x4a);
    g_assert_cmphex(qtest_readb(qts, addresses[0]), ==, hidden[0] ^ 0xff);

    /* Lock clears D_OPEN, including a word write covering offset 72h. */
    qpci_config_writew(dev, 0x72, 0x005a);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x1a);
    qpci_config_writeb(dev, 0x72, 0x4a);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x1a);
    qpci_config_writeb(dev, 0x72, 0x02);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x12);
    qpci_config_writeb(dev, 0x72, 0x4a);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x1a);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, hidden[i]);
    }

    /* The PC machine's chipset reset releases the lock. */
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x02);
    qpci_config_writeb(dev, 0x72, 0x4a);
    g_assert_cmphex(qpci_config_readb(dev, 0x72), ==, 0x4a);
    for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
        qtest_writeb(qts, addresses[i], 0x31 + i);
        g_assert_cmphex(qtest_readb(qts, addresses[i]), ==, 0x31 + i);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_dram_config(gconstpointer opaque)
{
    unsigned ram = GPOINTER_TO_UINT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults -m %uM", ram);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    unsigned first = MIN(ram, 128) / 8;
    uint16_t drt = ram > 128 ? 0xfff0 : 0xfffc;

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, 1);
    g_assert_cmphex(qpci_config_readb(dev, 0x58), ==, 0x10);
    g_assert_cmphex((qpci_config_readb(dev, 0x55) |
                     (qpci_config_readb(dev, 0x56) << 8)), ==, drt);
    g_assert_cmphex(qpci_config_readb(dev, 0x60), ==, first);
    for (unsigned i = 1; i < 8; i++) {
        g_assert_cmphex(qpci_config_readb(dev, 0x60 + i), ==, ram / 8);
        qpci_config_writeb(dev, 0x60 + i, 0);
        g_assert_cmphex(qpci_config_readb(dev, 0x60 + i), ==, ram / 8);
    }

    /* Independent FPM, EDO, BEDO and empty row encodings. */
    qpci_config_writeb(dev, 0x55, 0xe4);
    qpci_config_writeb(dev, 0x56, 0x1b);
    g_assert_cmphex(qpci_config_readb(dev, 0x55), ==, 0xe4);
    g_assert_cmphex(qpci_config_readb(dev, 0x56), ==, 0x1b);
    qpci_config_writeb(dev, 0x57, 0xff);
    g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, 0x77);
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, 1);
    g_assert_cmphex((qpci_config_readb(dev, 0x55) |
                     (qpci_config_readb(dev, 0x56) << 8)), ==, drt);
    g_assert_cmphex(qpci_config_readb(dev, 0x67), ==, ram / 8);

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_dram_types(gconstpointer opaque)
{
    unsigned types = GPOINTER_TO_UINT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 264M "
                                 "-global i440FX.dram-row-types=%u", types);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));

    g_assert_nonnull(dev);
    for (unsigned pass = 0; pass < 2; pass++) {
        g_assert_cmphex(qpci_config_readb(dev, 0x55) |
                        (qpci_config_readb(dev, 0x56) << 8), ==,
                        0xffc0 | types);
        g_assert_cmphex(qpci_config_readb(dev, 0x60), ==, 16);
        g_assert_cmphex(qpci_config_readb(dev, 0x61), ==, 32);
        for (unsigned i = 2; i < 8; i++) {
            g_assert_cmphex(qpci_config_readb(dev, 0x60 + i), ==, 33);
        }
        /* Guest programming must not overwrite installed row types. */
        qpci_config_writeb(dev, 0x55, 0);
        qpci_config_writeb(dev, 0x56, 0);
        qtest_system_reset(qts);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_dram_types_invalid(gconstpointer opaque)
{
    unsigned types = GPOINTER_TO_UINT(opaque);

    if (g_test_subprocess()) {
        QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                     "-global i440FX.dram-row-types=%u",
                                     types);
        qtest_quit(qts);
        return;
    }

    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*i440FX: invalid DRAM row types*");
}

static void test_i440fx_dram_chip(gconstpointer opaque)
{
    const char *chip = opaque;
    bool edo = !strcmp(chip, "mt4c4m4e8") || !strcmp(chip, "mt4c4m4e9");
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 64M "
                                 "-global i440FX.dram-chip=%s", chip);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));

    g_assert_nonnull(dev);
    for (unsigned pass = 0; pass < 2; pass++) {
        /* Sixteen x4 chips make a 32 MiB row, not a 64 MiB row. */
        g_assert_cmphex(qpci_config_readb(dev, 0x60), ==, 4);
        for (unsigned i = 1; i < 8; i++) {
            g_assert_cmphex(qpci_config_readb(dev, 0x60 + i), ==, 8);
        }
        g_assert_cmphex(qpci_config_readb(dev, 0x55) |
                        (qpci_config_readb(dev, 0x56) << 8), ==,
                        edo ? 0xfff5 : 0xfff0);
        qpci_config_writeb(dev, 0x55, 0);
        qtest_system_reset(qts);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_dram_chip_invalid(gconstpointer opaque)
{
    const char *args = opaque;

    if (g_test_subprocess()) {
        QTestState *qts = qtest_initf("-M pc -nodefaults %s", args);
        qtest_quit(qts);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*i440FX: invalid DRAM chip profile*");
}

static void test_i440fx_dramc(gconstpointer opaque)
{
    bool fast_bus = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults -m 32M "
                                 "-global i440FX.host-bus-66mhz=%s",
                                 fast_bus ? "on" : "off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    unsigned hfs = fast_bus ? 2 : 1;

    g_assert_nonnull(dev);
    /* PC8 selects the two upper RAS pins; A7# selects IOQD=1.
     * Neither strap nor the HFS strap is software writable. */
    g_assert_cmphex(qpci_config_readw(dev, 0x50) & 0x7f8f, ==,
                    ((0x40 | hfs) << 8) | 4);
    qpci_config_writew(dev, 0x50, 0);
    g_assert_cmphex(qpci_config_readw(dev, 0x50), ==,
                    ((0x40 | hfs) << 8) | 4);
    qpci_config_writew(dev, 0x50, 0xffff);
    g_assert_cmphex(qpci_config_readw(dev, 0x50), ==,
                    ((0xc0 | hfs) << 8) | 0x74);
    qpci_config_writeb(dev, 0x50, 0);
    qpci_config_writeb(dev, 0x51, 0);
    g_assert_cmphex(qpci_config_readw(dev, 0x50), ==,
                    ((0x40 | hfs) << 8) | 4);

    /* Exercise every rate and control combination, including reserved
     * encodings whose readback is retained but whose timing is undefined. */
    for (unsigned value = 0; value < 256; value++) {
        qpci_config_writeb(dev, 0x57, value);
        g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, value & 0x77);
    }
    /* An aligned word includes DRT high byte and DRAMC. */
    qpci_config_writew(dev, 0x56, 0x4100);
    g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, 0x41);
    g_assert_cmphex(qpci_config_readb(dev, 0x56), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, 1);
    g_assert_cmphex(qpci_config_readw(dev, 0x50) & 0x7f8f, ==,
                    ((0x40 | hfs) << 8) | 4);
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_dram_compat(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults -m 32M "
                                "-global i440FX.strict-dram-config=off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readb(dev, 0x57), ==, 4);
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void assert_cpu_a20(QTestState *qts, bool enabled)
{
    g_autofree char *regs = qtest_hmp(qts, "info registers");

    g_assert_nonnull(strstr(regs, enabled ? "A20=1" : "A20=0"));
}

static void set_keyboard_a20(QTestState *qts, bool enabled)
{
    qtest_outb(qts, 0x64, 0xd1);
    qtest_outb(qts, 0x60, enabled ? 0x03 : 0x01);
}

static void test_pc_a20_wiring(gconstpointer opaque)
{
    bool combined = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M %s -nodefaults -smp 1",
                                 combined ? "pc" : "generic-pc");

    set_keyboard_a20(qts, false);
    qtest_outb(qts, 0x92, 0);
    assert_cpu_a20(qts, false);
    set_keyboard_a20(qts, true);
    qtest_outb(qts, 0x92, 0);
    assert_cpu_a20(qts, combined);
    qtest_outb(qts, 0x92, 2);
    set_keyboard_a20(qts, false);
    assert_cpu_a20(qts, combined);
    qtest_outb(qts, 0x92, 0);
    assert_cpu_a20(qts, false);

    /* Both enabled, then disable only the fast source. */
    qtest_outb(qts, 0x92, 2);
    set_keyboard_a20(qts, true);
    assert_cpu_a20(qts, true);
    qtest_outb(qts, 0x92, 0);
    assert_cpu_a20(qts, combined);

    if (combined) {
        set_keyboard_a20(qts, false);
        for (unsigned i = 0; i < 16; i++) {
            qtest_outb(qts, 0x92, 2);
            assert_cpu_a20(qts, true);
            qtest_outb(qts, 0x92, 0);
            assert_cpu_a20(qts, false);
        }
        qtest_system_reset(qts);
        assert_cpu_a20(qts, true);
        /* The reset keyboard output is high even without a GPIO event. */
        qtest_outb(qts, 0x92, 0);
        assert_cpu_a20(qts, true);
        set_keyboard_a20(qts, false);
        assert_cpu_a20(qts, false);
    }
    qtest_quit(qts);
}

static char *find_nmi_port61(QTestState *qts)
{
    QDict *reply = qtest_qmp(qts,
        "{'execute':'qom-list','arguments':{'path':'/machine/unattached'}}");
    QList *children = qdict_get_qlist(reply, "return");
    const QListEntry *entry;
    char *path = NULL;

    g_assert_nonnull(children);
    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));

        if (!strcmp(qdict_get_str(child, "type"), "child<isa-pcspk>")) {
            g_assert_null(path);
            path = g_strdup_printf("/machine/unattached/%s",
                                   qdict_get_str(child, "name"));
        }
    }
    qobject_unref(reply);
    g_assert_nonnull(path);
    return path;
}

static void test_pc_nmi_wiring(void)
{
    QTestState *qts = qtest_init("-M pc,hpet=off -nodefaults -smp 1");
    g_autofree char *path = find_nmi_port61(qts);

    qtest_irq_intercept_out_named(qts, path, "nmi");
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xcc, ==, 0);
    qtest_outb(qts, 0x70, 0x8e);
    qtest_set_irq_in(qts, path, "nmi-source", 0, 1);
    qtest_set_irq_in(qts, path, "nmi-source", 0, 0);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xc0, ==, 0x80);
    g_assert_false(qtest_get_irq(qts, 0));

    /* The CMOS index and NMI mask are independent. */
    qtest_outb(qts, 0x71, 0x5a);
    qtest_outb(qts, 0x70, 0x0e);
    g_assert_cmphex(qtest_inb(qts, 0x71), ==, 0x5a);
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_set_irq_in(qts, path, "nmi-source", 1, 1);
    qtest_set_irq_in(qts, path, "nmi-source", 1, 0);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xc0, ==, 0xc0);
    qtest_outb(qts, 0x61, 4);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xcc, ==, 0x44);
    g_assert_true(qtest_get_irq(qts, 0));

    /* Pending IOCHK# can be rearmed through the global mask. */
    qtest_outb(qts, 0x70, 0x80);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_outb(qts, 0x70, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_outb(qts, 0x61, 0x0c);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xcc, ==, 0x0c);
    g_assert_false(qtest_get_irq(qts, 0));

    /* Disabled sources and writes to status bits cannot latch errors. */
    qtest_set_irq_in(qts, path, "nmi-source", 0, 1);
    qtest_set_irq_in(qts, path, "nmi-source", 0, 0);
    qtest_outb(qts, 0x61, 0xcc);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xcc, ==, 0x0c);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_outb(qts, 0x61, 0);
    qtest_set_irq_in(qts, path, "nmi-source", 0, 1);
    qtest_set_irq_in(qts, path, "nmi-source", 0, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xcc, ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_set_irq_in(qts, path, "nmi-source", 1, 1);
    qtest_set_irq_in(qts, path, "nmi-source", 1, 0);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0xc0, ==, 0x40);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

static void inject_fx_error(QTestState *qts, const char *path,
                            const char *source, unsigned index)
{
    qtest_set_irq_in(qts, path, source, index, 1);
    qtest_set_irq_in(qts, path, source, index, 0);
}

static void test_pc_reset_control(gconstpointer opaque)
{
    bool strict = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults "
                                 "-global PIIX3.strict-reset-control=%s",
                                 strict ? "on" : "off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *host = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QPCIDevice *piix = qpci_device_find(bus, QPCI_DEVFN(1, 0));

    g_assert_nonnull(host);
    g_assert_nonnull(piix);
    g_assert_cmphex(qtest_inb(qts, 0xcf9), ==, 0);
    qpci_config_writeb(host, 0x57, 0x41);
    qpci_config_writeb(piix, 0x60, 0x0b);

    /* Selecting SRST alone must not reset anything. */
    qtest_outb(qts, 0xcf9, 0xfa);
    g_assert_cmphex(qtest_inb(qts, 0xcf9), ==, 2);
    g_assert_cmphex(qpci_config_readb(piix, 0x60), ==, 0x0b);

    /* CPU INIT must not assert PCIRST# or reset chipset registers. */
    qtest_outb(qts, 0xcf9, 0);
    qtest_outb(qts, 0xcf9, 4);
    if (!strict) {
        qtest_qmp_eventwait(qts, "RESET");
    }
    g_assert_cmphex(qtest_inb(qts, 0xcf9), ==, 0);
    g_assert_cmphex(qpci_config_readb(host, 0x57), ==, strict ? 0x41 : 1);
    g_assert_cmphex(qpci_config_readb(piix, 0x60), ==, strict ? 0x0b : 0x80);

    qpci_config_writeb(host, 0x57, 0x41);
    qpci_config_writeb(piix, 0x60, 0x0b);
    qtest_outb(qts, 0xcf9, 2);
    g_assert_cmphex(qtest_inb(qts, 0xcf9), ==, 2);
    qtest_outb(qts, 0xcf9, 6);
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_inb(qts, 0xcf9), ==, 0);
    g_assert_cmphex(qpci_config_readb(host, 0x57), ==, 1);
    g_assert_cmphex(qpci_config_readb(piix, 0x60), ==, 0x80);

    g_free(piix);
    g_free(host);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_serr(void)
{
    QTestState *qts = qtest_init("-M pc,hpet=off -nodefaults");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QDict *reply = qtest_qmp(qts,
        "{'execute':'qom-list','arguments':{'path':'/machine/unattached'}}");
    QList *children = qdict_get_qlist(reply, "return");
    const QListEntry *entry;
    g_autofree char *pmc = NULL;
    g_autofree char *dbx = NULL;
    g_autofree char *nmi = find_nmi_port61(qts);

    g_assert_nonnull(children);
    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));

        if (!strcmp(qdict_get_str(child, "type"), "child<i440FX>")) {
            g_assert_null(pmc);
            pmc = g_strdup_printf("/machine/unattached/%s",
                                  qdict_get_str(child, "name"));
        }
    }
    qobject_unref(reply);
    g_assert_nonnull(pmc);
    g_assert_nonnull(dev);
    dbx = g_strdup_printf("%s/dbx", pmc);
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                     "{'path':%s,'property':'type'}}", dbx);
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "i82442fx-dbx");
    qobject_unref(reply);
    qtest_irq_intercept_out_named(qts, nmi, "nmi");
    qtest_outb(qts, 0x70, 0x80);

    qpci_config_writeb(dev, 0x90, 0xff);
    g_assert_cmphex(qpci_config_readb(dev, 0x90), ==, 0x1b);
    qpci_config_writeb(dev, 0x91, 0xff);
    g_assert_cmphex(qpci_config_readb(dev, 0x91), ==, 0);

    /* Global SERRE is clear: latch row 2, but do not signal SERR#. */
    inject_fx_error(qts, dbx, "detected-error", 2);
    g_assert_cmphex(qpci_config_readb(dev, 0x91), ==, 0x05);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0x80, ==, 0);
    inject_fx_error(qts, pmc, "dbx-error", 3);
    g_assert_cmphex(qpci_config_readb(dev, 0x91), ==, 0x05);
    qpci_config_writeb(dev, 0x91, 1);

    /* Enable reporting and latch an uncorrectable error in row 3. */
    qpci_config_writew(dev, PCI_COMMAND, PCI_COMMAND_SERR);
    inject_fx_error(qts, dbx, "detected-error", 11);
    g_assert_cmphex(qpci_config_readb(dev, 0x91) & 0xf0, ==, 0x70);
    g_assert_cmphex(qpci_config_readw(dev, PCI_STATUS) &
                    PCI_STATUS_SIG_SYSTEM_ERROR, ==, PCI_STATUS_SIG_SYSTEM_ERROR);
    g_assert_cmphex(qtest_inb(qts, 0x61) & 0x80, ==, 0x80);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_outb(qts, 0x70, 0);
    g_assert_true(qtest_get_irq(qts, 0));

    /* Clear motherboard latch independently of northbridge status. */
    qtest_outb(qts, 0x61, 4);
    qtest_outb(qts, 0x61, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    inject_fx_error(qts, pmc, "dbx-error", 12);
    g_assert_cmphex(qpci_config_readb(dev, 0x91) & 0xf0, ==, 0x70);
    g_assert_false(qtest_get_irq(qts, 0));
    qpci_config_writeb(dev, 0x91, 0x10);
    inject_fx_error(qts, pmc, "dbx-error", 12);
    g_assert_cmphex(qpci_config_readb(dev, 0x91) & 0xf0, ==, 0x90);
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_outb(qts, 0x61, 4);
    qtest_outb(qts, 0x61, 0);
    qpci_config_writew(dev, PCI_STATUS, PCI_STATUS_SIG_SYSTEM_ERROR);
    qpci_config_writeb(dev, 0x90, 0);
    inject_fx_error(qts, pmc, "pci-error", 0);
    g_assert_cmphex(qpci_config_readw(dev, PCI_STATUS) &
                    PCI_STATUS_REC_TARGET_ABORT, ==, PCI_STATUS_REC_TARGET_ABORT);
    g_assert_false(qtest_get_irq(qts, 0));
    qpci_config_writeb(dev, 0x90, 0x10);
    inject_fx_error(qts, pmc, "pci-error", 0);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(dev, 0x90), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x91), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_dbx(gconstpointer opaque)
{
    bool enabled = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc-i440fx -nodefaults "
        "-global i440FX.strict-timing-config=%s", enabled ? "on" : "off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QDict *reply = qtest_qmp(qts,
        "{'execute':'qom-list','arguments':{'path':'/machine/unattached'}}");
    QList *children = qdict_get_qlist(reply, "return");
    const QListEntry *entry;
    g_autofree char *dbx = NULL;
    static const char *const properties[] = {
        "read-around-write-enable", "burst-write-combine-enable",
        "pci-dram-pipeline-enable", "cpu-pci-posting-enable",
        "delayed-timer-disable", "uswc-posting-enable",
        "ide-posting-enable", "delayed-transaction-enable",
    };

    g_assert_nonnull(children);
    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));

        if (!strcmp(qdict_get_str(child, "type"), "child<i440FX>")) {
            g_assert_null(dbx);
            dbx = g_strdup_printf("/machine/unattached/%s/dbx",
                                  qdict_get_str(child, "name"));
        }
    }
    qobject_unref(reply);
    g_assert_nonnull(dbx);
    g_assert_nonnull(dev);
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                     "{'path':%s,'property':'buffer-control'}}", dbx);
    if (!enabled) {
        g_assert_true(qdict_haskey(reply, "error"));
    } else {
        g_assert_cmphex(qdict_get_int(reply, "return"), ==, 0x80);
    }
    qobject_unref(reply);
    if (enabled) {
        for (unsigned int value = 0; value < 256; value++) {
            /* Word writes also exercise the adjacent DETURBO byte. */
            qpci_config_writew(dev, 0x52, (value << 8) | 0xa6);
            g_assert_cmphex(qpci_config_readw(dev, 0x52), ==,
                            (value << 8) | 0xa6);
            reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                             "{'path':%s,'property':'buffer-control'}}", dbx);
            g_assert_cmphex(qdict_get_int(reply, "return"), ==, value);
            qobject_unref(reply);
            for (unsigned int bit = 0; bit < 8; bit++) {
                reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                    "{'path':%s,'property':%s}}", dbx, properties[bit]);
                g_assert_cmpint(qdict_get_bool(reply, "return"), ==,
                                !!(value & (1U << bit)));
                qobject_unref(reply);
            }
        }
        qtest_system_reset(qts);
        reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                         "{'path':%s,'property':'buffer-control'}}", dbx);
        g_assert_cmphex(qdict_get_int(reply, "return"), ==, 0x80);
        qobject_unref(reply);
    }
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_i440fx_timing_config(void)
{
    QTestState *qts = qtest_init("-M pc-i440fx -nodefaults "
                                "-global i440FX.strict-timing-config=on");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QDict *reply = qtest_qmp(qts,
        "{'execute':'qom-get','arguments':"
        "{'path':'/machine/i440fx','property':'type'}}");

    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "i440FX-pcihost");
    qobject_unref(reply);
    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readl(dev, PCI_VENDOR_ID), ==, 0x12378086);
    g_assert_cmphex(qpci_config_readb(dev, PCI_LATENCY_TIMER), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x52), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x53), ==, 0x80);
    g_assert_cmphex(qpci_config_readb(dev, 0x54), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x58), ==, 0x10);
    g_assert_cmphex(qpci_config_readb(dev, 0x70), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x71), ==, 0x10);

    /* Intel 290549-001, sections 3.2.8 and 3.2.21. */
    qpci_config_writeb(dev, PCI_LATENCY_TIMER, 0x07);
    qpci_config_writeb(dev, 0x70, 0x07);
    g_assert_cmphex(qpci_config_readb(dev, PCI_LATENCY_TIMER), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x70), ==, 0);
    qpci_config_writeb(dev, PCI_LATENCY_TIMER, 0xff);
    qpci_config_writeb(dev, 0x70, 0xff);
    g_assert_cmphex(qpci_config_readb(dev, PCI_LATENCY_TIMER), ==, 0xf8);
    g_assert_cmphex(qpci_config_readb(dev, 0x70), ==, 0xf8);

    /* The adjacent DETURBO and DBX fields are independent. */
    qpci_config_writew(dev, 0x52, 0x55a6);
    g_assert_cmphex(qpci_config_readw(dev, 0x52), ==, 0x55a6);

    /* AXC bits 7 and 1 are writable; all other bits are reserved. */
    qpci_config_writeb(dev, 0x54, 0x7d);
    g_assert_cmphex(qpci_config_readb(dev, 0x54), ==, 0);
    qpci_config_writeb(dev, 0x54, 0xff);
    g_assert_cmphex(qpci_config_readb(dev, 0x54), ==, 0x82);
    qpci_config_writeb(dev, 0x54, 0x02);
    g_assert_cmphex(qpci_config_readb(dev, 0x54), ==, 0x02);
    qpci_config_writeb(dev, 0x54, 0x80);
    g_assert_cmphex(qpci_config_readb(dev, 0x54), ==, 0x80);
    g_assert_cmphex(qpci_config_readw(dev, 0x52), ==, 0x55a6);
    qpci_config_writeb(dev, 0x58, 0xff);
    qpci_config_writeb(dev, 0x71, 0xff);
    g_assert_cmphex(qpci_config_readb(dev, 0x53), ==, 0x55);
    g_assert_cmphex(qpci_config_readb(dev, 0x58), ==, 0x7f);
    g_assert_cmphex(qpci_config_readb(dev, 0x71), ==, 0x1f);

    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readb(dev, PCI_LATENCY_TIMER), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x52), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x53), ==, 0x80);
    g_assert_cmphex(qpci_config_readb(dev, 0x54), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x58), ==, 0x10);
    g_assert_cmphex(qpci_config_readb(dev, 0x70), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0x71), ==, 0x10);

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

typedef struct PCBridgeProfileTest {
    const char *args;
    bool strict;
} PCBridgeProfileTest;

static void test_pc_bridge_profile(gconstpointer opaque)
{
    const PCBridgeProfileTest *profile = opaque;
    QTestState *qts = qtest_initf("%s -nodefaults", profile->args);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *host = qpci_device_find(bus, QPCI_DEVFN(0, 0));
    QPCIDevice *isa = qpci_device_find(bus, QPCI_DEVFN(1, 0));
    g_autofree char *tree = qtest_hmp(qts, "info qtree");
    static const uint8_t offsets[] = {
        0x40, 0x4f, 0x69, 0x6f, 0x73, 0x8f, 0x92, 0x94, 0xff,
    };

    g_assert_nonnull(host);
    g_assert_nonnull(isa);
    g_assert_cmphex(qpci_config_readl(host, PCI_VENDOR_ID), ==, 0x12378086);
    g_assert_cmphex(qpci_config_readw(host, PCI_CLASS_DEVICE), ==, 0x0600);
    g_assert_cmphex(qpci_config_readl(isa, PCI_VENDOR_ID), ==, 0x70008086);
    g_assert_cmphex(qpci_config_readw(isa, PCI_CLASS_DEVICE), ==, 0x0601);
    g_assert_nonnull(strstr(tree, "dev: i440FX,"));
    g_assert_nonnull(strstr(tree, "dev: PIIX3,"));
    g_assert_null(strstr(tree, "dev: isabus-bridge,"));
    g_assert_cmphex(qpci_config_readb(host, 0x53), ==,
                    profile->strict ? 0x80 : 0);
    for (size_t i = 0; i < ARRAY_SIZE(offsets); i++) {
        qpci_config_writeb(host, offsets[i], 0xff);
        g_assert_cmphex(qpci_config_readb(host, offsets[i]), ==,
                        profile->strict ? 0 : 0xff);
    }

    /* Multi-byte configuration writes must obey the same masks. */
    qpci_config_writew(host, 0x4e, 0xffff);
    g_assert_cmphex(qpci_config_readw(host, 0x4e), ==,
                    profile->strict ? 0 : 0xffff);
    if (profile->strict) {
        qtest_system_reset(qts);
        for (size_t i = 0; i < ARRAY_SIZE(offsets); i++) {
            g_assert_cmphex(qpci_config_readb(host, offsets[i]), ==, 0);
        }
        g_assert_cmphex(qpci_config_readb(host, 0x53), ==, 0x80);
    }

    g_free(host);
    g_free(isa);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_smbus_option(gconstpointer opaque)
{
    bool enabled = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc,smbus=%s,acpi=on -nodefaults "
                                  "-global PIIX4_PM.strict-io-decode=on",
                                  enabled ? "on" : "off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(1, 3));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readl(dev, PCI_VENDOR_ID), ==, 0x71138086);

    for (unsigned pass = 0; pass < 2; pass++) {
        qpci_config_writel(dev, 0x90, 0x6010);
        qpci_config_writew(dev, PCI_COMMAND, PCI_COMMAND_IO);
        qpci_config_writeb(dev, 0xd2, 1);
        g_assert_cmphex(qpci_config_readb(dev, 0xd2) & 1, ==, enabled);
        qtest_outb(qts, 0x6013, 0x5a);
        g_assert_cmphex(qtest_inb(qts, 0x6013), ==, enabled ? 0x5a : 0xff);

        /* Turning off SMBus must not turn off ACPI PM decode. */
        qpci_config_writel(dev, 0x40, 0x5000);
        qpci_config_writeb(dev, 0x80, 1);
        qtest_outw(qts, 0x5002, 0x0100);
        g_assert_cmphex(qtest_inw(qts, 0x5002), ==, 0x0100);

        qtest_system_reset(qts);
        g_assert_cmphex(qpci_config_readb(dev, 0xd2) & 1, ==, 0);
        g_assert_cmphex(qtest_inb(qts, 0x6013), ==, 0xff);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_pc_pm_timer_reset(void)
{
    QTestState *qts = qtest_init("-M pc,acpi=on -nodefaults");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(1, 3));
    const uint16_t base = 0x600;
    const uint32_t mask = 0xffffff;
    const uint64_t hz = 3579545;
    const uint64_t ns_per_sec = 1000000000;
    uint32_t before, after;
    uint64_t ticks, ns;

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readl(dev, PCI_VENDOR_ID), ==, 0x71138086);
    for (unsigned int pass = 0; pass < 2; pass++) {
        qpci_config_writel(dev, 0x40, base | 1);
        qpci_config_writeb(dev, 0x80, 1);

        /* Reset must not fabricate an already elapsed timer event. */
        g_assert_cmphex(qtest_inw(qts, base) & 1, ==, 0);
        before = qtest_inl(qts, base + 8);
        g_assert_cmphex(before & ~mask, ==, 0);

        /* At 1 ms the 3.579545 MHz clock advances 3579 or 3580 ticks. */
        qtest_clock_step(qts, 1000000);
        after = qtest_inl(qts, base + 8);
        g_assert_cmpuint((after - before) & mask, >=, 3579);
        g_assert_cmpuint((after - before) & mask, <=, 3580);

        /* Move well past the next bit-23 edge but before the following
         * edge. The status latch must set even with its IRQ disabled. */
        ticks = 0x800000 - (after & 0x7fffff);
        ns = (ticks * ns_per_sec + hz - 1) / hz + 1000000;
        qtest_clock_step(qts, ns);
        g_assert_cmphex(qtest_inw(qts, base) & 1, ==, 1);
        qtest_outw(qts, base, 1);
        g_assert_cmphex(qtest_inw(qts, base) & 1, ==, 0);
        qtest_clock_step(qts, 1000000);
        g_assert_cmphex(qtest_inw(qts, base) & 1, ==, 0);

        /* Second pass tests reset after virtual time has advanced. */
        qtest_system_reset(qts);
    }

    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_piix4_pm_io_decode(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults "
                                "-global PIIX4_PM.strict-io-decode=on");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(1, 3));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readl(dev, PCI_VENDOR_ID), ==, 0x71138086);
    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 1);
    g_assert_cmphex(qpci_config_readl(dev, 0x90), ==, 1);

    /* Reserved bits must not survive PCI configuration writes. */
    qpci_config_writel(dev, 0x40, 0xffff503e);
    qpci_config_writel(dev, 0x90, 0xffff601e);
    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 0x5001);
    g_assert_cmphex(qpci_config_readl(dev, 0x90), ==, 0x6011);

    qpci_config_writew(dev, PCI_COMMAND, 0);
    qpci_config_writeb(dev, 0x80, 0xff);
    qpci_config_writeb(dev, 0xd2, 0xf9);
    g_assert_cmphex(qpci_config_readb(dev, 0x80), ==, 1);
    g_assert_cmphex(qpci_config_readb(dev, 0xd2), ==, 9);

    /* PM decode is independent of PCI I/O enable; SMBus is not. */
    qtest_outw(qts, 0x5002, 0x0100);
    g_assert_cmphex(qtest_inw(qts, 0x5002), ==, 0x0100);
    g_assert_cmphex(qtest_inb(qts, 0x6013), ==, 0xff);
    qpci_config_writew(dev, PCI_COMMAND, PCI_COMMAND_IO);
    qtest_outb(qts, 0x6013, 0x5a);
    g_assert_cmphex(qtest_inb(qts, 0x6013), ==, 0x5a);
    g_assert_cmphex(qtest_inb(qts, 0x6003), ==, 0xff);

    /* Relocation removes the old mapping and leaves adjacent ports free. */
    qpci_config_writel(dev, 0x90, 0x6030);
    g_assert_cmphex(qtest_inb(qts, 0x6013), ==, 0xff);
    g_assert_cmphex(qtest_inb(qts, 0x6033), ==, 0x5a);
    g_assert_cmphex(qtest_inb(qts, 0x6043), ==, 0xff);
    qpci_config_writeb(dev, 0xd2, 0);
    g_assert_cmphex(qtest_inb(qts, 0x6033), ==, 0xff);

    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 1);
    g_assert_cmphex(qpci_config_readl(dev, 0x90), ==, 1);
    g_assert_cmphex(qpci_config_readb(dev, 0x80), ==, 0);
    g_assert_cmphex(qpci_config_readb(dev, 0xd2), ==, 0);
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

/* Exercise asserted PCI INTx across a live PIRQ route change. */
static void test_piix_pirq_live(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                "-device edu,addr=4 -device edu,addr=8");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *router = qpci_device_find(bus, QPCI_DEVFN(1, 0));
    QPCIDevice *first = qpci_device_find(bus, QPCI_DEVFN(4, 0));
    QPCIDevice *second = qpci_device_find(bus, QPCI_DEVFN(8, 0));
    QPCIBar a, b;

    g_assert_nonnull(router);
    g_assert_nonnull(first);
    g_assert_nonnull(second);
    /* INTA at slots 4 and 8 both rotate to PIRQD. */
    a = qpci_iomap(first, 0, NULL);
    b = qpci_iomap(second, 0, NULL);
    qpci_device_enable(first);
    qpci_device_enable(second);
    qtest_irq_intercept_in(qts, "ioapic");

    qtest_outb(qts, 0x4d0, 1U << 5);
    qtest_outb(qts, 0x4d1, 1U << 3);
    qpci_config_writeb(router, 0x63, 5);
    qpci_io_writel(first, a, 0x60, 1);
    qpci_io_writel(second, b, 0x60, 1);
    g_assert_true(qtest_get_irq(qts, 5));
    qpci_io_writel(first, a, 0x64, 1);
    g_assert_true(qtest_get_irq(qts, 5));

    qpci_config_writeb(router, 0x63, 11);
    g_assert_false(qtest_get_irq(qts, 5));
    g_assert_true(qtest_get_irq(qts, 11));
    qpci_config_writeb(router, 0x63, 0x80);
    g_assert_false(qtest_get_irq(qts, 11));
    qpci_config_writeb(router, 0x63, 5);
    g_assert_true(qtest_get_irq(qts, 5));
    qpci_io_writel(second, b, 0x64, 1);
    g_assert_false(qtest_get_irq(qts, 5));
    g_assert_false(qtest_get_irq(qts, 11));

    qpci_iounmap(first, a);
    qpci_iounmap(second, b);
    g_free(first);
    g_free(second);
    g_free(router);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_piix_pirq_registers(gconstpointer opaque)
{
    bool piix4 = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(piix4 ?
        "-M pc,x-south-bridge=piix4-isa -nodefaults" :
        "-M pc,x-south-bridge=PIIX3 -nodefaults");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(1, 0));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readl(dev, PCI_VENDOR_ID), ==,
                    piix4 ? 0x71108086 : 0x70008086);
    g_assert_cmphex(qpci_config_readw(dev, PCI_CLASS_DEVICE), ==, 0x0601);
    g_assert_cmphex(qpci_config_readl(dev, 0x60), ==, 0x80808080);

    /* Each byte has four selection bits, a disable bit, and three RO bits. */
    qpci_config_writel(dev, 0x60, 0xffffffffU);
    g_assert_cmphex(qpci_config_readl(dev, 0x60), ==, 0x8f8f8f8fU);
    qpci_config_writel(dev, 0x60, 0x7f7b7a79U);
    g_assert_cmphex(qpci_config_readl(dev, 0x60), ==, 0x0f0b0a09U);
    qpci_config_writeb(dev, 0x61, 0xfa);
    g_assert_cmphex(qpci_config_readl(dev, 0x60), ==, 0x0f0b8a09U);

    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readl(dev, 0x60), ==, 0x80808080);
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

typedef struct PCControllerProfileTest {
    const char *machine;
    bool named;
} PCControllerProfileTest;

static void test_pc_controller_profile(gconstpointer opaque)
{
    const PCControllerProfileTest *profile = opaque;
    QTestState *qts = qtest_initf("-M %s -nodefaults", profile->machine);
    QDict *reply;
    const char *tree;

    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                      "{'path':'/machine','property':'chipset-controllers'}}");
    g_assert_cmpint(qdict_get_bool(reply, "return"), ==, profile->named);
    qobject_unref(reply);

    reply = qtest_qmp(qts, "{'execute':'human-monitor-command','arguments':"
                      "{'command-line':'info qtree'}}");
    tree = qdict_get_str(reply, "return");
    g_assert_nonnull(strstr(tree, profile->named ? "dev: i8259a," :
                                                  "dev: isa-i8259,"));
    g_assert_nonnull(strstr(tree, profile->named ? "dev: i8254," :
                                                  "dev: isa-pit,"));
    g_assert_nonnull(strstr(tree, profile->named ? "dev: piix-82c37," :
                                                  "dev: i8257,"));
    g_assert_null(strstr(tree, profile->named ? "dev: isa-i8259," :
                                               "dev: i8259a,"));
    g_assert_null(strstr(tree, profile->named ? "dev: isa-pit," :
                                               "dev: i8254,"));
    g_assert_null(strstr(tree, profile->named ? "dev: i8257," :
                                               "dev: piix-82c37,"));
    g_assert_nonnull(strstr(tree, profile->named ? "dev: i82093aa," :
                                                  "dev: ioapic,"));
    qobject_unref(reply);

    /* IOAPICVER: maximum redirection index 23, version 11h or 20h. */
    qtest_writel(qts, 0xfec00000, 1);
    g_assert_cmphex(qtest_readl(qts, 0xfec00010), ==,
                    profile->named ? 0x00170011 : 0x00170020);
    qtest_quit(qts);
}

typedef struct PCPeripheralProfileTest {
    const char *machine;
    const char *serial_type;
    const char *mouse_model;
    const char *extra_opts;
} PCPeripheralProfileTest;

static void test_pc_peripheral_profile(gconstpointer opaque)
{
    const PCPeripheralProfileTest *profile = opaque;
    QTestState *qts = qtest_initf("-M %s -nodefaults -serial null %s",
                                  profile->machine, profile->extra_opts);
    g_autofree char *serial = g_strdup_printf("dev: %s,",
                                              profile->serial_type);
    g_autofree char *mouse = g_strdup_printf("mouse-model = %s",
                                             profile->mouse_model);
    QDict *reply = qtest_qmp(qts,
        "{'execute':'human-monitor-command','arguments':"
        "{'command-line':'info qtree'}}");
    const char *tree = qdict_get_str(reply, "return");

    g_assert_nonnull(strstr(tree, serial));
    g_assert_nonnull(strstr(tree, mouse));
    if (!strcmp(profile->serial_type, "ns16550a")) {
        g_assert_null(strstr(tree, "dev: isa-serial,"));
        g_assert_null(strstr(tree, "dev: vmmouse,"));
        g_assert_null(strstr(tree, "dev: vmport,"));
    }
    qobject_unref(reply);

    /* Verify that automatic COM1 retains the original address and FIFO. */
    qtest_outb(qts, 0x3ff, 0x5a);
    g_assert_cmphex(qtest_inb(qts, 0x3ff), ==, 0x5a);
    qtest_outb(qts, 0x3fa, 1);
    g_assert_cmphex(qtest_inb(qts, 0x3fa) & 0xc0, ==, 0xc0);
    qtest_quit(qts);
}

typedef struct PCDisplayProfileTest {
    const char *args;
    const char *device;
    uint32_t pci_id;
} PCDisplayProfileTest;

static void test_pc_display_profile(gconstpointer opaque)
{
    const PCDisplayProfileTest *profile = opaque;
    QTestState *qts = qtest_initf("%s -nic none -serial none -parallel none",
                                  profile->args);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QDict *reply = qtest_qmp(qts,
        "{'execute':'human-monitor-command','arguments':"
        "{'command-line':'info qtree'}}");
    const char *tree = qdict_get_str(reply, "return");
    const char *const types[] = {
        "VGA", "gd5446-pci", "cirrus-vga-generic", "gd5446a-pci",
    };
    unsigned count = 0;

    for (size_t i = 0; i < ARRAY_SIZE(types); i++) {
        g_autofree char *needle = g_strdup_printf("dev: %s,", types[i]);

        if (profile->device && !strcmp(profile->device, types[i])) {
            g_assert_nonnull(strstr(tree, needle));
        } else {
            g_assert_null(strstr(tree, needle));
        }
    }
    qobject_unref(reply);

    /* Inspect all PCI functions rather than assuming a VGA slot number. */
    for (int devfn = 0; devfn < 256; devfn++) {
        uint32_t id = bus->config_readl(bus, devfn, PCI_VENDOR_ID);
        uint16_t class = bus->config_readw(bus, devfn, PCI_CLASS_DEVICE);

        if (id != UINT32_MAX && class == PCI_CLASS_DISPLAY_VGA) {
            g_assert_cmphex(id, ==, profile->pci_id);
            count++;
        }
    }
    g_assert_cmpuint(count, ==, profile->device ? 1 : 0);

    qpci_free_pc(bus);
    qtest_quit(qts);
}

typedef struct PCOptionalHardwareTest {
    const char *args;
    const char *fdc;
    const char *nic;
} PCOptionalHardwareTest;

static void test_pc_optional_hardware(gconstpointer opaque)
{
    const PCOptionalHardwareTest *profile = opaque;
    QTestState *qts = qtest_init(profile->args);
    QDict *reply = qtest_qmp(qts,
        "{'execute':'human-monitor-command','arguments':"
        "{'command-line':'info qtree'}}");
    const char *tree = qdict_get_str(reply, "return");
    const char *const types[] = { "isa-fdc", "i82078", "e1000", "am79c970a-pci" };

    for (size_t i = 0; i < ARRAY_SIZE(types); i++) {
        g_autofree char *needle = g_strdup_printf("dev: %s,", types[i]);
        bool expected = (profile->fdc && !strcmp(profile->fdc, types[i])) ||
                        (profile->nic && !strcmp(profile->nic, types[i]));

        g_assert_cmpint(!!strstr(tree, needle), ==, expected);
    }
    qobject_unref(reply);

    if (profile->fdc) {
        /* VERSION command identifies the existing enhanced FDC interface. */
        qtest_outb(qts, 0x3f2, 0x0c);
        qtest_outb(qts, 0x3f5, 0x10);
        g_assert_cmphex(qtest_inb(qts, 0x3f5), ==, 0x90);
    }
    qtest_quit(qts);
}

typedef struct PCLaptopProfileTest {
    const char *args;
    bool pcmcia;
    bool floppy;
} PCLaptopProfileTest;

static void test_pc_laptop_profile(gconstpointer opaque)
{
    const PCLaptopProfileTest *profile = opaque;
    QTestState *qts = qtest_initf("%s -nic none -vga none "
                                  "-serial none -parallel none",
                                  profile->args);
    QDict *reply = qtest_qmp(qts,
        "{'execute':'human-monitor-command','arguments':"
        "{'command-line':'info qtree'}}");
    const char *tree = qdict_get_str(reply, "return");

    g_assert_cmpint(!!strstr(tree, "dev: i82092aa,"), ==, profile->pcmcia);
    if (profile->pcmcia) {
        g_assert_nonnull(strstr(tree, "sockets = 2"));
    }
    g_assert_cmpint(!!strstr(tree, "dev: i82078,"), ==, profile->floppy);
    qobject_unref(reply);
    qtest_quit(qts);
}

typedef struct PCHpetModeTest {
    const char *machine;
    const char *mode;
    bool enabled;
} PCHpetModeTest;

static void test_pc_hpet_mode(gconstpointer opaque)
{
    const PCHpetModeTest *profile = opaque;
    QTestState *qts = qtest_initf("-M %s,hpet-mode=%s -nodefaults",
                                 profile->machine, profile->mode);
    QDict *reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                                  "{'path':'/machine','property':'hpet'}}");
    g_autofree char *tree = NULL;

    g_assert_cmpint(qdict_get_bool(reply, "return"), ==, profile->enabled);
    qobject_unref(reply);
    reply = qtest_qmp(qts, "{'execute':'qom-get','arguments':"
                          "{'path':'/machine','property':'hpet-mode'}}");
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, profile->mode);
    qobject_unref(reply);
    tree = qtest_hmp(qts, "info qtree");
    g_assert_cmpint(!!strstr(tree, "dev: hpet,"), ==, profile->enabled);
    qtest_quit(qts);
}

static void test_pc_fdc_auto_drive(void)
{
    QTestState *qts = qtest_init("-M laptop-pc,fdc-mode=auto -nodefaults "
                                "-drive if=floppy,file=null-co://,"
                                "file.read-zeroes=on,format=raw,size=1440k");
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    g_assert_nonnull(strstr(tree, "dev: i82078,"));
    qtest_quit(qts);
}

static void test_i440fx_machine_names(void)
{
    static const char *const removed[] = {
        "pc-i440fx-11.1", "pc-i440fx-11.0",
        "pc-i440fx-10.2", "pc-i440fx-10.1", "pc-i440fx-10.0",
        "pc-i440fx-9.2", "pc-i440fx-9.1", "pc-i440fx-9.0",
        "pc-i440fx-8.2", "pc-i440fx-8.1", "pc-i440fx-8.0",
        "pc-i440fx-7.2", "pc-i440fx-7.1", "pc-i440fx-7.0",
        "pc-i440fx-6.2", "pc-i440fx-6.1", "pc-i440fx-6.0",
        "pc-i440fx-5.2", "pc-i440fx-5.1", "pc-i440fx-5.0",
        "pc-i440fx-4.2", "pc-i440fx-4.1",
    };

    g_assert_true(qtest_has_machine("pc"));
    g_assert_true(qtest_has_machine("pc-i440fx"));
    g_assert_true(qtest_has_machine("pc-hardware"));
    g_assert_true(qtest_has_machine("generic-pc"));
    g_assert_true(qtest_has_machine("pc-generic"));
    g_assert_true(qtest_has_machine("laptop-pc"));
    for (size_t i = 0; i < ARRAY_SIZE(removed); i++) {
        g_assert_false(qtest_has_machine(removed[i]));
    }
}

static void test_pc_storage_switches(gconstpointer opaque)
{
    const char *model = opaque;
    g_autofree char *cmd = g_strdup_printf(
        "-M pc,ide=off,scsi=on,scsi-model=%s -nodefaults "
        "-drive if=scsi,bus=0,unit=0,file=null-co://,format=raw", model);
    QTestState *qts = qtest_init(cmd);
    g_autofree char *tree = qtest_hmp(qts, "info qtree");
    g_autofree char *controller = g_strdup_printf("dev: %s,", model);

    g_assert_null(strstr(tree, "dev: piix3-ide,"));
    g_assert_nonnull(strstr(tree, controller));
    g_assert_nonnull(strstr(tree, "bus: pc-scsi.0"));
    g_assert_nonnull(strstr(tree, "dev: scsi-hd,"));
    qtest_quit(qts);
}

static void test_pc_storage_defaults(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults");
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    g_assert_nonnull(strstr(tree, "dev: piix3-ide,"));
    g_assert_null(strstr(tree, "dev: lsi53c810,"));
    g_assert_null(strstr(tree, "dev: lsi53c895a,"));
    g_assert_null(strstr(tree, "dev: ich9-ahci,"));
    qtest_quit(qts);
}

static void test_pc_sata_switch(void)
{
    QTestState *qts = qtest_init(
        "-M pc,ide=off,sata=on -nodefaults "
        "-drive if=none,id=disk,file=null-co://,format=raw "
        "-device ide-ssd,drive=disk,bus=pc-sata.0");
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    g_assert_null(strstr(tree, "dev: piix3-ide,"));
    g_assert_nonnull(strstr(tree, "dev: ich9-ahci,"));
    g_assert_nonnull(strstr(tree, "bus: pc-sata.0"));
    g_assert_nonnull(strstr(tree, "dev: ide-ssd,"));
    qtest_quit(qts);
}

static void test_pc_no_i8042_a20(void)
{
    QTestState *qts = qtest_init("-M pc,i8042=off -nodefaults");
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    g_assert_null(strstr(tree, "dev: i8042,"));
    g_assert_nonnull(strstr(tree, "dev: port92,"));
    qtest_outb(qts, 0x92, 0);
    assert_cpu_a20(qts, false);
    qtest_outb(qts, 0x92, 2);
    assert_cpu_a20(qts, true);
    qtest_quit(qts);
}

static void test_intel_mc97_registers(gconstpointer opaque)
{
    unsigned slot = GPOINTER_TO_UINT(opaque);
    unsigned codec = slot * 0x80;
    unsigned absent = (slot ^ 1) * 0x80;
    unsigned ready = slot ? 0x200 : 0x100;
    QTestState *qts = qtest_initf("-M pc -nodefaults -serial none "
                                "-device intel-mc97,addr=4,codec-slot=%u",
                                slot);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(4, 0));
    QPCIBar nam, bm;

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readw(dev, PCI_DEVICE_ID), ==, 0x2416);
    nam = qpci_iomap(dev, 0, NULL);
    bm = qpci_iomap(dev, 1, NULL);
    qpci_device_enable(dev);

    /* PCI reset holds AC_RST# low until software releases it. */
    g_assert_cmphex(qpci_io_readl(dev, bm, 0x3c), ==, 0);
    g_assert_cmphex(qpci_io_readl(dev, bm, 0x40) & 0x300, ==, 0);
    g_assert_cmphex(qpci_io_readw(dev, nam, codec + 0x40), ==, 0xffff);
    qpci_io_writel(dev, bm, 0x40, 0x8000);
    qpci_io_writel(dev, bm, 0x3c, 2);
    g_assert_cmphex(qpci_io_readl(dev, bm, 0x40) & 0x300, ==, ready);
    g_assert_cmpuint(qpci_io_readw(dev, nam, codec + 0x40), ==, 8000);
    g_assert_cmphex(qpci_io_readw(dev, nam, absent + 0x40), ==, 0xffff);
    g_assert_cmphex(qpci_io_readl(dev, bm, 0x40) & 0x8000, ==, 0x8000);
    qpci_io_writel(dev, bm, 0x40, 0x8000);
    g_assert_cmphex(qpci_io_readl(dev, bm, 0x40) & 0x8000, ==, 0);

    /* Warm reset must preserve codec configuration. */
    qpci_io_writew(dev, nam, codec + 0x40, 9600);
    qpci_io_writel(dev, bm, 0x3c, 0x0a);
    g_assert_cmphex(qpci_io_readw(dev, nam, codec + 0x40), ==, 0xffff);
    qpci_io_writel(dev, bm, 0x3c, 6);
    g_assert_cmphex(qpci_io_readl(dev, bm, 0x3c), ==, 2);
    g_assert_cmpuint(qpci_io_readw(dev, nam, codec + 0x40), ==, 9600);

    for (unsigned channel = 0; channel < 0x20; channel += 0x10) {
        qpci_io_writel(dev, bm, channel, 0x1234567f);
        g_assert_cmphex(qpci_io_readl(dev, bm, channel), ==, 0x12345678);
        qpci_io_writew(dev, bm, channel + 6, 0xffff);
        g_assert_cmphex(qpci_io_readw(dev, bm, channel + 6), ==, 1);
        qpci_io_writeb(dev, bm, channel + 0x0b, 1);
        qpci_io_writeb(dev, bm, channel + 0x0b, 0x11);
        g_assert_cmphex(qpci_io_readb(dev, bm, channel + 4), ==, 0);
        g_assert_cmphex(qpci_io_readb(dev, bm, channel + 0x0a), ==, 1);
        qpci_io_writeb(dev, bm, channel + 0x0b, 0);
    }

    /* Cold reset is active low and clears codec configuration. */
    qpci_io_writel(dev, bm, 0x3c, 0);
    qpci_io_writel(dev, bm, 0x3c, 2);
    g_assert_cmpuint(qpci_io_readw(dev, nam, codec + 0x40), ==, 8000);
    qpci_iounmap(dev, bm);
    qpci_iounmap(dev, nam);
    g_free(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    TestData data;

    g_test_init(&argc, &argv, NULL);

    static const PCBridgeProfileTest bridges[] = {
        { "-M pc", true },
        { "-M laptop-pc", true },
        { "-M generic-pc", false },
        { "-M pc-generic", false },
        { "-M pc -global i440FX.strict-timing-config=off "
          "-global i440FX.strict-reserved-config=off", false },
    };

    static const PCControllerProfileTest profiles[] = {
        { "pc", true },
        { "generic-pc", false },
        { "pc-generic", false },
        { "pc,chipset-controllers=off", false },
        { "generic-pc,chipset-controllers=on", true },
        { "pc,chipset-controllers-mode=auto", true },
        { "pc,chipset-controllers-mode=off", false },
        { "generic-pc,chipset-controllers-mode=auto", false },
        { "generic-pc,chipset-controllers-mode=on", true },
    };

    static const PCPeripheralProfileTest peripherals[] = {
        { "pc", "ns16550a", "\"intellimouse\"", "" },
        { "generic-pc", "isa-serial", "\"\"", "" },
        { "pc-generic", "isa-serial", "\"\"", "" },
        { "pc", "ns16550a", "\"generic\"",
          "-global i8042.mouse-model=generic" },
    };

    static const PCDisplayProfileTest displays[] = {
        { "-M pc", "gd5446-pci", 0x00b81013 },
        { "-M generic-pc", "VGA", 0x11111234 },
        { "-M pc-generic", "VGA", 0x11111234 },
        { "-M pc -vga std", "VGA", 0x11111234 },
        { "-M pc -vga cirrus", "cirrus-vga-generic", 0x00b81013 },
        { "-M generic-pc -vga gd5446-pci", "gd5446-pci", 0x00b81013 },
        { "-M pc -device gd5446a-pci", "gd5446a-pci", 0x00b81013 },
        { "-M pc -vga none", NULL, 0 },
        { "-M pc -nodefaults", NULL, 0 },
    };
    static const PCDisplayProfileTest fallback = {
        "-M pc", "VGA", 0x11111234,
    };

    static const PCOptionalHardwareTest optional[] = {
        { "-M pc -nodefaults -net nic", "i82078", "am79c970a-pci" },
        { "-M generic-pc -nodefaults -net nic", "isa-fdc", "e1000" },
        { "-M pc-generic -nodefaults -net nic", "isa-fdc", "e1000" },
        { "-M pc,fdc=off -nodefaults -nic none", NULL, NULL },
        { "-M pc,fdc=on -nodefaults -nic none", "i82078", NULL },
        { "-M pc,fdc=off -nodefaults -nic none -device isa-fdc",
          "isa-fdc", NULL },
        { "-M pc -nodefaults -net nic,model=e1000", "i82078", "e1000" },
    };

    static const PCLaptopProfileTest laptops[] = {
        { "-M laptop-pc", true, false },
        { "-M laptop-pc,pcmcia=off,fdc=on", false, true },
        { "-M laptop-pc -nodefaults", false, false },
        { "-M laptop-pc,pcmcia=on -nodefaults", true, false },
        { "-M pc", false, true },
        { "-M pc,pcmcia=on", true, true },
        { "-M laptop-pc,pcmcia-mode=auto,fdc-mode=auto", true, false },
        { "-M laptop-pc,pcmcia-mode=off,fdc-mode=on", false, true },
        { "-M pc,pcmcia-mode=on,fdc-mode=off", true, false },
        { "-M laptop-pc,pcmcia-mode=auto -nodefaults", false, false },
    };

    static const PCHpetModeTest hpet_modes[] = {
        { "pc", "off", false },
        { "pc", "auto", true },
        { "laptop-pc", "auto", false },
        { "laptop-pc", "on", true },
    };

    data.num_cpus = 1;

    if (qtest_has_device("hpet")) {
        for (size_t i = 0; i < ARRAY_SIZE(hpet_modes); i++) {
            g_autofree char *path = g_strdup_printf("i440fx/hpet/%zu", i);

            qtest_add_data_func(path, &hpet_modes[i], test_pc_hpet_mode);
        }
    }
    if (qtest_has_device("i82078")) {
        qtest_add_func("i440fx/fdc/auto-drive", test_pc_fdc_auto_drive);
    }

    if (qtest_has_device("i82092aa") && qtest_has_device("i82078")) {
        for (size_t i = 0; i < ARRAY_SIZE(laptops); i++) {
            g_autofree char *path = g_strdup_printf("i440fx/laptop/%zu", i);

            qtest_add_data_func(path, &laptops[i], test_pc_laptop_profile);
        }
    }

    if (qtest_has_device("i82078") && qtest_has_device("am79c970a-pci") &&
        qtest_has_device("e1000")) {
        for (size_t i = 0; i < ARRAY_SIZE(optional); i++) {
            g_autofree char *path = g_strdup_printf("i440fx/optional/%zu", i);

            qtest_add_data_func(path, &optional[i], test_pc_optional_hardware);
        }
    }

    if (qtest_has_device("gd5446-pci") && qtest_has_device("VGA")) {
        for (size_t i = 0; i < ARRAY_SIZE(displays); i++) {
            g_autofree char *path = g_strdup_printf("i440fx/display/%zu", i);

            qtest_add_data_func(path, &displays[i], test_pc_display_profile);
        }
    } else if (!qtest_has_device("gd5446-pci") && qtest_has_device("VGA")) {
        qtest_add_data_func("i440fx/display/fallback", &fallback,
                            test_pc_display_profile);
    }

    for (size_t i = 0; i < ARRAY_SIZE(peripherals); i++) {
        g_autofree char *path = g_strdup_printf("i440fx/peripherals/%zu", i);

        qtest_add_data_func(path, &peripherals[i], test_pc_peripheral_profile);
    }

    for (size_t i = 0; i < ARRAY_SIZE(profiles); i++) {
        g_autofree char *path = g_strdup_printf("i440fx/controllers/%s",
                                                profiles[i].machine);

        qtest_add_data_func(path, &profiles[i], test_pc_controller_profile);
    }

    qtest_add_func("i440fx/storage/defaults", test_pc_storage_defaults);
    if (qtest_has_device("lsi53c810")) {
        qtest_add_data_func("i440fx/storage/scsi-810", "lsi53c810",
                            test_pc_storage_switches);
    }
    if (qtest_has_device("lsi53c895a")) {
        qtest_add_data_func("i440fx/storage/scsi-895a", "lsi53c895a",
                            test_pc_storage_switches);
    }
    if (qtest_has_device("ich9-ahci") && qtest_has_device("ide-ssd")) {
        qtest_add_func("i440fx/storage/sata", test_pc_sata_switch);
    }
    qtest_add_func("i440fx/a20/no-i8042", test_pc_no_i8042_a20);
    qtest_add_func("i440fx/machine-names", test_i440fx_machine_names);
    qtest_add_data_func("i440fx/defaults", &data, test_i440fx_defaults);
    qtest_add_data_func("i440fx/pam", &data, test_i440fx_pam);
    qtest_add_data_func("i440fx/fdhc", GINT_TO_POINTER(1),
                        test_i440fx_fixed_dram_hole);
    qtest_add_data_func("i440fx/fdhc-compat", GINT_TO_POINTER(0),
                        test_i440fx_fixed_dram_hole);
    qtest_add_func("i440fx/timing-config", test_i440fx_timing_config);
    qtest_add_data_func("i440fx/dbx/native", GINT_TO_POINTER(1),
                        test_i440fx_dbx);
    qtest_add_data_func("i440fx/dbx/compat", GINT_TO_POINTER(0),
                        test_i440fx_dbx);
    qtest_add_func("i440fx/pc-nmi-wiring", test_pc_nmi_wiring);
    qtest_add_func("i440fx/pc-serr", test_pc_serr);
    qtest_add_data_func("i440fx/pc-reset-control", GINT_TO_POINTER(1),
                        test_pc_reset_control);
    qtest_add_data_func("i440fx/compat-reset-control", GINT_TO_POINTER(0),
                        test_pc_reset_control);
    qtest_add_data_func("i440fx/pc-a20-wiring", GINT_TO_POINTER(1),
                        test_pc_a20_wiring);
    qtest_add_data_func("i440fx/compat-a20-wiring", GINT_TO_POINTER(0),
                        test_pc_a20_wiring);
    qtest_add_data_func("i440fx/dram/32MiB", GUINT_TO_POINTER(32),
                        test_i440fx_dram_config);
    qtest_add_data_func("i440fx/dram/136MiB", GUINT_TO_POINTER(136),
                        test_i440fx_dram_config);
    qtest_add_func("i440fx/dram/compat", test_i440fx_dram_compat);
    qtest_add_data_func("i440fx/dram/chip/b1", "mt4c4m4b1",
                        test_i440fx_dram_chip);
    qtest_add_data_func("i440fx/dram/chip/a1", "mt4c4m4a1",
                        test_i440fx_dram_chip);
    qtest_add_data_func("i440fx/dram/chip/e8", "mt4c4m4e8",
                        test_i440fx_dram_chip);
    qtest_add_data_func("i440fx/dram/chip/e9", "mt4c4m4e9",
                        test_i440fx_dram_chip);
    qtest_add_data_func("i440fx/dram/chip/partial-row",
                        "-m 48M -global i440FX.dram-chip=mt4c4m4e8",
                        test_i440fx_dram_chip_invalid);
    qtest_add_data_func("i440fx/dram/chip/too-many-rows",
                        "-m 288M -global i440FX.dram-chip=mt4c4m4e8",
                        test_i440fx_dram_chip_invalid);
    qtest_add_data_func("i440fx/dram/chip/unknown",
                        "-m 64M -global i440FX.dram-chip=unknown",
                        test_i440fx_dram_chip_invalid);
    qtest_add_data_func("i440fx/dram/chip/conflicting-override",
                        "-m 64M -global i440FX.dram-chip=mt4c4m4e8 "
                        "-global i440FX.dram-row-types=1",
                        test_i440fx_dram_chip_invalid);
    qtest_add_data_func("i440fx/dram/types/fpm", GUINT_TO_POINTER(0),
                        test_i440fx_dram_types);
    qtest_add_data_func("i440fx/dram/types/edo", GUINT_TO_POINTER(0x15),
                        test_i440fx_dram_types);
    qtest_add_data_func("i440fx/dram/types/bedo", GUINT_TO_POINTER(0x2a),
                        test_i440fx_dram_types);
    qtest_add_data_func("i440fx/dram/types/mixed", GUINT_TO_POINTER(0x24),
                        test_i440fx_dram_types);
    qtest_add_data_func("i440fx/dram/types/invalid-populated",
                        GUINT_TO_POINTER(3), test_i440fx_dram_types_invalid);
    qtest_add_data_func("i440fx/dram/types/invalid-empty",
                        GUINT_TO_POINTER(4), test_i440fx_dram_types_invalid);
    qtest_add_data_func("i440fx/dram/control-60mhz", GINT_TO_POINTER(0),
                        test_i440fx_dramc);
    qtest_add_data_func("i440fx/dram/control-66mhz", GINT_TO_POINTER(1),
                        test_i440fx_dramc);
    qtest_add_func("i440fx/pc-shadow-reset", test_pc_shadow_reset);
    qtest_add_func("i440fx/pc-smram-control", test_pc_smram_control);
    qtest_add_func("i440fx/pc-confadd", test_pc_confadd);
    qtest_add_data_func("i440fx/libqos-config-lanes/strict", "pc",
                        test_pc_libqos_config_lanes);
    qtest_add_data_func("i440fx/libqos-config-lanes/generic", "pc-generic",
                        test_pc_libqos_config_lanes);
    qtest_add_func("i440fx/pc-pmc-header", test_pc_pmc_header);
    qtest_add_func("i440fx/pc-pam-write-only", test_pc_pam_write_only);
    qtest_add_func("i440fx/pc-pam-endian", test_pc_pam_endian);
    qtest_add_data_func("i440fx/pc-pam-reserved", GINT_TO_POINTER(1),
                        test_pc_pam_reserved);
    qtest_add_data_func("i440fx/compat-pam-reserved", GINT_TO_POINTER(0),
                        test_pc_pam_reserved);
    if (qtest_has_device("sst39sf010a")) {
        qtest_add_data_func("i440fx/pc-pam-read-routing", GINT_TO_POINTER(1),
                            test_pc_pam_read_routing);
        qtest_add_data_func("i440fx/compat-pam-read-routing",
                            GINT_TO_POINTER(0), test_pc_pam_read_routing);
    }
    for (size_t i = 0; i < ARRAY_SIZE(bridges); i++) {
        g_autofree char *path = g_strdup_printf("i440fx/bridge-profile/%zu", i);

        qtest_add_data_func(path, &bridges[i], test_pc_bridge_profile);
    }
    if (qtest_has_device("intel-mc97")) {
        qtest_add_data_func("i440fx/mc97/primary", GUINT_TO_POINTER(0),
                            test_intel_mc97_registers);
        qtest_add_data_func("i440fx/mc97/secondary", GUINT_TO_POINTER(1),
                            test_intel_mc97_registers);
    }
    if (qtest_has_device("isa-serial")) {
        qtest_add_func("i440fx/isa/serial-indices", test_i440fx_isa_serial_indices);
        const char *const types[] = {
            "isa-serial", "ins8250a", "ns16450", "ns16550a",
        };
        for (unsigned n = 0; n < ARRAY_SIZE(types); n++) {
            if (qtest_has_device(types[n])) {
                g_autofree char *path =
                    g_strdup_printf("i440fx/isa/uart/%s", types[n]);
                qtest_add_data_func(path, types[n], test_i440fx_uart_profile);
            }
        }
    }
    const char *const modems[] = {
        "hayes-accura-2400", "rockwell-voice-14400",
        "att-paradyne-dataport-3711", "att-paradyne-3740",
    };
    for (unsigned n = 0; n < ARRAY_SIZE(modems); n++) {
        if (qtest_has_device(modems[n]) && qtest_has_device("ns16550a")) {
            g_autofree char *path =
                g_strdup_printf("i440fx/isa/modem/%s", modems[n]);
            qtest_add_data_func(path, modems[n], test_i440fx_isa_modem);
        }
    }
    if (qtest_has_device("att-paradyne-3740") &&
        qtest_has_device("ns16550a")) {
        for (unsigned n = 0; n < 4; n++) {
            g_autofree char *path =
                g_strdup_printf("i440fx/isa/modem/3740-com%u", n + 1);

            qtest_add_data_func(path, GUINT_TO_POINTER(n),
                                test_i440fx_dataport_3740_ports);
        }
        qtest_add_data_func("i440fx/isa/modem/3740-cable-full",
                            GINT_TO_POINTER(1), test_i440fx_dataport_3740_cable);
        qtest_add_data_func("i440fx/isa/modem/3740-cable-three-wire",
                            GINT_TO_POINTER(0), test_i440fx_dataport_3740_cable);
        qtest_add_data_func("i440fx/isa/modem/3740-legacy-name",
                            "att-paradyne-dataport-3740", test_i440fx_isa_modem);
        qtest_add_data_func("i440fx/isa/modem/3740-line-integrated",
                            GINT_TO_POINTER(1), test_i440fx_dataport_3740_line);
        qtest_add_data_func("i440fx/isa/modem/3740-line-external",
                            GINT_TO_POINTER(0), test_i440fx_dataport_3740_line);
        qtest_add_data_func("i440fx/isa/modem/3740-rs232-integrated",
                            GINT_TO_POINTER(1), test_i440fx_dataport_3740_rs232);
        qtest_add_data_func("i440fx/isa/modem/3740-rs232-external",
                            GINT_TO_POINTER(0), test_i440fx_dataport_3740_rs232);
        qtest_add_data_func("i440fx/isa/modem/3740-fifo-integrated",
                            GINT_TO_POINTER(1), test_i440fx_dataport_3740_fifo);
        qtest_add_data_func("i440fx/isa/modem/3740-fifo-external",
                            GINT_TO_POINTER(0), test_i440fx_dataport_3740_fifo);
        qtest_add_data_func("i440fx/isa/modem/3740-scan-integrated",
                            GINT_TO_POINTER(1), test_i440fx_dataport_3740_scan);
        qtest_add_data_func("i440fx/isa/modem/3740-scan-external",
                            GINT_TO_POINTER(0), test_i440fx_dataport_3740_scan);
    }
    qtest_add_data_func("i440fx/cmos/mouse-on", GINT_TO_POINTER(1),
                        test_i440fx_cmos_mouse);
    qtest_add_data_func("i440fx/cmos/mouse-off", GINT_TO_POINTER(0),
                        test_i440fx_cmos_mouse);
    if (qtest_has_device("hpet")) {
        qtest_add_func("i440fx/hpet/intcap", test_i440fx_hpet_intcap);
    }
    qtest_add_data_func("i440fx/cmos/fpu-on", GINT_TO_POINTER(1),
                        test_i440fx_cmos_fpu);
    qtest_add_data_func("i440fx/cmos/fpu-off", GINT_TO_POINTER(0),
                        test_i440fx_cmos_fpu);
    qtest_add_data_func("i440fx/piix3/pirq-registers",
                        GINT_TO_POINTER(0), test_piix_pirq_registers);
    if (qtest_has_device("edu")) {
        qtest_add_func("i440fx/piix3/pirq-live", test_piix_pirq_live);
    }
    if (qtest_has_device("piix4-isa")) {
        qtest_add_data_func("i440fx/piix4/pirq-registers",
                            GINT_TO_POINTER(1), test_piix_pirq_registers);
    }
    if (qtest_has_device("PIIX4_PM")) {
        qtest_add_func("i440fx/piix4-pm-io-decode", test_piix4_pm_io_decode);
        qtest_add_func("i440fx/pc-pm-timer-reset", test_pc_pm_timer_reset);
        qtest_add_data_func("i440fx/pc-smbus/on", GINT_TO_POINTER(1),
                            test_pc_smbus_option);
        qtest_add_data_func("i440fx/pc-smbus/off", GINT_TO_POINTER(0),
                            test_pc_smbus_option);
    }
    qtest_add_data_func("i440fx/firmware/xbcs", GINT_TO_POINTER(1),
                        test_pc_bios_decode);
    qtest_add_data_func("i440fx/firmware/xbcs-compat", GINT_TO_POINTER(0),
                        test_pc_bios_decode);
    qtest_add_data_func("i440fx/firmware/entry-rom", GINT_TO_POINTER(0),
                        test_pc_bios_entry);
    qtest_add_data_func("i440fx/firmware/entry-pflash", GINT_TO_POINTER(1),
                        test_pc_bios_entry);
    qtest_add_data_func("i440fx/firmware/entry-protected-rom",
                        GUINT_TO_POINTER(2), test_pc_bios_entry);
    qtest_add_data_func("i440fx/firmware/entry-protected-pflash",
                        GUINT_TO_POINTER(3), test_pc_bios_entry);
    qtest_add_data_func("i440fx/firmware/int2f", GINT_TO_POINTER(0),
                        test_pc_int2f);
    qtest_add_data_func("i440fx/firmware/int2f-stack-limit",
                        GINT_TO_POINTER(1), test_pc_int2f);
    qtest_add_data_func("i440fx/firmware/cs-limit-jmp",
                        GUINT_TO_POINTER(0), test_pc_cs_limit);
    qtest_add_data_func("i440fx/firmware/cs-limit-call",
                        GUINT_TO_POINTER(1), test_pc_cs_limit);
    qtest_add_data_func("i440fx/firmware/cs-limit-retf",
                        GUINT_TO_POINTER(2), test_pc_cs_limit);
    for (unsigned i = 0; i < 8; i++) {
        g_autofree char *name = g_strdup_printf(
            "i440fx/firmware/retf-imm/%u-bit/case-%u",
            i & 1 ? 32 : 16, i >> 1);
        qtest_add_data_func(name, GUINT_TO_POINTER(i), test_pc_retf_immediate);
    }
    add_firmware_test("i440fx/firmware/bios", request_bios);
    add_firmware_test("i440fx/firmware/pflash", request_pflash);
    for (size_t i = 0; i < ARRAY_SIZE(sst_tests); i++) {
        g_autofree char *path = g_strdup_printf("i440fx/firmware/%s",
                                                sst_tests[i].model);
        qtest_add_data_func(path, &sst_tests[i], test_sst_rom);
    }

    return g_test_run();
}
