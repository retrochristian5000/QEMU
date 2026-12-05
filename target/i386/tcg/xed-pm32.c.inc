/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Opt-in metadata for ordinary protected-mode scalar MOV instructions. */
static void x86_xed_pm_mov(DisasContext *s, const X86DecodedInsn *d)
{
    static const char digits[] = "0123456789abcdef";
    uint8_t bytes[15];
    char hex[31];
    vaddr pc = s->base.pc_next;
    vaddr end = s->pc;
    const X86DecodedOp *mem = NULL;
    unsigned len, address_bits, width;
    char direction = 0;

    if (!PE(s) || VM86(s) || LMA(s) || !CODE32(s) ||
        d->e.gen != gen_MOV || d->b < 0x88 || d->b > 0x8b ||
        !qemu_log_in_addr_range(pc)) {
        return;
    }
    for (unsigned i = 0; i < 3; i++) {
        if (d->op[i].has_ea) {
            if (mem) {
                return;
            }
            mem = &d->op[i];
            direction = i == 0 ? 'w' : 'r';
        }
    }
    if (!mem || mem->unit != X86_OP_INT ||
        (mem->ot != MO_8 && mem->ot != MO_16 && mem->ot != MO_32) ||
        (s->aflag != MO_16 && s->aflag != MO_32) ||
        end <= pc || end - pc > sizeof(bytes)) {
        return;
    }
    len = end - pc;
    address_bits = 8u << s->aflag;
    width = 1u << mem->ot;
    if (!translator_st_current(&s->base, bytes, pc, len, end)) {
        qemu_log("XEDPM %u %" PRIx64 " %u %u %u %c unavailable\n",
                 SS32(s) ? 32u : 16u, (uint64_t)pc, len,
                 address_bits, width, direction);
        return;
    }
    for (unsigned i = 0; i < len; i++) {
        hex[2 * i] = digits[bytes[i] >> 4];
        hex[2 * i + 1] = digits[bytes[i] & 15];
    }
    hex[2 * len] = 0;
    qemu_log("XEDPM %u %" PRIx64 " %u %u %u %c %s\n",
             SS32(s) ? 32u : 16u, (uint64_t)pc, len,
             address_bits, width, direction, hex);
}
