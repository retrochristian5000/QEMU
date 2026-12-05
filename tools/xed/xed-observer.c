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

static bool parse_chip(const char *name, xed_chip_enum_t *chip)
{
    for (size_t i = 0; i < sizeof(pentium_chips) / sizeof(pentium_chips[0]);
         i++) {
        if (!strcmp(name, pentium_chips[i].name)) {
            *chip = pentium_chips[i].chip;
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

int main(int argc, char **argv)
{
    char line[256];
    size_t records = 0, mismatches = 0, unavailable = 0;

    xed_chip_enum_t chip = XED_CHIP_INVALID;

    xed_tables_init();
    if (argc == 2 && !strcmp(argv[1], "--selftest")) {
        return selftest();
    }
    if (argc != 1 &&
        (argc != 3 || strcmp(argv[1], "--chip") ||
         !parse_chip(argv[2], &chip))) {
        fputs("usage: xed-observer [--selftest | --chip "
              "{pentium|pentium_mmx|pentiumpro|pentium2|pentium3|pentium4}]\n",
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
    fprintf(stderr, "XED runtime: %zu records, %zu candidates, "
            "%zu unavailable\n", records, mismatches, unavailable);
    return ferror(stdin) || !records || mismatches || unavailable ?
           EXIT_FAILURE : EXIT_SUCCESS;
}
