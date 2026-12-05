/* SPDX-License-Identifier: Apache-2.0 */
/* Standalone decoder of QEMU runtime records. */
#include <stdbool.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xed-interface.h>

static const struct {
    const char *name;
    xed_chip_enum_t chip;
} pentium_chips[] = {
    { "pentium", XED_CHIP_PENTIUM },
    { "pentium_mmx", XED_CHIP_PENTIUMMMX },
    { "pentiumpro", XED_CHIP_PENTIUMPRO },
    { "pentium2", XED_CHIP_PENTIUM2 },
    { "pentium3", XED_CHIP_PENTIUM3 },
    { "pentium4", XED_CHIP_PENTIUM4 },
};

static const struct {
    const char *name;
    xed_chip_enum_t chip;
} sse_chips[] = {
    { "pentium2", XED_CHIP_PENTIUM2 },
    { "pentium3", XED_CHIP_PENTIUM3 },
    { "pentium4", XED_CHIP_PENTIUM4 },
    { "prescott", XED_CHIP_P4PRESCOTT },
    { "merom", XED_CHIP_MEROM },
    { "penryn", XED_CHIP_PENRYN },
    { "nehalem", XED_CHIP_NEHALEM },
};

static const struct {
    const char *name;
    xed_chip_enum_t chip;
} x87_chips[] = {
    { "i386fp", XED_CHIP_I386FP },
    { "i486", XED_CHIP_I486 },
    { "pentium", XED_CHIP_PENTIUM },
    { "pentiumpro", XED_CHIP_PENTIUMPRO },
    { "pentium4", XED_CHIP_PENTIUM4 },
    { "prescott", XED_CHIP_P4PRESCOTT },
};

static bool parse_chip(const char *name, xed_chip_enum_t *chip)
{
    for (size_t i = 0; i < sizeof(pentium_chips) / sizeof(pentium_chips[0]);
         i++) {
        if (!strcmp(name, pentium_chips[i].name)) {
            *chip = pentium_chips[i].chip;
            return true;
        }
    }
    for (size_t i = 0; i < sizeof(sse_chips) / sizeof(sse_chips[0]); i++) {
        if (!strcmp(name, sse_chips[i].name)) {
            *chip = sse_chips[i].chip;
            return true;
        }
    }
    for (size_t i = 0; i < sizeof(x87_chips) / sizeof(x87_chips[0]); i++) {
        if (!strcmp(name, x87_chips[i].name)) {
            *chip = x87_chips[i].chip;
            return true;
        }
    }
    return false;
}

static bool parse_mode(const char *name, xed_machine_mode_enum_t *mode)
{
    static const struct {
        const char *name;
        xed_machine_mode_enum_t mode;
    } modes[] = {
        { "real16", XED_MACHINE_MODE_REAL_16 },
        { "legacy16", XED_MACHINE_MODE_LEGACY_16 },
        { "legacy32", XED_MACHINE_MODE_LEGACY_32 },
        { "compat16", XED_MACHINE_MODE_LONG_COMPAT_16 },
        { "compat32", XED_MACHINE_MODE_LONG_COMPAT_32 },
        { "long64", XED_MACHINE_MODE_LONG_64 },
    };

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        if (!strcmp(name, modes[i].name)) {
            *mode = modes[i].mode;
            return true;
        }
    }
    return false;
}

static bool parse_bytes(const char *hex, unsigned len, xed_uint8_t *bytes)
{
    if (!len || len > 15 || strlen(hex) != 2 * len ||
        strspn(hex, "0123456789abcdefABCDEF") != 2 * len) {
        return false;
    }
    for (unsigned i = 0; i < len; i++) {
        char pair[] = { hex[2 * i], hex[2 * i + 1], 0 };

        bytes[i] = (xed_uint8_t)strtoul(pair, NULL, 16);
    }
    return true;
}

