/*
 * PowerMac firmware loading and reset tests.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "elf.h"
#include "qemu/bswap.h"
#include "libqtest.h"

typedef struct {
    bool elf;
    const char *machine_options;
    uint64_t reset_entry;
    bool oldworld;
    const char *machine;
    bool reject_entry;
} FirmwareTest;

static void check_reset_state(QTestState *qts, const FirmwareTest *test)
{
    g_autofree char *registers = qtest_hmp(qts, "info registers");
    const char *nip = strstr(registers, "NIP ");
    char *end;
    uint64_t entry;

    g_assert_nonnull(nip);
    entry = g_ascii_strtoull(nip + 4, &end, 16);
    g_assert_true(end != nip + 4);
    g_assert_cmphex(entry, ==, test->reset_entry);

    if (test->oldworld) {
        const char *msr = strstr(registers, "MSR ");
        uint64_t value;

        /* MPC750 User's Manual, table 2-19: only MSR[IP] is set. */
        g_assert_nonnull(msr);
        value = g_ascii_strtoull(msr + 4, &end, 16);
        g_assert_true(end != msr + 4);
        g_assert_cmphex(value, ==, 0x40);
    }
}

static void test_firmware_reset(const void *opaque)
{
    const FirmwareTest *test = opaque;
    const char *machine = test->machine ? test->machine :
                          test->oldworld ? "g3beige" : "mac99";

#ifndef _WIN32
    if (test->reject_entry && g_test_subprocess()) {
        qtest_initf("-nodefaults -M %s%s -bios '%s'", machine,
                    test->machine_options, g_getenv("WHP_TEST_ELF_ENTRY_ROM"));
        g_assert_not_reached();
    }
#endif

    struct {
        Elf32_Ehdr ehdr;
        Elf32_Phdr phdr;
        uint8_t data[0x1000];
    } firmware = {
        .ehdr = {
            .e_ident = {
                [EI_MAG0] = ELFMAG0,
                [EI_MAG1] = ELFMAG1,
                [EI_MAG2] = ELFMAG2,
                [EI_MAG3] = ELFMAG3,
                [EI_CLASS] = ELFCLASS32,
                [EI_DATA] = ELFDATA2MSB,
                [EI_VERSION] = EV_CURRENT,
            },
            .e_type = cpu_to_be16(ET_EXEC),
            .e_machine = cpu_to_be16(EM_PPC),
            .e_version = cpu_to_be32(EV_CURRENT),
            /* An ELF entry is not necessarily a CPU reset entry. */
            .e_entry = cpu_to_be32(0xfff00800),
            .e_phoff = cpu_to_be32(sizeof(Elf32_Ehdr)),
            .e_ehsize = cpu_to_be16(sizeof(Elf32_Ehdr)),
            .e_phentsize = cpu_to_be16(sizeof(Elf32_Phdr)),
            .e_phnum = cpu_to_be16(1),
        },
        .phdr = {
            .p_type = cpu_to_be32(PT_LOAD),
            .p_offset = cpu_to_be32(sizeof(Elf32_Ehdr) + sizeof(Elf32_Phdr)),
            .p_vaddr = cpu_to_be32(0xfff00000),
            .p_paddr = cpu_to_be32(0xfff00000),
            .p_filesz = cpu_to_be32(0x1000),
            /* ELF zero-fill tail must be initialized through the ROM path. */
            .p_memsz = cpu_to_be32(0x2400),
            .p_flags = cpu_to_be32(PF_R | PF_X),
            .p_align = cpu_to_be32(4),
        },
        .data = { 0x12, 0x34, 0x56, 0x78 },
    };
    g_autofree char *path = NULL;
    g_autofree char *log_path = NULL;
    g_autofree char *log = NULL;
    const char *contents;
    size_t size;
    QTestState *qts;
    int fd;
    uint64_t base = test->oldworld && !test->elf ?
                    0xffc00000 : 0xfff00000;

    fd = g_file_open_tmp("qtest-mac99-firmware-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    contents = test->elf ? (const char *)&firmware :
                          (const char *)firmware.data;
    size = test->elf ? sizeof(firmware) : sizeof(firmware.data);
    g_assert_true(g_file_set_contents(path, contents, size, NULL));

#ifndef _WIN32
    if (test->reject_entry) {
        g_setenv("WHP_TEST_ELF_ENTRY_ROM", path, TRUE);
        g_test_trap_subprocess(NULL, 15 * G_TIME_SPAN_SECOND, 0);
        g_unsetenv("WHP_TEST_ELF_ENTRY_ROM");
        unlink(path);
        g_test_trap_assert_failed();
        g_test_trap_assert_stderr("*is not backed by ELF PROM data*");
        return;
    }
#endif

    fd = g_file_open_tmp("qtest-mac99-rom-log-XXXXXX", &log_path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);

    /* qtest leaves the CPU stopped, so no firmware instructions execute. */
    qts = qtest_initf("-nodefaults -M %s%s -bios '%s' "
                      "-d invalid_mem -D '%s'",
                      machine, test->machine_options, path, log_path);
    unlink(path);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x12345678);
    if (test->elf) {
        g_assert_cmphex(qtest_readl(qts, 0xfff01000), ==, 0);
        g_assert_cmphex(qtest_readl(qts, 0xfff023fc), ==, 0);
    }
    check_reset_state(qts, test);
    /* One reset covers the transition; thorough mode checks repetition. */
    for (int i = 0; i < (g_test_slow() ? 3 : 1); i++) {
        qtest_system_reset(qts);
        g_assert_cmphex(qtest_readl(qts, base), ==, 0x12345678);
        check_reset_state(qts, test);
    }
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(log_path, &log, NULL, NULL));
    unlink(log_path);
    /* A zeroed backing allocation alone cannot detect rejected writes. */
    g_assert_null(strstr(log, test->oldworld ? "region 'ppc_heathrow.bios'" :
                         "region 'ppc_core99.bios'"));
}

