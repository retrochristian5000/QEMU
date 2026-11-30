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
} FirmwareTest;

static void check_reset_entry(QTestState *qts, uint64_t expected)
{
    g_autofree char *registers = qtest_hmp(qts, "info registers");
    const char *nip = strstr(registers, "NIP ");
    char *end;
    uint64_t entry;

    g_assert_nonnull(nip);
    entry = g_ascii_strtoull(nip + 4, &end, 16);
    g_assert_true(end != nip + 4);
    g_assert_cmphex(entry, ==, expected);
}

static void check_oldworld_reset_msr(QTestState *qts)
{
    g_autofree char *registers = qtest_hmp(qts, "info registers");
    const char *msr = strstr(registers, "MSR ");
    char *end;
    uint64_t value;

    /* MPC750 User's Manual, table 2-19: only MSR[IP] is set. */
    g_assert_nonnull(msr);
    value = g_ascii_strtoull(msr + 4, &end, 16);
    g_assert_true(end != msr + 4);
    g_assert_cmphex(value, ==, 0x40);
}

static void test_firmware_reset(const void *opaque)
{
    const FirmwareTest *test = opaque;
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

    fd = g_file_open_tmp("qtest-mac99-rom-log-XXXXXX", &log_path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);

    /* qtest leaves the CPU stopped, so no firmware instructions execute. */
    qts = qtest_initf("-nodefaults -M %s%s -bios '%s' "
                      "-d invalid_mem -D '%s'",
                      test->oldworld ? "g3beige" : "mac99",
                      test->machine_options, path, log_path);
    unlink(path);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x12345678);
    if (test->elf) {
        g_assert_cmphex(qtest_readl(qts, 0xfff01000), ==, 0);
        g_assert_cmphex(qtest_readl(qts, 0xfff023fc), ==, 0);
    }
    check_reset_entry(qts, test->reset_entry);
    if (test->oldworld) {
        check_oldworld_reset_msr(qts);
    }
    for (int i = 0; i < 3; i++) {
        qtest_system_reset(qts);
        g_assert_cmphex(qtest_readl(qts, base), ==, 0x12345678);
        check_reset_entry(qts, test->reset_entry);
        if (test->oldworld) {
            check_oldworld_reset_msr(qts);
        }
    }
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(log_path, &log, NULL, NULL));
    unlink(log_path);
    /* A zeroed backing allocation alone cannot detect rejected writes. */
    g_assert_null(strstr(log, test->oldworld ? "region 'ppc_heathrow.bios'" :
                         "region 'ppc_core99.bios'"));
}

#ifndef _WIN32
static void test_oldworld_wrong_endian(void)
{
    if (g_test_subprocess()) {
        qtest_initf("-nodefaults -M g3beige -bios '%s'",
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

static void test_oldworld_segment_range(void)
{
    if (g_test_subprocess()) {
        qtest_initf("-nodefaults -M g3beige -bios '%s'",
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
    g_test_trap_assert_stderr("*maps outside the OldWorld PROM window*");
}
#endif

int main(int argc, char **argv)
{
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
        qtest_add_func("g3beige/firmware/wrong-endian",
                       test_oldworld_wrong_endian);
        qtest_add_func("g3beige/firmware/segment-range",
                       test_oldworld_segment_range);
#endif
    }
    if (qtest_has_machine("mac99")) {
        qtest_add_data_func("mac99/firmware/elf-default", &elf_default,
                            test_firmware_reset);
        qtest_add_data_func("mac99/firmware/raw-default", &raw_default,
                            test_firmware_reset);
        qtest_add_data_func("mac99/firmware/elf-override", &elf_override,
                            test_firmware_reset);
        qtest_add_data_func("mac99/firmware/raw-override", &raw_override,
                            test_firmware_reset);
    }
    return g_test_run();
}