static xed_error_enum_t decode(xed_decoded_inst_t *inst,
                               xed_machine_mode_enum_t mode,
                               xed_address_width_enum_t stack,
                               xed_chip_enum_t chip,
                               const xed_uint8_t *bytes, unsigned len)
{
    xed_state_t state;

    xed_state_init2(&state, mode, stack);
    xed_decoded_inst_zero_set_mode(inst, &state);
    if (chip != XED_CHIP_INVALID) {
        xed_decoded_inst_set_input_chip(inst, chip);
    }
    return xed_decode(inst, bytes, len);
}

static bool chip_accepts(const xed_decoded_inst_t *inst,
                         xed_error_enum_t err, xed_chip_enum_t chip,
                         unsigned len)
{
    return err == XED_ERROR_NONE &&
           xed_decoded_inst_get_length(inst) == len &&
           (chip == XED_CHIP_INVALID ||
            xed_decoded_inst_valid_for_chip(inst, chip));
}

/* Bit positions follow pentium_chips, not CPUID feature bit numbers. */
static int selftest(void)
{
    static const struct {
        const char *name;
        const char *hex;
        unsigned mask;
    } cases[] = {
        { "CPUID",     "0fa2",     0x3f },
        { "RDTSC",     "0f31",     0x3f },
        { "CMPXCHG8B", "0fc708",   0x3f },
        { "EMMS",      "0f77",     0x3a },
        { "PADDB",     "0ffcc1",   0x3a },
        { "CMOVZ",     "0f44c1",   0x3c },
        { "SYSENTER",  "0f34",     0x3c },
        { "FXSAVE",    "0fae00",   0x38 },
        { "ADDPS",     "0f58c1",   0x30 },
        { "ADDPD",     "660f58c1", 0x20 },
    };
    size_t checks = 0, failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xed_uint8_t bytes[15];
        unsigned len = strlen(cases[i].hex) / 2;

        if (!parse_bytes(cases[i].hex, len, bytes)) {
            return EXIT_FAILURE;
        }
        for (size_t j = 0;
             j < sizeof(pentium_chips) / sizeof(pentium_chips[0]); j++) {
            xed_decoded_inst_t inst;
            xed_chip_enum_t chip = pentium_chips[j].chip;
            xed_error_enum_t err = decode(&inst, XED_MACHINE_MODE_LEGACY_32,
                                          XED_ADDRESS_WIDTH_32b,
                                          chip, bytes, len);
            bool actual = chip_accepts(&inst, err, chip, len);
            bool expected = (cases[i].mask & (1u << j)) != 0;

            checks++;
            if (actual != expected) {
                fprintf(stderr, "%s/%s: expected %u, got %u (%s)\n",
                        pentium_chips[j].name, cases[i].name,
                        (unsigned)expected, (unsigned)actual,
                        xed_error_enum_t2str(err));
                failures++;
            }
        }
    }
    fprintf(stderr, "XED Pentium matrix: %zu checks, %zu failures\n",
            checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/*
 * Legacy SSE encodings only: distinguish mandatory prefixes, memory
 * operand widths and instruction identity as well as chip availability.
 * The XED MOVSD_XMM class is distinct from the string instruction.
 */
static int selftest_sse(void)
{
    static const struct {
        const char *hex;
        const char *iclass;
        unsigned first_chip;
        unsigned mem_bytes;
        unsigned address_bits;
    } cases[] = {
        { "0f5800",       "ADDPS",     1, 16, 32 },
        { "660f5800",     "ADDPD",     2, 16, 32 },
        { "f30f5800",     "ADDSS",     1,  4, 32 },
        { "f20f5800",     "ADDSD",     2,  8, 32 },
        { "0f1000",       "MOVUPS",    1, 16, 32 },
        { "660f1000",     "MOVUPD",    2, 16, 32 },
        { "f30f1000",     "MOVSS",     1,  4, 32 },
        { "f20f1000",     "MOVSD_XMM", 2,  8, 32 },
        { "0f1100",       "MOVUPS",    1, 16, 32 },
        { "660f1100",     "MOVUPD",    2, 16, 32 },
        { "f30f1100",     "MOVSS",     1,  4, 32 },
        { "f20f1100",     "MOVSD_XMM", 2,  8, 32 },
        { "67f30f1000",   "MOVSS",     1,  4, 16 },
        { "67f20f1100",   "MOVSD_XMM", 2,  8, 16 },
        { "f20f7c00",     "HADDPS",    3, 16, 32 },
        { "660f7c00",     "HADDPD",    3, 16, 32 },
        { "660f380000",   "PSHUFB",    4, 16, 32 },
        { "660f381700",   "PTEST",     5, 16, 32 },
        { "660f3a080000", "ROUNDPS",   5, 16, 32 },
        { "660f3a0a0000", "ROUNDSS",   5,  4, 32 },
        { "660f3a0b0000", "ROUNDSD",   5,  8, 32 },
        { "660f383700",   "PCMPGTQ",   6, 16, 32 },
        { "f20f38f000",   "CRC32",     6,  1, 32 },
    };
    size_t checks = 0, failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xed_uint8_t bytes[15];
        unsigned len = strlen(cases[i].hex) / 2;

        if (!parse_bytes(cases[i].hex, len, bytes)) {
            return EXIT_FAILURE;
        }
        for (size_t j = 0; j < sizeof(sse_chips) / sizeof(sse_chips[0]);
             j++) {
            xed_decoded_inst_t inst;
            xed_chip_enum_t chip = sse_chips[j].chip;
            xed_error_enum_t err = decode(&inst, XED_MACHINE_MODE_LEGACY_32,
                                          XED_ADDRESS_WIDTH_32b,
                                          chip, bytes, len);
            bool expected = j >= cases[i].first_chip;
            bool actual = chip_accepts(&inst, err, chip, len);
            bool metadata = !actual ||
                (!strcmp(xed_iclass_enum_t2str(
                    xed_decoded_inst_get_iclass(&inst)), cases[i].iclass) &&
                 xed_decoded_inst_number_of_memory_operands(&inst) == 1 &&
                 xed_decoded_inst_get_memory_operand_length(&inst, 0) ==
                    cases[i].mem_bytes &&
                 xed_decoded_inst_get_memop_address_width(&inst, 0) ==
                    cases[i].address_bits);

            checks++;
            if (actual != expected || !metadata) {
                fprintf(stderr, "SSE %s/%s (%s): expected=%u got=%u "
                        "metadata=%u status=%s\n",
                        sse_chips[j].name, cases[i].iclass, cases[i].hex,
                        (unsigned)expected, (unsigned)actual,
                        (unsigned)metadata, xed_error_enum_t2str(err));
                failures++;
            }
        }
    }
    fprintf(stderr, "XED SSE matrix: %zu checks, %zu failures\n",
            checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/*
 * XED groups documented early x87 instructions in one X87 ISA set.
 * Do not infer 8087/80287 availability from the i386fp baseline.
 */
static int selftest_x87(void)
{
    static const struct {
        const char *hex;
        const char *iclass;
        unsigned first_chip;
        unsigned mem_bytes;
        char access;
    } cases[] = {
        { "d900", "FLD",     0,  4, 'r' },
        { "dd00", "FLD",     0,  8, 'r' },
        { "db28", "FLD",     0, 10, 'r' },
        { "db38", "FSTP",    0, 10, 'w' },
        { "df20", "FBLD",    0, 10, 'r' },
        { "df30", "FBSTP",   0, 10, 'w' },
        { "df00", "FILD",    0,  2, 'r' },
        { "db00", "FILD",    0,  4, 'r' },
        { "df28", "FILD",    0,  8, 'r' },
        { "df18", "FISTP",   0,  2, 'w' },
        { "db18", "FISTP",   0,  4, 'w' },
        { "df38", "FISTP",   0,  8, 'w' },
        { "d928", "FLDCW",   0,  2, 'r' },
        { "d938", "FNSTCW",  0,  2, 'w' },
        { "d9f5", "FPREM1",  0,  0,  0  },
        { "d9fb", "FSINCOS", 0,  0,  0  },
        { "d9fe", "FSIN",    0,  0,  0  },
        { "d9ff", "FCOS",    0,  0,  0  },
        { "dde1", "FUCOM",   0,  0,  0  },
        { "dae9", "FUCOMPP", 0,  0,  0  },
        { "dac1", "FCMOVB",  3,  0,  0  },
        { "dbc1", "FCMOVNB", 3,  0,  0  },
        { "dbe9", "FUCOMI",  3,  0,  0  },
        { "dbf1", "FCOMI",   3,  0,  0  },
        { "dfe9", "FUCOMIP", 3,  0,  0  },
        { "dff1", "FCOMIP",  3,  0,  0  },
        { "df08", "FISTTP",  5,  2, 'w' },
        { "db08", "FISTTP",  5,  4, 'w' },
        { "dd08", "FISTTP",  5,  8, 'w' },
    };
    size_t checks = 0, failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xed_uint8_t bytes[15];
        unsigned len = strlen(cases[i].hex) / 2;

        if (!parse_bytes(cases[i].hex, len, bytes)) {
            return EXIT_FAILURE;
        }
        for (size_t j = 0; j < sizeof(x87_chips) / sizeof(x87_chips[0]);
             j++) {
            for (unsigned bits = 16; bits <= 32; bits *= 2) {
                xed_decoded_inst_t inst;
                xed_chip_enum_t chip = x87_chips[j].chip;
                xed_machine_mode_enum_t mode = bits == 16 ?
                    XED_MACHINE_MODE_LEGACY_16 : XED_MACHINE_MODE_LEGACY_32;
                xed_address_width_enum_t stack = bits == 16 ?
                    XED_ADDRESS_WIDTH_16b : XED_ADDRESS_WIDTH_32b;
                xed_error_enum_t err = decode(&inst, mode, stack, chip,
                                              bytes, len);
                bool expected = j >= cases[i].first_chip;
                bool actual = chip_accepts(&inst, err, chip, len);
                bool metadata = true;

                if (actual) {
                    metadata = !strcmp(xed_iclass_enum_t2str(
                        xed_decoded_inst_get_iclass(&inst)), cases[i].iclass);
                    if (cases[i].mem_bytes) {
                        metadata = metadata &&
                            xed_decoded_inst_number_of_memory_operands(&inst) == 1 &&
                            xed_decoded_inst_get_memory_operand_length(&inst, 0) ==
                                cases[i].mem_bytes &&
                            xed_decoded_inst_get_memop_address_width(&inst, 0) ==
                                bits &&
                            !!xed_decoded_inst_mem_read(&inst, 0) ==
                                (cases[i].access == 'r') &&
                            !!xed_decoded_inst_mem_written(&inst, 0) ==
                                (cases[i].access == 'w');
                    } else {
                        metadata = metadata &&
                            !xed_decoded_inst_number_of_memory_operands(&inst);
                    }
                }
                checks++;
                if (actual != expected || !metadata) {
                    fprintf(stderr, "x87 %s/%s (%s) mode=%u: expected=%u "
                            "got=%u metadata=%u status=%s\n",
                            x87_chips[j].name, cases[i].iclass, cases[i].hex,
                            bits, (unsigned)expected, (unsigned)actual,
                            (unsigned)metadata, xed_error_enum_t2str(err));
                    failures++;
                }
            }
        }
    }
    fprintf(stderr, "XED x87 matrix: %zu checks, %zu failures\n",
            checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/* Compare P55C, original P6, Pentium II and Pentium III. */
static int selftest_pentium2(void)
{
    static const xed_chip_enum_t chips[] = {
        XED_CHIP_PENTIUMMMX, XED_CHIP_PENTIUMPRO,
        XED_CHIP_PENTIUM2, XED_CHIP_PENTIUM3,
    };
    static const struct {
        const char *hex;
        const char *iclass;
        unsigned mask;
    } cases[] = {
        { "0f6fc1",   "MOVQ",     0xd },
        { "0ffcc1",   "PADDB",    0xd },
        { "0ff5c1",   "PMADDWD",  0xd },
        { "0f77",     "EMMS",     0xd },
        { "0f44c1",   "CMOVZ",    0xe },
        { "dac1",     "FCMOVB",   0xe },
        { "dbf1",     "FCOMI",    0xe },
        { "0f34",     "SYSENTER", 0xe },
        { "0f35",     "SYSEXIT",  0xe },
        { "0fae00",   "FXSAVE",   0xc },
        { "0fae08",   "FXRSTOR",  0xc },
        { "0f58c1",   "ADDPS",    0x8 },
        { "0fae10",   "LDMXCSR",  0x8 },
        { "660f58c1", "ADDPD",    0x0 },
    };
    size_t checks = 0, failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xed_uint8_t bytes[15];
        unsigned len = strlen(cases[i].hex) / 2;

        if (!parse_bytes(cases[i].hex, len, bytes)) {
            return EXIT_FAILURE;
        }
        for (size_t j = 0; j < sizeof(chips) / sizeof(chips[0]); j++) {
            xed_decoded_inst_t inst;
            xed_error_enum_t err = decode(&inst, XED_MACHINE_MODE_LEGACY_32,
                                          XED_ADDRESS_WIDTH_32b,
                                          chips[j], bytes, len);
            bool expected = (cases[i].mask & (1u << j)) != 0;
            bool actual = chip_accepts(&inst, err, chips[j], len);
            bool identity = !actual || !strcmp(xed_iclass_enum_t2str(
                xed_decoded_inst_get_iclass(&inst)), cases[i].iclass);

            checks++;
            if (actual != expected || !identity) {
                fprintf(stderr, "P6 %s/%s (%s): expected=%u got=%u "
                        "identity=%u status=%s\n",
                        xed_chip_enum_t2str(chips[j]), cases[i].iclass,
                        cases[i].hex, (unsigned)expected, (unsigned)actual,
                        (unsigned)identity, xed_error_enum_t2str(err));
                failures++;
            }
        }
    }
    fprintf(stderr, "XED Pentium II matrix: %zu checks, %zu failures\n",
            checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/* Intel 386/486/Pentium boundary, in protected mode. */
static int selftest_i486(void)
{
    static const xed_chip_enum_t chips[] = {
        XED_CHIP_I386FP, XED_CHIP_I486, XED_CHIP_PENTIUM,
    };
    static const struct {
        const char *hex;
        const char *iclass;
        unsigned first_chip;
        unsigned mem_bytes;
    } cases[] = {
        { "89c1",     "MOV",       0, 0 },
        { "0fc8",     "BSWAP",     1, 0 },
        { "0fb0c1",   "CMPXCHG",   1, 0 },
        { "0fb1c1",   "CMPXCHG",   1, 0 },
        { "0fb000",   "CMPXCHG",   1, 1 },
        { "0fb100",   "CMPXCHG",   1, 4 },
        { "660fb100", "CMPXCHG",   1, 2 },
        { "0fc0c1",   "XADD",      1, 0 },
        { "0fc1c1",   "XADD",      1, 0 },
        { "0fc000",   "XADD",      1, 1 },
        { "0fc100",   "XADD",      1, 4 },
        { "660fc100", "XADD",      1, 2 },
        { "0fa2",     "CPUID",     1, 0 },
        { "0f08",     "INVD",      1, 0 },
        { "0f09",     "WBINVD",    1, 0 },
        { "0f0138",   "INVLPG",    1, 0 },
        { "0faa",     "RSM",       1, 0 },
        { "0f31",     "RDTSC",     2, 0 },
        { "0f32",     "RDMSR",     2, 0 },
        { "0f30",     "WRMSR",     2, 0 },
        { "0fc708",   "CMPXCHG8B", 2, 8 },
    };
    size_t checks = 0, failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xed_uint8_t bytes[15];
        unsigned len = strlen(cases[i].hex) / 2;

        if (!parse_bytes(cases[i].hex, len, bytes)) {
            return EXIT_FAILURE;
        }
        for (size_t j = 0; j < sizeof(chips) / sizeof(chips[0]); j++) {
            xed_decoded_inst_t inst;
            xed_error_enum_t err = decode(&inst, XED_MACHINE_MODE_LEGACY_32,
                                          XED_ADDRESS_WIDTH_32b,
                                          chips[j], bytes, len);
            bool expected = j >= cases[i].first_chip;
            bool actual = chip_accepts(&inst, err, chips[j], len);
            bool metadata = !actual || !strcmp(xed_iclass_enum_t2str(
                xed_decoded_inst_get_iclass(&inst)), cases[i].iclass);

            if (actual && cases[i].mem_bytes) {
                metadata = metadata &&
                    xed_decoded_inst_number_of_memory_operands(&inst) == 1 &&
                    xed_decoded_inst_get_memory_operand_length(&inst, 0) ==
                        cases[i].mem_bytes;
            }
            checks++;
            if (actual != expected || !metadata) {
                fprintf(stderr, "i486 %s/%s (%s): expected=%u got=%u "
                        "metadata=%u status=%s\n",
                        xed_chip_enum_t2str(chips[j]), cases[i].iclass,
                        cases[i].hex, (unsigned)expected, (unsigned)actual,
                        (unsigned)metadata, xed_error_enum_t2str(err));
                failures++;
            }
        }
    }
    fprintf(stderr, "XED i486 matrix: %zu checks, %zu failures\n",
            checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/* The TCG record is captured after its own operand decode. */
static bool pm_matches(const xed_decoded_inst_t *inst, xed_error_enum_t err,
                       xed_chip_enum_t chip, unsigned len,
                       unsigned address_bits, unsigned width, char direction)
{
    return chip_accepts(inst, err, chip, len) &&
        xed_decoded_inst_get_iclass(inst) == XED_ICLASS_MOV &&
        xed_decoded_inst_number_of_memory_operands(inst) == 1 &&
        xed_decoded_inst_get_memop_address_width(inst, 0) == address_bits &&
        xed_decoded_inst_get_memory_operand_length(inst, 0) == width &&
        !!xed_decoded_inst_mem_read(inst, 0) == (direction == 'r') &&
        !!xed_decoded_inst_mem_written(inst, 0) == (direction == 'w');
}

static bool check_pm_record(const char *line, xed_chip_enum_t chip)
{
    unsigned stack, len, address_bits, width;
    uint64_t pc;
    char direction, hex[31], extra;
    xed_uint8_t bytes[15];
    xed_decoded_inst_t inst;
    xed_error_enum_t err;

    if (!strchr(line, '\n') ||
        sscanf(line, "XEDPM %u %" SCNx64 " %u %u %u %c %30s %c",
               &stack, &pc, &len, &address_bits, &width,
               &direction, hex, &extra) != 7 ||
        (stack != 16 && stack != 32) ||
        (address_bits != 16 && address_bits != 32) ||
        (width != 1 && width != 2 && width != 4) ||
        (direction != 'r' && direction != 'w') ||
        !parse_bytes(hex, len, bytes)) {
        fprintf(stderr, "Malformed or unavailable XEDPM record: %s", line);
        return false;
    }
    err = decode(&inst, XED_MACHINE_MODE_LEGACY_32,
                 stack == 16 ? XED_ADDRESS_WIDTH_16b : XED_ADDRESS_WIDTH_32b,
                 chip, bytes, len);
    if (!pm_matches(&inst, err, chip, len, address_bits, width, direction)) {
        fprintf(stderr, "XEDPM candidate pc=%" PRIx64
                " stack=%u tcg_addr=%u tcg_bytes=%u dir=%c bytes=%s status=%s",
                pc, stack, address_bits, width, direction, hex,
                xed_error_enum_t2str(err));
        if (err == XED_ERROR_NONE &&
            xed_decoded_inst_number_of_memory_operands(&inst) == 1) {
            fprintf(stderr, " xed_addr=%u xed_bytes=%u read=%u write=%u",
                    xed_decoded_inst_get_memop_address_width(&inst, 0),
                    xed_decoded_inst_get_memory_operand_length(&inst, 0),
                    (unsigned)!!xed_decoded_inst_mem_read(&inst, 0),
                    (unsigned)!!xed_decoded_inst_mem_written(&inst, 0));
        }
        fputc('\n', stderr);
        return false;
    }
    return true;
}

static int selftest_pm32(void)
{
    static const struct {
        const char *hex;
        unsigned address_bits, width;
        char direction;
    } cases[] = {
        { "8a00",         32, 1, 'r' },
        { "8b00",         32, 4, 'r' },
        { "668b00",       32, 2, 'r' },
        { "678b00",       16, 4, 'r' },
        { "66678b00",     16, 2, 'r' },
        { "67668900",     16, 2, 'w' },
        { "8800",         32, 1, 'w' },
        { "8900",         32, 4, 'w' },
        { "8b448dfc",     32, 4, 'r' },
        { "8b0424",       32, 4, 'r' },
        { "8b048d78563412",32, 4, 'r' },
        { "8b0578563412", 32, 4, 'r' },
        { "678b063412",   16, 4, 'r' },
        { "678b46fe",     16, 4, 'r' },
        { "648b00",       32, 4, 'r' },
        { "6566678900",   16, 2, 'w' },
    };
    static const xed_chip_enum_t chips[] = {
        XED_CHIP_I386FP, XED_CHIP_I486, XED_CHIP_PENTIUM,
        XED_CHIP_PENTIUM2,
    };
    size_t checks = 0, failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xed_uint8_t bytes[15];
        unsigned len = strlen(cases[i].hex) / 2;

        if (!parse_bytes(cases[i].hex, len, bytes)) {
            return EXIT_FAILURE;
        }
        for (size_t j = 0; j < sizeof(chips) / sizeof(chips[0]); j++) {
            for (unsigned stack = 16; stack <= 32; stack *= 2) {
                xed_decoded_inst_t inst;
                xed_error_enum_t err = decode(&inst,
                    XED_MACHINE_MODE_LEGACY_32,
                    stack == 16 ? XED_ADDRESS_WIDTH_16b : XED_ADDRESS_WIDTH_32b,
                    chips[j], bytes, len);
                bool ok = pm_matches(&inst, err, chips[j], len,
                    cases[i].address_bits, cases[i].width, cases[i].direction);

                checks++;
                if (!ok) {
                    fprintf(stderr, "PM32 %s stack=%u bytes=%s status=%s\n",
                            xed_chip_enum_t2str(chips[j]), stack, cases[i].hex,
                            xed_error_enum_t2str(err));
                    failures++;
                }
            }
        }
    }
    fprintf(stderr, "XED PM32 matrix: %zu checks, %zu failures\n",
            checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
    char line[256];
    size_t records = 0, mismatches = 0, unavailable = 0, pm_records = 0;

    xed_chip_enum_t chip = XED_CHIP_INVALID;

    xed_tables_init();
    if (argc == 2 && !strcmp(argv[1], "--selftest")) {
        int pentium = selftest();
        int sse = selftest_sse();
        int x87 = selftest_x87();
        int p6 = selftest_pentium2();
        int i486 = selftest_i486();
        int pm32 = selftest_pm32();

        return pentium || sse || x87 || p6 || i486 || pm32 ?
               EXIT_FAILURE : EXIT_SUCCESS;
    }
    if (argc == 2 && !strcmp(argv[1], "--selftest-sse")) {
        return selftest_sse();
    }
    if (argc == 2 && !strcmp(argv[1], "--selftest-x87")) {
        return selftest_x87();
    }
    if (argc == 2 && !strcmp(argv[1], "--selftest-pentium2")) {
        return selftest_pentium2();
    }
    if (argc == 2 && !strcmp(argv[1], "--selftest-i486")) {
        return selftest_i486();
    }
    if (argc == 2 && !strcmp(argv[1], "--selftest-pm32")) {
        return selftest_pm32();
    }
    if (argc != 1 &&
        (argc != 3 || strcmp(argv[1], "--chip") ||
         !parse_chip(argv[2], &chip))) {
        fputs("usage: xed-observer [--selftest | --selftest-sse | "
              "--selftest-x87 | --selftest-pentium2 | --selftest-i486 | "
              "--selftest-pm32 | --chip "
              "{i386fp|i486|pentium|pentium_mmx|pentiumpro|pentium2|"
              "pentium3|pentium4|prescott|merom|penryn|nehalem}]\n",
              stderr);
        return EXIT_FAILURE;
    }
    while (fgets(line, sizeof(line), stdin)) {
        xed_machine_mode_enum_t mode;
        xed_address_width_enum_t stack;
        xed_decoded_inst_t inst;
        xed_error_enum_t err;
        xed_uint8_t bytes[15];
        char name[16], hex[31], extra;
        unsigned bits, len;
        uint64_t pc;

        if (!strncmp(line, "XEDPM ", 6)) {
            pm_records++;
            if (!check_pm_record(line, chip)) {
                mismatches++;
            }
            continue;
        }
        if (strncmp(line, "XEDLIVE ", 8)) {
            continue;
        }
        records++;
        if (!strchr(line, '\n') ||
            sscanf(line, "XEDLIVE %15s %u %" SCNx64 " %u %30s %c",
                   name, &bits, &pc, &len, hex, &extra) != 5 ||
            !parse_mode(name, &mode) ||
            (bits != 16 && bits != 32 && bits != 64) ||
            ((mode == XED_MACHINE_MODE_LONG_64) != (bits == 64)) ||
            !len || len > 15) {
            fprintf(stderr, "Malformed XEDLIVE record %zu\n", records);
            mismatches++;
            continue;
        }
        if (!strcmp(hex, "unavailable")) {
            unavailable++;
            continue;
        }
        if (!parse_bytes(hex, len, bytes)) {
            fprintf(stderr, "Malformed instruction at %" PRIx64 "\n", pc);
            mismatches++;
            continue;
        }
        stack = bits == 64 ? XED_ADDRESS_WIDTH_64b :
                bits == 32 ? XED_ADDRESS_WIDTH_32b : XED_ADDRESS_WIDTH_16b;
        err = decode(&inst, mode, stack, chip, bytes, len);
        if (!chip_accepts(&inst, err, chip, len)) {
            fprintf(stderr,
                    "XED candidate pc=%" PRIx64 " mode=%s stack=%u "
                    "chip=%s tcg=%u xed=%u status=%s bytes=%s\n",
                    pc, name, bits,
                    chip == XED_CHIP_INVALID ? "unrestricted" :
                    xed_chip_enum_t2str(chip),
                    len, xed_decoded_inst_get_length(&inst),
                    xed_error_enum_t2str(err), hex);
            mismatches++;
        }
    }
    fprintf(stderr, "XED runtime: %zu records, %zu PM32 metadata records, "
            "%zu candidates, %zu unavailable\n",
            records, pm_records, mismatches, unavailable);
    return ferror(stdin) || (!records && !pm_records) || mismatches || unavailable ?
           EXIT_FAILURE : EXIT_SUCCESS;
}