#ifndef _WIN32
static void test_wrong_endian(const void *opaque)
{
    const char *machine = opaque;

    if (g_test_subprocess()) {
        qtest_initf("-nodefaults -M %s -bios '%s'", machine,
                    g_getenv("WHP_TEST_WRONG_ENDIAN_ROM"));
        g_assert_not_reached();
    }

    /* Recognizable ELF, but with the wrong byte order for OpenBIOS. */
    const uint8_t image[64] = {
        [EI_MAG0] = ELFMAG0, [EI_MAG1] = ELFMAG1,
        [EI_MAG2] = ELFMAG2, [EI_MAG3] = ELFMAG3,
        [EI_CLASS] = ELFCLASS32, [EI_DATA] = ELFDATA2LSB,
        [EI_VERSION] = EV_CURRENT,
    };
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qtest-oldworld-elf-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)image,
                                      sizeof(image), NULL));
    g_setenv("WHP_TEST_WRONG_ENDIAN_ROM", path, TRUE);
    g_test_trap_subprocess(NULL, 15 * G_TIME_SPAN_SECOND, 0);
    g_unsetenv("WHP_TEST_WRONG_ENDIAN_ROM");
    unlink(path);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*is not a loadable ELF image:*");
}

static void test_segment_range(const void *opaque)
{
    const char *machine = opaque;

    if (g_test_subprocess()) {
        qtest_initf("-nodefaults -M %s -bios '%s'", machine,
                    g_getenv("WHP_TEST_SPARSE_ROM"));
        g_assert_not_reached();
    }

    /* Small total size, but the second segment extends beyond 4 GiB. */
    struct {
        Elf32_Ehdr ehdr;
        Elf32_Phdr phdr[2];
        uint8_t data[64];
    } image = {
        .ehdr = {
            .e_ident = {
                [EI_MAG0] = ELFMAG0, [EI_MAG1] = ELFMAG1,
                [EI_MAG2] = ELFMAG2, [EI_MAG3] = ELFMAG3,
                [EI_CLASS] = ELFCLASS32, [EI_DATA] = ELFDATA2MSB,
                [EI_VERSION] = EV_CURRENT,
            },
            .e_type = cpu_to_be16(ET_EXEC),
            .e_machine = cpu_to_be16(EM_PPC),
            .e_version = cpu_to_be32(EV_CURRENT),
            .e_entry = cpu_to_be32(0xfff00000),
            .e_phoff = cpu_to_be32(sizeof(Elf32_Ehdr)),
            .e_ehsize = cpu_to_be16(sizeof(Elf32_Ehdr)),
            .e_phentsize = cpu_to_be16(sizeof(Elf32_Phdr)),
            .e_phnum = cpu_to_be16(2),
        },
        .phdr = {
            {
                .p_type = cpu_to_be32(PT_LOAD),
                .p_offset = cpu_to_be32(sizeof(Elf32_Ehdr) +
                                        2 * sizeof(Elf32_Phdr)),
                .p_vaddr = cpu_to_be32(0xfff00000),
                .p_paddr = cpu_to_be32(0xfff00000),
                .p_filesz = cpu_to_be32(32),
                .p_memsz = cpu_to_be32(32),
                .p_flags = cpu_to_be32(PF_R | PF_X),
                .p_align = cpu_to_be32(4),
            }, {
                .p_type = cpu_to_be32(PT_LOAD),
                .p_offset = cpu_to_be32(sizeof(Elf32_Ehdr) +
                                        2 * sizeof(Elf32_Phdr) + 32),
                .p_vaddr = cpu_to_be32(0xfffffff0),
                .p_paddr = cpu_to_be32(0xfffffff0),
                .p_filesz = cpu_to_be32(32),
                .p_memsz = cpu_to_be32(32),
                .p_flags = cpu_to_be32(PF_R),
                .p_align = cpu_to_be32(4),
            },
        },
        .data = { 1 },
    };
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qtest-oldworld-range-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)&image,
                                      sizeof(image), NULL));
    g_setenv("WHP_TEST_SPARSE_ROM", path, TRUE);
    g_test_trap_subprocess(NULL, 15 * G_TIME_SPAN_SECOND, 0);
    g_unsetenv("WHP_TEST_SPARSE_ROM");
    unlink(path);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*maps outside the * PROM window*");
}

static void test_mac99_invalid_raw_entry(const void *opaque)
{
    const char *entry = opaque;
    uint8_t image[0x200] = { 1 };
    g_autofree char *path = NULL;
    int fd;

    if (g_test_subprocess()) {
        qtest_initf("-nodefaults -M mac99,firmware-entry=%s -bios '%s'",
                    entry, g_getenv("WHP_TEST_RAW_ENTRY_ROM"));
        g_assert_not_reached();
    }

    fd = g_file_open_tmp("qtest-mac99-entry-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)image,
                                      sizeof(image), NULL));
    g_setenv("WHP_TEST_RAW_ENTRY_ROM", path, TRUE);
    g_test_trap_subprocess(NULL, 15 * G_TIME_SPAN_SECOND, 0);
    g_unsetenv("WHP_TEST_RAW_ENTRY_ROM");
    unlink(path);
    g_test_trap_assert_failed();
    if (strcmp(entry, "0xfff00101") == 0) {
        g_test_trap_assert_stderr("*is not instruction-aligned*");
    } else {
        g_test_trap_assert_stderr("*is not backed by raw PROM data*");
    }
}
#endif

