/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Separate host reference for the fixed TCG integer vectors. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <x86emu.h>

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

static int stop_interrupt(x86emu_t *emu, uint8_t num, unsigned type)
{
    (void)num;
    (void)type;
    *(int *)emu->_private = 1;
    x86emu_stop(emu);
    return 1;
}

static int check(const struct vector *v)
{
    x86emu_t *emu = x86emu_new(0, 0);
    int fault = 0;
    unsigned status;
    int ok;

    if (!emu) {
        return 1;
    }
    /* Flat cached protected-mode descriptors, not a transition test. */
    emu->x86.R_CR0 |= 1;
    emu->x86.R_CS = 8;
    emu->x86.R_CS_BASE = 0;
    emu->x86.R_CS_LIMIT = UINT32_MAX;
    emu->x86.R_CS_ACC = 0xc9b;
    emu->x86.R_SS = emu->x86.R_DS = 16;
    emu->x86.R_SS_BASE = emu->x86.R_DS_BASE = 0;
    emu->x86.R_SS_LIMIT = emu->x86.R_DS_LIMIT = UINT32_MAX;
    emu->x86.R_SS_ACC = emu->x86.R_DS_ACC = 0xc93;
    emu->x86.R_EIP = 0x1000;
    emu->x86.R_EAX = v->eax;
    emu->x86.R_ECX = v->ecx;
    emu->x86.R_EFLG = v->flags | 2;
    emu->_private = &fault;
    x86emu_set_intr_handler(emu, stop_interrupt);
    x86emu_set_perm(emu, 0x1000, 0x1000 + v->len - 1, X86EMU_PERM_RWX);
    for (unsigned i = 0; i < v->len; i++) {
        x86emu_write_byte(emu, 0x1000 + i, v->code[i]);
    }
    emu->max_instr = v->count;
    status = x86emu_run(emu, X86EMU_RUN_MAX_INSTR | X86EMU_RUN_NO_EXEC);
    ok = !fault && status == X86EMU_RUN_MAX_INSTR &&
         emu->x86.R_EIP == 0x1000 + v->len &&
         emu->x86.R_EAX == v->want_eax && emu->x86.R_ECX == v->want_ecx &&
         (emu->x86.R_EFLG & v->mask) == v->want_flags;
    if (!ok) {
        fprintf(stderr, "%s: reference candidate eax=%08x ecx=%08x "
                "flags=%08x eip=%08x stop=%x fault=%d\n", v->name,
                emu->x86.R_EAX, emu->x86.R_ECX, emu->x86.R_EFLG,
                emu->x86.R_EIP, status, fault);
    }
    x86emu_done(emu);
    return !ok;
}

int main(void)
{
    unsigned failures = 0;
    for (unsigned i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        failures += check(&vectors[i]);
    }
    fprintf(stderr, "libx86emu integer reference: %zu cases, %u candidates\n",
            sizeof(vectors) / sizeof(vectors[0]), failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
