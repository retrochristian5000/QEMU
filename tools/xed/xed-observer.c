/* SPDX-License-Identifier: Apache-2.0 */
/* Standalone decoder of QEMU runtime records. */
#include <stdbool.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xed-interface.h>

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

int main(void)
{
    char line[256];
    size_t records = 0, mismatches = 0, unavailable = 0;

    xed_tables_init();
    while (fgets(line, sizeof(line), stdin)) {
        xed_machine_mode_enum_t mode;
        xed_address_width_enum_t stack;
        xed_state_t state;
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
        xed_state_init2(&state, mode, stack);
        xed_decoded_inst_zero_set_mode(&inst, &state);
        err = xed_decode(&inst, bytes, len);
        if (err != XED_ERROR_NONE ||
            xed_decoded_inst_get_length(&inst) != len) {
            fprintf(stderr,
                    "XED candidate pc=%" PRIx64 " mode=%s stack=%u "
                    "tcg=%u xed=%u status=%s bytes=%s\n",
                    pc, name, bits, len, xed_decoded_inst_get_length(&inst),
                    xed_error_enum_t2str(err), hex);
            mismatches++;
        }
    }
    fprintf(stderr, "XED runtime: %zu records, %zu candidates, "
            "%zu unavailable\n", records, mismatches, unavailable);
    return ferror(stdin) || !records || mismatches || unavailable ?
           EXIT_FAILURE : EXIT_SUCCESS;
}
