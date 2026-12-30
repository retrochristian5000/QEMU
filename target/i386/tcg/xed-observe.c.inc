/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Runtime records for a separate XED decoder process. */

static void x86_xed_observe(DisasContext *s)
{
    static const char digits[] = "0123456789abcdef";
    uint8_t bytes[15];
    char hex[sizeof(bytes) * 2 + 1];
    vaddr pc = s->base.pc_next;
    vaddr end = s->pc;
    size_t len;
    const char *mode;
    unsigned stack;

    if (!qemu_log_in_addr_range(pc)) {
        return;
    }
    if (CODE64(s)) {
        mode = "long64";
        stack = 64;
    } else if (LMA(s)) {
        mode = CODE32(s) ? "compat32" : "compat16";
        stack = SS32(s) ? 32 : 16;
    } else if (!PE(s) || VM86(s)) {
        /* Do not assume ordinary real-mode defaults for unreal mode. */
        if (CODE32(s) || SS32(s)) {
            return;
        }
        mode = "real16";
        stack = 16;
    } else {
        mode = CODE32(s) ? "legacy32" : "legacy16";
        stack = SS32(s) ? 32 : 16;
    }

    if (end <= pc || end - pc > sizeof(bytes)) {
        return;
    }
    len = end - pc;
    if (!translator_st_current(&s->base, bytes, pc, len, end)) {
        qemu_log("XEDLIVE %s %u %" PRIx64 " %zu unavailable\n",
                 mode, stack, (uint64_t)pc, len);
        return;
    }
    for (size_t i = 0; i < len; i++) {
        hex[2 * i] = digits[bytes[i] >> 4];
        hex[2 * i + 1] = digits[bytes[i] & 15];
    }
    hex[2 * len] = 0;
    qemu_log("XEDLIVE %s %u %" PRIx64 " %zu %s\n",
             mode, stack, (uint64_t)pc, len, hex);
}
