/* SPDX-License-Identifier: GPL-2.0-or-later */
/* I/O-breakpoint traps are delivered after committed instruction progress. */
static void gen_bpt_io(DisasContext *s, TCGv_i32 t_port, int ot)
{
    if (s->flags & HF_IOBPT_MASK) {
#ifdef CONFIG_USER_ONLY
        g_assert_not_reached();
#else
        gen_helper_bpt_io(tcg_env, t_port, tcg_constant_i32(1 << ot),
                          eip_next_tl(s), tcg_constant_i32(0));
#endif
    }
}

static void gen_rep_bpt_io(DisasContext *s, MemOp ot, TCGv cx_next,
                           target_ulong cx_mask)
{
    if (s->flags & HF_IOBPT_MASK) {
#ifdef CONFIG_USER_ONLY
        g_assert_not_reached();
#else
        TCGv_i32 port = tcg_temp_new_i32();
        TCGv_i32 more = tcg_temp_new_i32();
        TCGv remaining = tcg_temp_new();
        TCGv resume = tcg_temp_new();

        /* The index and count have been committed. Partial REP traps
         * must restart at the instruction, not skip the remaining I/O. */
        tcg_gen_trunc_tl_i32(port, cpu_regs[R_EDX]);
        tcg_gen_andi_i32(port, port, 0xffff);
        tcg_gen_andi_tl(remaining, cx_next, cx_mask);
        tcg_gen_setcondi_tl(TCG_COND_NE, remaining, remaining, 0);
        tcg_gen_movcond_tl(TCG_COND_NE, resume, remaining,
                          tcg_constant_tl(0), eip_cur_tl(s), eip_next_tl(s));
        tcg_gen_trunc_tl_i32(more, remaining);
        gen_helper_bpt_io(tcg_env, port, tcg_constant_i32(1 << ot),
                          resume, more);
#endif
    }
}
