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

struct mmx_vector {
    const char *name;
    uint64_t a, b, want;
    unsigned len;
    uint8_t code[15];
};

#define CASE(n, a, b, w, ...) \
    { #n, a, b, w, sizeof((uint8_t[]){ __VA_ARGS__ }), { __VA_ARGS__ } },
static const struct mmx_vector mmx_vectors[] = {
#include "../../tests/tcg/i386/mmx-reference-vectors.h"
};
#undef CASE

static void store_le64(uint8_t *p, uint64_t v)
{
    for (unsigned i = 0; i < 8; i++) {
        p[i] = v >> (8 * i);
    }
}

static uint64_t load_le64(const uint8_t *p)
{
    uint64_t v = 0;

    for (unsigned i = 0; i < 8; i++) {
        v |= (uint64_t)p[i] << (8 * i);
    }
    return v;
}

static int check_mmx(const struct mmx_vector *v)
{
    const uint64_t pc = 0x1000, data = 0x2000;
    /* movq mm0,[eax]; movq mm1,[eax+8]; operation;
     * movq [eax+16],mm0; emms */
    const uint8_t prefix[] = { 0x0f, 0x6f, 0x00, 0x0f, 0x6f, 0x48, 8 };
    const uint8_t suffix[] = { 0x0f, 0x7f, 0x40, 16, 0x0f, 0x77 };
    uint8_t mem[24] = {0};
    uint32_t eax = data, eip = 0;
    uint64_t result;
    uc_engine *uc = NULL;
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
    store_le64(mem, v->a);
    store_le64(mem + 8, v->b);
    CHECK(uc_open(UC_ARCH_X86, UC_MODE_32, &uc));
    CHECK(uc_ctl_set_cpu_model(uc, UC_CPU_X86_PENTIUM2));
    CHECK(uc_mem_map(uc, pc, 4096, UC_PROT_READ | UC_PROT_WRITE));
    CHECK(uc_mem_map(uc, data, 4096, UC_PROT_READ | UC_PROT_WRITE));
    CHECK(uc_mem_write(uc, data, mem, sizeof(mem)));
    CHECK(uc_mem_write(uc, pc, prefix, sizeof(prefix)));
    CHECK(uc_mem_write(uc, pc + sizeof(prefix), v->code, v->len));
    CHECK(uc_mem_write(uc, pc + sizeof(prefix) + v->len,
                       suffix, sizeof(suffix)));
    CHECK(uc_mem_protect(uc, pc, 4096, UC_PROT_READ | UC_PROT_EXEC));
    CHECK(uc_reg_write(uc, UC_X86_REG_EAX, &eax));
    CHECK(uc_emu_start(uc, pc, pc + sizeof(prefix) + v->len + sizeof(suffix),
                       1000000, 5));
    CHECK(uc_reg_read(uc, UC_X86_REG_EIP, &eip));
    CHECK(uc_mem_read(uc, data + 16, mem + 16, 8));
    result = load_le64(mem + 16);
    failed = result != v->want ||
             eip != pc + sizeof(prefix) + v->len + sizeof(suffix);
    if (failed) {
        fprintf(stderr, "%s: result=%016" PRIx64 "/%016" PRIx64
                " eip=%08" PRIx32 "\n", v->name, result, v->want, eip);
    }
done:
    if (uc && uc_close(uc) != UC_ERR_OK) {
        failed = 1;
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
    size_t mmx_failures = 0;

    for (size_t i = 0; i < sizeof(mmx_vectors) / sizeof(mmx_vectors[0]); i++) {
        mmx_failures += check_mmx(&mmx_vectors[i]);
    }
    fprintf(stderr, "Unicorn MMX reference: %zu cases, %zu candidates\n",
            sizeof(mmx_vectors) / sizeof(mmx_vectors[0]), mmx_failures);
    return failures || mmx_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