/* Run real guest SPR instructions on an MPC7400, without OpenBIOS. */
static void test_mac99_7400_l2cr(void)
{
    static const uint32_t code[] = {
        0x7cf9faa6, /* mfspr r7,L2CR */
        0x90e04000, /* stw r7,0x4000(0): reset */
        0x3cc03220, /* lis r6,0x3220: L2 configuration and invalidate */
        0x60c600ff, /* ori r6,r6,0xff: reserved bits and L2IP */
        0x7cd9fba6, /* mtspr L2CR,r6 */
        0x7cf9faa6, /* mfspr r7,L2CR */
        0x90e04004, /* stw r7,0x4004(0): invalidate readback */
        0x3cc0b200, /* lis r6,0xb200: enable L2 */
        0x7cd9fba6, /* mtspr L2CR,r6 */
        0x60c60800, /* ori r6,r6,0x800: hardware flush */
        0x7cd9fba6, /* mtspr L2CR,r6 */
        0x7cf9faa6, /* mfspr r7,L2CR */
        0x90e04008, /* stw r7,0x4008(0): flush readback */
        0x3900005a, /* li r8,0x5a */
        0x9100400c, /* stw r8,0x400c(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[16];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-7400-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));

    qts = qtest_initf("-M mac99 -cpu 7400 -nodefaults -accel tcg -bios '%s'",
                     path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 12) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 12), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x32200000);
    g_assert_cmphex(ldl_be_p(results + 8), ==, 0xb2000000);
    qtest_quit(qts);
    unlink(path);
}

/* A warm reset must clear BATs even when the previous guest enabled them. */
static void test_7400_bat_reset(gconstpointer opaque)
{
    const char *machine = opaque;
    static const uint32_t code[] = {
        0x7cf082a6, /* mfspr r7,IBAT0U */
        0x90e04000, /* stw r7,0x4000(0) */
        0x7cf182a6, /* mfspr r7,IBAT0L */
        0x90e04004, /* stw r7,0x4004(0) */
        0x7cf882a6, /* mfspr r7,DBAT0U */
        0x90e04008, /* stw r7,0x4008(0) */
        0x7cf982a6, /* mfspr r7,DBAT0L */
        0x90e0400c, /* stw r7,0x400c(0) */
        0x3cc00010, /* lis r6,0x10: physical address 0x00100000 */
        0x60c60002, /* ori r6,r6,2: read/write */
        0x7cd183a6, /* mtspr IBAT0L,r6 */
        0x7cd983a6, /* mtspr DBAT0L,r6 */
        0x3cc04000, /* lis r6,0x4000: effective address 0x40000000 */
        0x60c60002, /* ori r6,r6,2: valid in supervisor state */
        0x7cd083a6, /* mtspr IBAT0U,r6 */
        0x7cd883a6, /* mtspr DBAT0U,r6 */
        0x7cf082a6, /* mfspr r7,IBAT0U */
        0x90e04010, /* stw r7,0x4010(0): verify write */
        0x7cf882a6, /* mfspr r7,DBAT0U */
        0x90e04014, /* stw r7,0x4014(0): verify write */
        0x80e04018, /* lwz r7,0x4018(0) */
        0x38e70001, /* addi r7,r7,1 */
        0x90e04018, /* stw r7,0x4018(0): increment boot count */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    uint8_t results[28];
    g_autofree char *path = NULL;
    g_autofree char *quoted = NULL;
    QTestState *qts;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }
    for (size_t i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-bat-reset-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    quoted = g_shell_quote(path);
    qts = qtest_initf("-M %s -cpu 7400 -nodefaults -accel tcg -bios %s",
                     machine, quoted);
    unlink(path);

    for (unsigned boot = 0; boot < 2; boot++) {
        int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

        do {
            qtest_memread(qts, 0x4000, results, sizeof(results));
            if (ldl_be_p(results + 24) == boot + 1) {
                break;
            }
            g_usleep(1000);
        } while (g_get_monotonic_time() < deadline);

        g_assert_cmphex(ldl_be_p(results + 24), ==, boot + 1);
        for (unsigned i = 0; i < 16; i += 4) {
            g_assert_cmphex(ldl_be_p(results + i), ==, 0);
        }
        g_assert_cmphex(ldl_be_p(results + 16), ==, 0x40000002);
        g_assert_cmphex(ldl_be_p(results + 20), ==, 0x40000002);

        if (boot == 0) {
            qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");
            qtest_system_reset(qts);
            qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
        }
    }
    qtest_quit(qts);
}

/* Check the board-specific read-only MPC7400 PLL straps across reset. */
static void test_mac99_7400_hid1(gconstpointer opaque)
{
    const char *machine = opaque;
    uint32_t expected = !strcmp(machine, "powermac3_1") ? 0x70000000 : 0;
    static const uint32_t code[] = {
        0x7cf1faa6, /* mfspr r7,HID1 */
        0x90e04000, /* stw r7,0x4000(0) */
        0x38c0ffff, /* li r6,-1 */
        0x7cd1fba6, /* mtspr HID1,r6: read-only */
        0x7cf1faa6, /* mfspr r7,HID1 */
        0x90e04004, /* stw r7,0x4004(0) */
        0x3900005a, /* li r8,0x5a */
        0x91004008, /* stw r8,0x4008(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[12];
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-hid1-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M %s -cpu 7400 -nodefaults -accel tcg -bios '%s'",
                     machine, path);
    for (unsigned pass = 0; pass < 2; pass++) {
        int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

        do {
            qtest_memread(qts, 0x4000, results, sizeof(results));
            if (ldl_be_p(results + 8) == 0x5a) {
                break;
            }
            g_usleep(1000);
        } while (g_get_monotonic_time() < deadline);
        g_assert_cmphex(ldl_be_p(results + 8), ==, 0x5a);
        g_assert_cmphex(ldl_be_p(results), ==, expected);
        g_assert_cmphex(ldl_be_p(results + 4), ==, expected);
        if (pass == 0) {
            memset(results, 0, sizeof(results));
            qtest_memwrite(qts, 0x4000, results, sizeof(results));
            qtest_system_reset(qts);
        }
    }
    qtest_quit(qts);
    unlink(path);
}

/* MPC7400 HID0 reserved bits and conditional flash-invalidate completion. */
static void test_mac99_7400_hid0(gconstpointer opaque)
{
    const char *machine = opaque;
    static const uint32_t code[] = {
        0x7cf0faa6, /* mfspr r7,HID0 */
        0x90e04000, /* stw r7,0x4000(0) */
        0x38c0ffff, /* li r6,-1 */
        0x7cd0fba6, /* mtspr HID0,r6 */
        0x7cf0faa6, /* mfspr r7,HID0 */
        0x90e04004, /* stw r7,0x4004(0) */
        0x38c00c00, /* li r6,0xc00: both caches disabled */
        0x7cd0fba6, /* mtspr HID0,r6 */
        0x7cf0faa6, /* mfspr r7,HID0 */
        0x90e04008, /* stw r7,0x4008(0) */
        0x38c04c00, /* li r6,0x4c00: DCE only */
        0x7cd0fba6, /* mtspr HID0,r6 */
        0x7cf0faa6, /* mfspr r7,HID0 */
        0x90e0400c, /* stw r7,0x400c(0) */
        0x38c00000, /* li r6,0 */
        0x60c68c00, /* ori r6,r6,0x8c00: ICE only */
        0x7cd0fba6, /* mtspr HID0,r6 */
        0x7cf0faa6, /* mfspr r7,HID0 */
        0x90e04010, /* stw r7,0x4010(0) */
        0x38c00000, /* li r6,0 */
        0x60c6cc00, /* ori r6,r6,0xcc00: both enabled */
        0x7cd0fba6, /* mtspr HID0,r6 */
        0x7cf0faa6, /* mfspr r7,HID0 */
        0x90e04014, /* stw r7,0x4014(0) */
        0x3900005a, /* li r8,0x5a */
        0x91004018, /* stw r8,0x4018(0): done */
        0x48000000, /* b . */
    };
    static const uint32_t expected[] = {
        0, 0xbbfdf3e7, 0xc00, 0x4800, 0x8400, 0xc000, 0x5a,
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[sizeof(expected)];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-hid0-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M %s -cpu 7400 -nodefaults -accel tcg -bios '%s'",
                     machine, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 24) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    for (unsigned i = 0; i < ARRAY_SIZE(expected); i++) {
        g_assert_cmphex(ldl_be_p(results + i * 4), ==, expected[i]);
    }
    qtest_quit(qts);
    unlink(path);
}

/* Exercise SIAR and its read-only alias using real guest instructions. */
static void test_mac99_74xx_siar(gconstpointer opaque)
{
    const char *cpu = opaque;
    static const uint32_t code[] = {
        0x3cc01234, /* lis r6,0x1234 */
        0x60c65678, /* ori r6,r6,0x5678 */
        0x7cdbeba6, /* mtspr 955,r6 */
        0x7cfbeaa6, /* mfspr r7,955 */
        0x90e04000, /* stw r7,0x4000(0) */
        0x7d0beaa6, /* mfspr r8,939 (USIAR) */
        0x91004004, /* stw r8,0x4004(0) */
        0x38c00000, /* li r6,0 */
        0x7cdbeba6, /* mtspr 955,r6 */
        0x7d0beaa6, /* mfspr r8,939 */
        0x91004008, /* stw r8,0x4008(0) */
        0x3900005a, /* li r8,0x5a */
        0x9100400c, /* stw r8,0x400c(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[16];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-siar-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));

    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 12) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 12), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0x12345678);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x12345678);
    g_assert_cmphex(ldl_be_p(results + 8), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

typedef struct {
    const char *cpu;
    uint32_t mask;
} MMCR1Test;

/* Check selector widths and the UMMCR1 alias with actual guest instructions. */
static void test_mac99_74xx_mmcr1(gconstpointer opaque)
{
    const MMCR1Test *test = opaque;
    static const uint32_t code[] = {
        0x38c0ffff, /* li r6,-1 */
        0x7cdceba6, /* mtspr 956,r6 */
        0x7cfceaa6, /* mfspr r7,956 */
        0x90e04000, /* stw r7,0x4000(0) */
        0x7d0ceaa6, /* mfspr r8,940 (UMMCR1) */
        0x91004004, /* stw r8,0x4004(0) */
        0x3cc0a5a5, /* lis r6,0xa5a5 */
        0x60c6a5a5, /* ori r6,r6,0xa5a5 */
        0x7cdceba6, /* mtspr 956,r6 */
        0x7cfceaa6, /* mfspr r7,956 */
        0x90e04008, /* stw r7,0x4008(0) */
        0x7d0ceaa6, /* mfspr r8,940 */
        0x9100400c, /* stw r8,0x400c(0) */
        0x38c007ff, /* li r6,0x7ff: reserved bits on both models */
        0x7cdceba6, /* mtspr 956,r6 */
        0x7d0ceaa6, /* mfspr r8,940 */
        0x91004010, /* stw r8,0x4010(0) */
        0x3900005a, /* li r8,0x5a */
        0x91004014, /* stw r8,0x4014(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[24];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-mmcr1-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));

    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     test->cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 20) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 20), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, test->mask);
    g_assert_cmphex(ldl_be_p(results + 4), ==, test->mask);
    g_assert_cmphex(ldl_be_p(results + 8), ==, 0xa5a5a5a5 & test->mask);
    g_assert_cmphex(ldl_be_p(results + 12), ==, 0xa5a5a5a5 & test->mask);
    g_assert_cmphex(ldl_be_p(results + 16), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

/* The 7400/7410 ignore documented compatibility writes in supervisor mode. */
static void test_mac99_74xx_boot_spr(gconstpointer opaque)
{
    const char *cpu = opaque;
    static const uint32_t code[] = {
        0x7cff42a6, /* mfspr r7,PVR */
        0x90e04000, /* stw r7,0x4000(0) */
        0x7d11faa6, /* mfspr r8,HID1 */
        0x91004004, /* stw r8,0x4004(0) */
        0x38c0ffff, /* li r6,-1 */
        0x7cdf43a6, /* mtspr PVR,r6 */
        0x7cd1fba6, /* mtspr HID1,r6 */
        0x7cdfeba6, /* mtspr SDA,r6 */
        0x7ccfeba6, /* mtspr USDA,r6 */
        0x7cff42a6, /* mfspr r7,PVR */
        0x90e04008, /* stw r7,0x4008(0) */
        0x7d11faa6, /* mfspr r8,HID1 */
        0x9100400c, /* stw r8,0x400c(0) */
        0x3900005a, /* li r8,0x5a */
        0x91004010, /* stw r8,0x4010(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[20];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-boot-spr-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));

    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 16) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 16), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results) >> 16, ==,
                    !strcmp(cpu, "7400") ? 0x000c : 0x800c);
    g_assert_cmphex(ldl_be_p(results + 8), ==, ldl_be_p(results));
    g_assert_cmphex(ldl_be_p(results + 12), ==, ldl_be_p(results + 4));
    qtest_quit(qts);
    unlink(path);
}

/* MSSCR0 flush requests must not leave the guest polling forever. */
static void test_mac99_74xx_msscr0(gconstpointer opaque)
{
    const char *cpu = opaque;
    static const uint32_t code[] = {
        0x7cf6faa6, /* mfspr r7,1014 */
        0x90e04000, /* stw r7,0x4000(0): initial straps */
        0x3cc08000, /* lis r6,0x8000: SHDEN */
        0x60c60001, /* ori r6,r6,1: reserved bit */
        0x7cd6fba6, /* mtspr 1014,r6 */
        0x7c0004ac, /* sync */
        0x7cf6faa6, /* mfspr r7,1014 */
        0x90e04004, /* stw r7,0x4004(0) */
        0x3cc0c0ff, /* lis r6,0xc0ff: controls, flush, straps, reserved */
        0x60c6ffff, /* ori r6,r6,0xffff */
        0x7cd6fba6, /* mtspr 1014,r6 */
        0x7c0004ac, /* sync */
        0x7cf6faa6, /* mfspr r7,1014 */
        0x90e04008, /* stw r7,0x4008(0) */
        0x74e80080, /* andis. r8,r7,0x80: DL1HWF */
        0x4082fff4, /* bne back to mfspr while flush is busy */
        0x38c00000, /* li r6,0 */
        0x7cd6fba6, /* mtspr 1014,r6 */
        0x7c0004ac, /* sync */
        0x7cf6faa6, /* mfspr r7,1014 */
        0x90e0400c, /* stw r7,0x400c(0) */
        0x3900005a, /* li r8,0x5a */
        0x91004010, /* stw r8,0x4010(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[20];
    uint32_t straps;
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-msscr0-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 16) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 16), ==, 0x5a);
    straps = ldl_be_p(results) & 0x00300000;
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x80000000 | straps);
    g_assert_cmphex(ldl_be_p(results + 8), ==, 0xc0000000 | straps);
    g_assert_cmphex(ldl_be_p(results + 12), ==, straps);
    qtest_quit(qts);
    unlink(path);
}

typedef struct {
    const char *cpu;
    uint32_t ip;
} SPR0Test;

/* Reproduce the paired MQ probes, with a minimal program exception handler. */
static void test_mac99_74xx_spr0(gconstpointer opaque)
{
    const SPR0Test *test = opaque;
    uint32_t code[] = {
        0x38a01000 | test->ip, /* li r5,MSR[ME|IP] */
        0x7ca00124, /* mtmsr r5 */
        0x4c00012c, /* isync */
        0x7d0000a6, /* mfmsr r8 */
        0x91004028, /* stw r8,0x4028(0): ME set */
        0x38a00000 | test->ip, /* li r5,MSR[IP] */
        0x7ca00124, /* mtmsr r5 */
        0x4c00012c, /* isync */
        0x7d0000a6, /* mfmsr r8 */
        0x9100402c, /* stw r8,0x402c(0): ME clear */
        0x38a01002 | test->ip, /* li r5,MSR[ME|RI|IP] */
        0x7ca00124, /* mtmsr r5 */
        0x4c00012c, /* isync */
        0x39404000, /* li r10,0x4000: exception log */
        0x38c01234, /* li r6,0x1234 */
        0x38e05678, /* li r7,0x5678 */
        0x7cc003a6, /* mtspr 0,r6: must trap */
        0x60000000, /* nop */
        0x7ce002a6, /* mfspr r7,0: must trap */
        0x90e04018, /* stw r7,0x4018(0): unchanged destination */
        0x90c0401c, /* stw r6,0x401c(0): unchanged source */
        0x7d0000a6, /* mfmsr r8 */
        0x91004020, /* stw r8,0x4020(0): restored MSR */
        0x3900005a, /* li r8,0x5a */
        0x91004024, /* stw r8,0x4024(0): done */
        0x48000000, /* b . */
    };
    static const uint32_t handler[] = {
        0x7d7a02a6, /* mfspr r11,SRR0 */
        0x916a0000, /* stw r11,0(r10) */
        0x7d9b02a6, /* mfspr r12,SRR1 */
        0x918a0004, /* stw r12,4(r10) */
        0x7d2000a6, /* mfmsr r9 */
        0x912a0008, /* stw r9,8(r10) */
        0x394a000c, /* addi r10,r10,12 */
        0x396b0004, /* addi r11,r11,4: skip faulting instruction */
        0x7d7a03a6, /* mtspr SRR0,r11 */
        0x4c000064, /* rfi */
    };
    uint32_t rom[0x700 / sizeof(uint32_t) + ARRAY_SIZE(handler)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[48];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned k = 0; k < ARRAY_SIZE(code); k++) {
        rom[0x100 / sizeof(uint32_t) + k] = cpu_to_be32(code[k]);
    }
    for (unsigned k = 0; k < ARRAY_SIZE(handler); k++) {
        rom[0x700 / sizeof(uint32_t) + k] = cpu_to_be32(handler[k]);
    }
    fd = g_file_open_tmp("qtest-mac99-spr0-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));

    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -S -bios '%s'",
                     test->cpu, path);
    /* The low vector has the same handler as the high PROM vector. */
    qtest_memwrite(qts, 0x700, &rom[0x700 / sizeof(uint32_t)],
                   sizeof(handler));
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");

    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 36) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 36), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0xfff00140);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x00081002 | test->ip);
    g_assert_cmphex(ldl_be_p(results + 8), ==, 0x1000 | test->ip);
    g_assert_cmphex(ldl_be_p(results + 12), ==, 0xfff00148);
    g_assert_cmphex(ldl_be_p(results + 16), ==, 0x00081002 | test->ip);
    g_assert_cmphex(ldl_be_p(results + 20), ==, 0x1000 | test->ip);
    g_assert_cmphex(ldl_be_p(results + 24), ==, 0x5678);
    g_assert_cmphex(ldl_be_p(results + 28), ==, 0x1234);
    g_assert_cmphex(ldl_be_p(results + 32), ==, 0x1002 | test->ip);
    g_assert_cmphex(ldl_be_p(results + 40), ==, 0x1000 | test->ip);
    g_assert_cmphex(ldl_be_p(results + 44), ==, test->ip);
    qtest_quit(qts);
    unlink(path);
}

/* Check that pending DEC is delivered at the instruction after mtmsr. */
static void test_mac99_74xx_mtmsr_ee(gconstpointer opaque)
{
    const char *cpu = opaque;
    static const uint32_t code[] = {
        0x38a01040, /* li r5,MSR[ME|IP] */
        0x7ca00124, /* mtmsr r5: EE off */
        0x4c00012c, /* isync */
        0x3cc07fff, /* lis r6,0x7fff: positive DEC */
        0x39000000, /* li r8,0 */
        0x7cd603a6, /* mtspr DEC,r6 */
        0x38c0ffff, /* li r6,-1 */
        0x7cd603a6, /* mtspr DEC,r6: raise pending edge with EE off */
        0x7cf602a6, /* mfspr r7,DEC */
        0x2c070000, /* cmpwi r7,0 */
        0x4080fff8, /* bge back to mfspr until DEC negative */
        0x38a01042, /* li r5,MSR[ME|IP|RI] */
        0x60a58000, /* ori r5,r5,0x8000: EE on */
        0x7ca00124, /* mtmsr r5 */
        0x3900005a, /* li r8,0x5a: must not execute before handler */
        0x9100400c, /* stw r8,0x400c(0): done */
        0x48000000, /* b . */
    };
    static const uint32_t handler[] = {
        0x7d7a02a6, /* mfspr r11,SRR0 */
        0x91604000, /* stw r11,0x4000(0) */
        0x7d9b02a6, /* mfspr r12,SRR1 */
        0x91804004, /* stw r12,0x4004(0) */
        0x91004008, /* stw r8,0x4008(0): interrupted value */
        0x39801042, /* li r12,MSR[ME|IP|RI]: mask further DEC */
        0x7d9b03a6, /* mtspr SRR1,r12 */
        0x4c000064, /* rfi */
    };
    uint32_t rom[0x900 / sizeof(uint32_t) + ARRAY_SIZE(handler)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[16];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    for (unsigned i = 0; i < ARRAY_SIZE(handler); i++) {
        rom[0x900 / sizeof(uint32_t) + i] = cpu_to_be32(handler[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-mtmsr-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 12) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 12), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0xfff00138);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x9042);
    g_assert_cmphex(ldl_be_p(results + 8), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

/* SRR1 exception information must not change interrupt endianness. */
static void test_mac99_74xx_rfi_ile(gconstpointer opaque)
{
    const char *cpu = opaque;
    static const uint32_t code[] = {
        0x38a01040, /* li r5,MSR[ME|IP] */
        0x7ca00124, /* mtmsr r5: ILE clear */
        0x4c00012c, /* isync */
        0x3cc0020f, /* lis r6,0x020f: VEC and exception information */
        0x60c61042, /* ori r6,r6,0x1042: ME|IP|RI */
        0x7cdb03a6, /* mtspr SRR1,r6 */
        0x3ce0fff0, /* lis r7,0xfff0 */
        0x60e7012f, /* ori r7,r7,return1+3 */
        0x7cfa03a6, /* mtspr SRR0,r7 */
        0x4c000064, /* rfi */
        0x48000000, /* b .: must not fall through */
        0x7d0000a6, /* return1: mfmsr r8 */
        0x91004000, /* stw r8,0x4000(0) */
        0x3ca00001, /* lis r5,1: ILE */
        0x60a51040, /* ori r5,r5,0x1040 */
        0x7ca00124, /* mtmsr r5: ILE set, LE clear */
        0x4c00012c, /* isync */
        0x38c01042, /* li r6,ME|IP|RI, ILE absent */
        0x7cdb03a6, /* mtspr SRR1,r6 */
        0x3ce0fff0, /* lis r7,0xfff0 */
        0x60e70161, /* ori r7,r7,return2+1 */
        0x7cfa03a6, /* mtspr SRR0,r7 */
        0x4c000064, /* rfi */
        0x48000000, /* b .: must not fall through */
        0x7d0000a6, /* return2: mfmsr r8 */
        0x91004004, /* stw r8,0x4004(0) */
        0x38a01040, /* li r5,ME|IP */
        0x7ca00124, /* mtmsr r5: restore ILE clear */
        0x4c00012c, /* isync */
        0x3900005a, /* li r8,0x5a */
        0x91004008, /* stw r8,0x4008(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[12];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-rfi-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 8) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 8), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0x02001042);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x00011042);
    qtest_quit(qts);
    unlink(path);
}

/* Reuse and replace translated RAM code across supervisor/user isync. */
static void test_mac99_74xx_isync(gconstpointer opaque)
{
    const char *cpu = opaque;
    static const uint32_t code[] = {
        0x38a01040, /* li r5,ME|IP */
        0x7ca00124, /* mtmsr r5 */
        0x4c00012c, /* isync */
        0x39205000, /* li r9,0x5000: RAM code */
        0x3cc03860, /* lis r6,0x3860: li r3,imm */
        0x60c61111, /* ori r6,r6,0x1111 */
        0x90c90000, /* stw r6,0(r9) */
        0x3cc04e80, /* lis r6,0x4e80 */
        0x60c60020, /* ori r6,r6,0x20: blr */
        0x90c90004, /* stw r6,4(r9) */
        0x7c00486c, /* dcbst 0,r9 */
        0x7c0004ac, /* sync */
        0x7c004fac, /* icbi 0,r9 */
        0x4c00012c, /* isync */
        0x7d2903a6, /* mtctr r9 */
        0x4e800421, /* bctrl */
        0x90604000, /* stw r3,0x4000(0): initial translation */
        0x38a05040, /* li r5,ME|PR|IP */
        0x7ca00124, /* mtmsr r5: enter problem state */
        0x4c00012c, /* isync: user mode */
        0x7d2903a6, /* mtctr r9 */
        0x4e800421, /* bctrl: warm user-mode translation */
        0x9060400c, /* stw r3,0x400c(0): old user translation */
        0x3cc03860, /* lis r6,0x3860 */
        0x60c62222, /* ori r6,r6,0x2222 */
        0x90c90000, /* stw r6,0(r9): replace instruction */
        0x7c00486c, /* dcbst 0,r9 */
        0x7c0004ac, /* sync */
        0x7c004fac, /* icbi 0,r9 */
        0x4c00012c, /* isync: user mode */
        0x7d2903a6, /* mtctr r9 */
        0x4e800421, /* bctrl */
        0x90604004, /* stw r3,0x4004(0): new translation */
        0x3900005a, /* li r8,0x5a */
        0x91004008, /* stw r8,0x4008(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[16];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-mac99-isync-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M mac99 -cpu %s -nodefaults -accel tcg -bios '%s'",
                     cpu, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 8) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 8), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0x1111);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x2222);
    g_assert_cmphex(ldl_be_p(results + 12), ==, 0x1111);
    qtest_quit(qts);
    unlink(path);
}

/* Exercise real TCG MMIO, not host-side QTest register writes. */
static void test_sawtooth_eieio(gconstpointer opaque)
{
    const char *via = opaque;
    static const uint32_t code[] = {
        0x38a01040, /* li r5,0x1040 */
        0x7ca00124, /* mtmsr r5 */
        0x4c00012c, /* isync */
        0x3d20f280, /* lis r9,0xf280 */
        0x3d40f2c0, /* lis r10,0xf2c0 */
        0x3d60f2c0, /* lis r11,0xf2c0 */
        0x616b0004, /* ori r11,r11,0x4 */
        0x3cc00000, /* lis r6,0x0 */
        0x60c62000, /* ori r6,r6,0x2000 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x7ce0542c, /* lwbrx r7,0,r10 */
        0x90e04000, /* stw r7,0x4000(0) */
        0x7c0006ac, /* eieio */
        0x3cc00000, /* lis r6,0x0 */
        0x60c62018, /* ori r6,r6,0x2018 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x3cc00001, /* lis r6,0x1 */
        0x60c60100, /* ori r6,r6,0x100 */
        0x7cc0552c, /* stwbrx r6,0,r10 */
        0x7c0006ac, /* eieio */
        0x3cc00000, /* lis r6,0x0 */
        0x60c62020, /* ori r6,r6,0x2020 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x3cc08000, /* lis r6,0x8000 */
        0x60c68000, /* ori r6,r6,0x8000 */
        0x7cc0552c, /* stwbrx r6,0,r10 */
        0x7c0006ac, /* eieio */
        0x3cc00000, /* lis r6,0x0 */
        0x60c62000, /* ori r6,r6,0x2000 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x38c00006, /* li r6,0x6 */
        0x7cc05f2c, /* sthbrx r6,0,r11 */
        0x7c0006ac, /* eieio */
        0x3cc00001, /* lis r6,0x1 */
        0x60c63801, /* ori r6,r6,0x3801 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x7ce0542c, /* lwbrx r7,0,r10 */
        0x90e04004, /* stw r7,0x4004(0) */
        0x7c0006ac, /* eieio */
        0x3cc00001, /* lis r6,0x1 */
        0x60c63811, /* ori r6,r6,0x3811 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x3cc08000, /* lis r6,0x8000 */
        0x7cc0552c, /* stwbrx r6,0,r10 */
        0x7c0006ac, /* eieio */
        0x7ce0542c, /* lwbrx r7,0,r10 */
        0x90e04008, /* stw r7,0x4008(0) */
        0x7c0006ac, /* eieio */
        0x3cc00001, /* lis r6,0x1 */
        0x60c63801, /* ori r6,r6,0x3801 */
        0x7cc04d2c, /* stwbrx r6,0,r9 */
        0x7c0006ac, /* eieio */
        0x38c00006, /* li r6,0x6 */
        0x7cc05f2c, /* sthbrx r6,0,r11 */
        0x7c0006ac, /* eieio */
        0x3d808001, /* lis r12,0x8001 */
        0x618c6000, /* ori r12,r12,0x6000 */
        0x38c00000, /* li r6,0x0 */
        0x98cc0600, /* stb r6,0x600(r12) */
        0x7c0006ac, /* eieio */
        0x38c000a5, /* li r6,0xa5 */
        0x98cc1e00, /* stb r6,0x1e00(r12) */
        0x7c0006ac, /* eieio */
        0x38c000ff, /* li r6,0xff */
        0x98cc0600, /* stb r6,0x600(r12) */
        0x7c0006ac, /* eieio */
        0x88ec1e00, /* lbz r7,0x1e00(r12) */
        0x90e0400c, /* stw r7,0x400c(0) */
        0x38c0003c, /* li r6,0x3c */
        0x98cc1e00, /* stb r6,0x1e00(r12) */
        0x7c0006ac, /* eieio */
        0x88ec1e00, /* lbz r7,0x1e00(r12) */
        0x90e04010, /* stw r7,0x4010(0) */
        0x7c0006ac, /* eieio */
        0x3900005a, /* li r8,0x5a */
        0x91004014, /* stw r8,0x4014(0): done */
        0x48000000, /* b . */
    };
    uint32_t rom[0x100 / sizeof(uint32_t) + ARRAY_SIZE(code)] = { 0 };
    g_autofree char *path = NULL;
    QTestState *qts;
    uint8_t results[24];
    int64_t deadline;
    int fd;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("TCG is unavailable");
        return;
    }

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        rom[0x100 / sizeof(uint32_t) + i] = cpu_to_be32(code[i]);
    }
    fd = g_file_open_tmp("qtest-sawtooth-eieio-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(path, (const char *)rom, sizeof(rom),
                                      NULL));
    qts = qtest_initf("-M powermac3_1,via=%s -cpu 7400 -nodefaults "
                     "-accel tcg -bios '%s'", via, path);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        qtest_memread(qts, 0x4000, results, sizeof(results));
        if (ldl_be_p(results + 20) == 0x5a) {
            break;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmphex(ldl_be_p(results + 20), ==, 0x5a);
    g_assert_cmphex(ldl_be_p(results), ==, 0x00261011);
    g_assert_cmphex(ldl_be_p(results + 4), ==, 0x0022106b);
    g_assert_cmphex(ldl_be_p(results + 8) & ~0xfU, ==, 0x80000000);
    g_assert_cmphex(ldl_be_p(results + 12), ==, 0xa5);
    g_assert_cmphex(ldl_be_p(results + 16), ==, 0x3c);
    qtest_quit(qts);
    unlink(path);
}

int main(int argc, char **argv)
{
    static const SPR0Test spr0_7400_low = { "7400", 0 };
    static const SPR0Test spr0_7400_high = { "7400", 0x40 };
    static const SPR0Test spr0_7410_low = { "7410", 0 };
    static const SPR0Test spr0_7410_high = { "7410", 0x40 };
    static const MMCR1Test mmcr1_7400 = { "7400", 0xffc00000 };
    static const MMCR1Test mmcr1_7410 = { "7410", 0xffc00000 };
    static const MMCR1Test mmcr1_7450 = { "7450", 0xfffff800 };
    static const FirmwareTest elf_default = {
        .elf = true, .machine_options = "", .reset_entry = 0xfff00100,
    };
    static const FirmwareTest raw_default = {
        .machine_options = "", .reset_entry = 0xfff00100,
    };
    static const FirmwareTest elf_override = {
        .elf = true, .machine_options = ",firmware-entry=0xfff00200",
        .reset_entry = 0xfff00200,
    };
    static const FirmwareTest raw_override = {
        .machine_options = ",firmware-entry=0xfff00200",
        .reset_entry = 0xfff00200,
    };

#ifndef _WIN32
    static const FirmwareTest elf_zero_fill = {
        .elf = true, .machine_options = ",firmware-entry=0xfff01000",
        .reject_entry = true,
    };
    static const FirmwareTest sawtooth_elf_gap = {
        .elf = true, .machine_options = ",firmware-entry=0xfff03000",
        .machine = "powermac3_1", .reject_entry = true,
    };
#endif

    static const FirmwareTest oldworld_elf = {
        .elf = true, .machine_options = "", .oldworld = true,
        .reset_entry = 0xfff00100,
    };
    static const FirmwareTest oldworld_raw = {
        .machine_options = "", .oldworld = true,
        .reset_entry = 0xfff00100,
    };

    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("g3beige")) {
        qtest_add_data_func("g3beige/firmware/elf", &oldworld_elf,
                            test_firmware_reset);
        qtest_add_data_func("g3beige/firmware/raw", &oldworld_raw,
                            test_firmware_reset);
#ifndef _WIN32
        qtest_add_data_func("g3beige/firmware/wrong-endian", "g3beige",
                            test_wrong_endian);
        qtest_add_data_func("g3beige/firmware/segment-range", "g3beige",
                            test_segment_range);
#endif
    }
    if (qtest_has_machine("mac99")) {
        qtest_add_data_func("mac99/tcg/7400-bat-reset", "mac99",
                            test_7400_bat_reset);
        qtest_add_func("mac99/tcg/7400-l2cr", test_mac99_7400_l2cr);
        qtest_add_data_func("mac99/tcg/7400-hid1", "mac99",
                            test_mac99_7400_hid1);
        qtest_add_data_func("mac99/tcg/7400-hid0", "mac99",
                            test_mac99_7400_hid0);
        qtest_add_data_func("mac99/tcg/7400-isync", "7400",
                            test_mac99_74xx_isync);
        qtest_add_data_func("mac99/tcg/7410-isync", "7410",
                            test_mac99_74xx_isync);
        qtest_add_data_func("mac99/tcg/7400-rfi-ile", "7400",
                            test_mac99_74xx_rfi_ile);
        qtest_add_data_func("mac99/tcg/7410-rfi-ile", "7410",
                            test_mac99_74xx_rfi_ile);
        qtest_add_data_func("mac99/tcg/7400-mtmsr-ee", "7400",
                            test_mac99_74xx_mtmsr_ee);
        qtest_add_data_func("mac99/tcg/7410-mtmsr-ee", "7410",
                            test_mac99_74xx_mtmsr_ee);
        qtest_add_data_func("mac99/tcg/7400-spr0-low", &spr0_7400_low,
                            test_mac99_74xx_spr0);
        qtest_add_data_func("mac99/tcg/7400-spr0-high", &spr0_7400_high,
                            test_mac99_74xx_spr0);
        qtest_add_data_func("mac99/tcg/7410-spr0-low", &spr0_7410_low,
                            test_mac99_74xx_spr0);
        qtest_add_data_func("mac99/tcg/7410-spr0-high", &spr0_7410_high,
                            test_mac99_74xx_spr0);
        qtest_add_data_func("mac99/tcg/7400-siar", "7400",
                            test_mac99_74xx_siar);
        qtest_add_data_func("mac99/tcg/7410-siar", "7410",
                            test_mac99_74xx_siar);
        qtest_add_data_func("mac99/tcg/7400-mmcr1", &mmcr1_7400,
                            test_mac99_74xx_mmcr1);
        qtest_add_data_func("mac99/tcg/7410-mmcr1", &mmcr1_7410,
                            test_mac99_74xx_mmcr1);
        qtest_add_data_func("mac99/tcg/7450-mmcr1", &mmcr1_7450,
                            test_mac99_74xx_mmcr1);
        qtest_add_data_func("mac99/tcg/7400-boot-spr", "7400",
                            test_mac99_74xx_boot_spr);
        qtest_add_data_func("mac99/tcg/7410-boot-spr", "7410",
                            test_mac99_74xx_boot_spr);
        qtest_add_data_func("mac99/tcg/7400-msscr0", "7400",
                            test_mac99_74xx_msscr0);
        qtest_add_data_func("mac99/tcg/7410-msscr0", "7410",
                            test_mac99_74xx_msscr0);
        qtest_add_data_func("mac99/firmware/elf-default", &elf_default,
                            test_firmware_reset);
        qtest_add_data_func("mac99/firmware/raw-default", &raw_default,
                            test_firmware_reset);
        qtest_add_data_func("mac99/firmware/elf-override", &elf_override,
                            test_firmware_reset);
        qtest_add_data_func("mac99/firmware/raw-override", &raw_override,
                            test_firmware_reset);
#ifndef _WIN32
        qtest_add_data_func("mac99/firmware/wrong-endian", "mac99",
                            test_wrong_endian);
        qtest_add_data_func("mac99/firmware/segment-range", "mac99",
                            test_segment_range);
        qtest_add_data_func("mac99/firmware/unaligned-entry", "0xfff00101",
                            test_mac99_invalid_raw_entry);
        qtest_add_data_func("mac99/firmware/unbacked-entry", "0xfff00200",
                            test_mac99_invalid_raw_entry);
        qtest_add_data_func("mac99/firmware/elf-zero-fill-entry", &elf_zero_fill,
                            test_firmware_reset);
#endif
    }
    if (qtest_has_machine("powermac3_1")) {
        qtest_add_data_func("powermac3_1/tcg/7400-bat-reset", "powermac3_1",
                            test_7400_bat_reset);
        qtest_add_data_func("powermac3_1/tcg/7400-hid1", "powermac3_1",
                            test_mac99_7400_hid1);
        qtest_add_data_func("powermac3_1/tcg/7400-hid0", "powermac3_1",
                            test_mac99_7400_hid0);
        qtest_add_data_func("powermac3_1/tcg/eieio-pmu", "pmu",
                            test_sawtooth_eieio);
        qtest_add_data_func("powermac3_1/tcg/eieio-cuda", "cuda",
                            test_sawtooth_eieio);
    }
#ifndef _WIN32
    if (qtest_has_machine("powermac3_1")) {
        qtest_add_data_func("powermac3_1/firmware/elf-gap-entry",
                            &sawtooth_elf_gap, test_firmware_reset);
    }
    if (qtest_has_machine("40p")) {
        qtest_add_data_func("40p/firmware/wrong-endian", "40p",
                            test_wrong_endian);
        qtest_add_data_func("40p/firmware/segment-range", "40p",
                            test_segment_range);
    }
#endif
    return g_test_run();
}
