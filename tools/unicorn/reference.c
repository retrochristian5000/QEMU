/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Fixed x86 integer execution comparison using Unicorn. */
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <unicorn/unicorn.h>
#include <unicorn/x86.h>

struct vector {
    const char *name;
    uint32_t eax, ecx, flags, want_eax, want_ecx, mask, want_flags;
    unsigned len, count;
    uint8_t code[15];
};

#define SEQ(n, count, a, c, f, wa, wc, m, wf, ...) \
    { #n, a, c, f, wa, wc, m, wf, sizeof((uint8_t[]){ __VA_ARGS__ }), \
      count, { __VA_ARGS__ } },
#define CASE(n, ...) SEQ(n, 1, __VA_ARGS__)
static const struct vector vectors[] = {
#include "../../tests/tcg/i386/x86emu-vectors.h"
};
#undef CASE
#undef SEQ

static int check(const struct vector *v)
{
    const uint64_t pc = 0x1000;
    uc_engine *uc = NULL;
    uint32_t eax = v->eax, ecx = v->ecx, flags = v->flags | 2, eip = 0;
    uc_err err;
    int failed = 1;

#define CHECK(call) do { \
        err = (call); \
        if (err != UC_ERR_OK) { \
            fprintf(stderr, "%s: %s: %s\n", v->name, #call, \
                    uc_strerror(err)); \
            goto done; \
        } \
    } while (0)
    CHECK(uc_open(UC_ARCH_X86, UC_MODE_32, &uc));
    CHECK(uc_ctl_set_cpu_model(uc, UC_CPU_X86_486));
    CHECK(uc_mem_map(uc, pc, 4096, UC_PROT_READ | UC_PROT_WRITE));
    CHECK(uc_mem_write(uc, pc, v->code, v->len));
    CHECK(uc_mem_protect(uc, pc, 4096, UC_PROT_READ | UC_PROT_EXEC));
    CHECK(uc_reg_write(uc, UC_X86_REG_EAX, &eax));
    CHECK(uc_reg_write(uc, UC_X86_REG_ECX, &ecx));
    CHECK(uc_reg_write(uc, UC_X86_REG_EFLAGS, &flags));
    /* Execute only the fixed instruction sequence, with a finite timeout. */
    CHECK(uc_emu_start(uc, pc, pc + v->len, 1000000, v->count));
    CHECK(uc_reg_read(uc, UC_X86_REG_EAX, &eax));
    CHECK(uc_reg_read(uc, UC_X86_REG_ECX, &ecx));
    CHECK(uc_reg_read(uc, UC_X86_REG_EFLAGS, &flags));
    CHECK(uc_reg_read(uc, UC_X86_REG_EIP, &eip));
    failed = eax != v->want_eax || ecx != v->want_ecx ||
             (flags & v->mask) != v->want_flags || eip != pc + v->len;
    if (failed) {
        fprintf(stderr, "%s: eax=%08" PRIx32 "/%08" PRIx32
                " ecx=%08" PRIx32 "/%08" PRIx32
                " flags=%08" PRIx32 "/%08" PRIx32
                " mask=%08" PRIx32 " eip=%08" PRIx32 "\n",
                v->name, eax, v->want_eax, ecx, v->want_ecx,
                flags & v->mask, v->want_flags, v->mask, eip);
    }
done:
    if (uc) {
        err = uc_close(uc);
        if (err != UC_ERR_OK) {
            fprintf(stderr, "%s: close: %s\n", v->name, uc_strerror(err));
            failed = 1;
        }
    }
#undef CHECK
    return failed;
}

int main(void)
{
    size_t failures = 0;

    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        failures += check(&vectors[i]);
    }
    fprintf(stderr, "Unicorn integer reference: %zu cases, %zu candidates\n",
            sizeof(vectors) / sizeof(vectors[0]), failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
