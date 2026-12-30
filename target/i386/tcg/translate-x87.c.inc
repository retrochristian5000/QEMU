/*
 * Shared x87 guest opcode translation and CPU extension policy.
 * Both original and generic x86 decoders select the same emitter, but
 * continue to own their generation-specific instruction availability.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

/*
 * Check advertised x87 extensions before the CR0.EM/TS availability check.
 * FCMOVcc and FCOMI/FUCOMI (including pop forms) require FPU and CMOV.
 * FISTTP is gated by SSE3, but uses the x87 state, not XMM state.
 * Base x87 operations retain external-coprocessor/CR0 behavior.
 */
static int x87_decode_exception(int mod, int op, uint32_t features,
                                uint32_t ext_features, uint32_t flags)
{
    if (mod != 3) {
        if ((op == 0x19 || op == 0x29 || op == 0x39) &&
            !(ext_features & CPUID_EXT_SSE3)) {
            return EXCP06_ILLOP;
        }
    } else if ((op >= 0x10 && op <= 0x13) ||
               (op >= 0x18 && op <= 0x1b) ||
               op == 0x1d || op == 0x1e ||
               op == 0x3d || op == 0x3e) {
        if ((features & (CPUID_FP87 | CPUID_CMOV)) !=
            (CPUID_FP87 | CPUID_CMOV)) {
            return EXCP06_ILLOP;
        }
    }
    if (flags & (HF_EM_MASK | HF_TS_MASK)) {
        return EXCP07_PREX;
    }
    return -1;
}

static void gen_helper_fp_arith_ST0_FT0(int op)
{
    switch (op) {
    case 0:
        gen_helper_fadd_ST0_FT0(tcg_env);
        break;
    case 1:
        gen_helper_fmul_ST0_FT0(tcg_env);
        break;
    case 2:
        gen_helper_fcom_ST0_FT0(tcg_env);
        break;
    case 3:
        gen_helper_fcom_ST0_FT0(tcg_env);
        gen_helper_fpop(tcg_env);
        break;
    case 4:
        gen_helper_fsub_ST0_FT0(tcg_env);
        break;
    case 5:
        gen_helper_fsubr_ST0_FT0(tcg_env);
        break;
    case 6:
        gen_helper_fdiv_ST0_FT0(tcg_env);
        break;
    case 7:
        gen_helper_fdivr_ST0_FT0(tcg_env);
        break;
    }
}

static void gen_helper_fp_arith_STN_ST0(int op, int opreg)
{
    TCGv_i32 tmp = tcg_constant_i32(opreg);
    switch (op) {
    case 0:
        gen_helper_fadd_STN_ST0(tcg_env, tmp);
        break;
    case 1:
        gen_helper_fmul_STN_ST0(tcg_env, tmp);
        break;
    case 4:
        gen_helper_fsubr_STN_ST0(tcg_env, tmp);
        break;
    case 5:
        gen_helper_fsub_STN_ST0(tcg_env, tmp);
        break;
    case 6:
        gen_helper_fdivr_STN_ST0(tcg_env, tmp);
        break;
    case 7:
        gen_helper_fdiv_STN_ST0(tcg_env, tmp);
        break;
    }
}

static void gen_x87(DisasContext *s, X86DecodedInsn *decode)
{
    bool update_fip = true;
    int b = decode->b;
    int modrm = s->modrm;
    int mod, rm, op;

    mod = (modrm >> 6) & 3;
    rm = modrm & 7;
    op = ((b & 7) << 3) | ((modrm >> 3) & 7);
    int exception = x87_decode_exception(mod, op, s->cpuid_features,
                                         s->cpuid_ext_features, s->flags);
    if (exception >= 0) {
        gen_exception(s, exception);
        return;
    }
    if (mod != 3) {
        /* memory op */
        TCGv ea = gen_lea_modrm_1(s, decode->mem, false);
        TCGv last_addr = tcg_temp_new();
        bool update_fdp = true;
        TCGv_i32 t32;
        TCGv_i64 t64;

        tcg_gen_mov_tl(last_addr, ea);
        gen_lea_v_seg(s, ea, decode->mem.def_seg, s->override);

        switch (op) {
        case 0x00 ... 0x07: /* fxxxs */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_flds_FT0(tcg_env, t32);
            gen_helper_fp_arith_ST0_FT0(op & 7);
            break;

        case 0x10 ... 0x17: /* fixxxl */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_fildl_FT0(tcg_env, t32);
            gen_helper_fp_arith_ST0_FT0(op & 7);
            break;

        case 0x20 ... 0x27: /* fxxxl */
            t64 = tcg_temp_new_i64();
            tcg_gen_qemu_ld_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fldl_FT0(tcg_env, t64);
            gen_helper_fp_arith_ST0_FT0(op & 7);
            break;

        case 0x30 ... 0x37: /* fixxx */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LESW);
            gen_helper_fildl_FT0(tcg_env, t32);
            gen_helper_fp_arith_ST0_FT0(op & 7);
            break;

        case 0x08: /* flds */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_flds_ST0(tcg_env, t32);
            break;
        case 0x18: /* fildl */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_fildl_ST0(tcg_env, t32);
            break;
        case 0x28: /* fldl */
            t64 = tcg_temp_new_i64();
            tcg_gen_qemu_ld_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fldl_ST0(tcg_env, t64);
            break;
        case 0x38: /* filds */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LESW);
            gen_helper_fildl_ST0(tcg_env, t32);
            break;

        case 0x19: /* fisttpl */
            t32 = tcg_temp_new_i32();
            gen_helper_fisttl_ST0(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            gen_helper_fpop(tcg_env);
            break;
        case 0x29: /* fisttpll */
            t64 = tcg_temp_new_i64();
            gen_helper_fisttll_ST0(t64, tcg_env);
            tcg_gen_qemu_st_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fpop(tcg_env);
            break;
        case 0x39: /* fisttps */
            t32 = tcg_temp_new_i32();
            gen_helper_fistt_ST0(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            gen_helper_fpop(tcg_env);
            break;

        case 0x0a: case 0x0b: /* fsts, fstps */
            t32 = tcg_temp_new_i32();
            gen_helper_fsts_ST0(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            if ((op & 7) == 3) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x1a: case 0x1b: /* fistl, fistpl */
            t32 = tcg_temp_new_i32();
            gen_helper_fistl_ST0(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUL);
            if ((op & 7) == 3) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x2a: case 0x2b: /* fstl, fstpl */
            t64 = tcg_temp_new_i64();
            gen_helper_fstl_ST0(t64, tcg_env);
            tcg_gen_qemu_st_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            if ((op & 7) == 3) {
                gen_helper_fpop(tcg_env);
            }
            break;

        case 0x3a: case 0x3b: /* fists, fistps */
            t32 = tcg_temp_new_i32();
            gen_helper_fist_ST0(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            if ((op & 7) == 3) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x0c: /* fldenv mem */
            gen_helper_fldenv(tcg_env, s->A0,
                              tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x0d: /* fldcw mem */
            t32 = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            gen_helper_fldcw(tcg_env, t32);
            update_fip = update_fdp = false;
            break;
        case 0x0e: /* fnstenv mem */
            gen_helper_fstenv(tcg_env, s->A0,
                              tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x0f: /* fnstcw mem */
            t32 = tcg_temp_new_i32();
            gen_helper_fnstcw(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            update_fip = update_fdp = false;
            break;
        case 0x1d: /* fldt mem */
            gen_helper_fldt_ST0(tcg_env, s->A0);
            break;
        case 0x1f: /* fstpt mem */
            gen_helper_fstt_ST0(tcg_env, s->A0);
            gen_helper_fpop(tcg_env);
            break;
        case 0x2c: /* frstor mem */
            gen_helper_frstor(tcg_env, s->A0,
                              tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x2e: /* fnsave mem */
            gen_helper_fsave(tcg_env, s->A0,
                             tcg_constant_i32(s->dflag - 1));
            update_fip = update_fdp = false;
            break;
        case 0x2f: /* fnstsw mem */
            t32 = tcg_temp_new_i32();
            gen_helper_fnstsw(t32, tcg_env);
            tcg_gen_qemu_st_i32(t32, s->A0,
                                s->mem_index, MO_LEUW);
            update_fip = update_fdp = false;
            break;
        case 0x3c: /* fbld */
            gen_helper_fbld_ST0(tcg_env, s->A0);
            break;
        case 0x3e: /* fbstp */
            gen_helper_fbst_ST0(tcg_env, s->A0);
            gen_helper_fpop(tcg_env);
            break;
        case 0x3d: /* fildll */
            t64 = tcg_temp_new_i64();
            tcg_gen_qemu_ld_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fildll_ST0(tcg_env, t64);
            break;
        case 0x3f: /* fistpll */
            t64 = tcg_temp_new_i64();
            gen_helper_fistll_ST0(t64, tcg_env);
            tcg_gen_qemu_st_i64(t64, s->A0,
                                s->mem_index, MO_LEUQ);
            gen_helper_fpop(tcg_env);
            break;
        default:
            goto illegal_op;
        }

        if (update_fdp) {
            int last_seg = s->override >= 0 ? s->override : decode->mem.def_seg;

            t32 = tcg_temp_new_i32();
            tcg_gen_ld_i32(t32, tcg_env,
                           offsetof(CPUX86State,
                                    segs[last_seg].selector));
            tcg_gen_st16_i32(t32, tcg_env,
                             offsetof(CPUX86State, fpds));
            tcg_gen_st_tl(last_addr, tcg_env,
                          offsetof(CPUX86State, fpdp));
        }
    } else {
        /* register float ops */
        int opreg = rm;
        TCGv_i32 t32;

        switch (op) {
        case 0x08: /* fld sti */
            gen_helper_fpush(tcg_env);
            gen_helper_fmov_ST0_STN(tcg_env,
                                    tcg_constant_i32((opreg + 1) & 7));
            break;
        case 0x09: /* fxchg sti */
        case 0x29: /* fxchg4 sti, undocumented op */
        case 0x39: /* fxchg7 sti, undocumented op */
            gen_helper_fxchg_ST0_STN(tcg_env, tcg_constant_i32(opreg));
            break;
        case 0x0a: /* grp d9/2 */
            switch (rm) {
            case 0: /* fnop */
                /*
                 * check exceptions (FreeBSD FPU probe)
                 * needs to be treated as I/O because of ferr_irq
                 */
                translator_io_start(&s->base);
                gen_helper_fwait(tcg_env);
                update_fip = false;
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x0c: /* grp d9/4 */
            switch (rm) {
            case 0: /* fchs */
                gen_helper_fchs_ST0(tcg_env);
                break;
            case 1: /* fabs */
                gen_helper_fabs_ST0(tcg_env);
                break;
            case 4: /* ftst */
                gen_helper_fldz_FT0(tcg_env);
                gen_helper_fcom_ST0_FT0(tcg_env);
                break;
            case 5: /* fxam */
                gen_helper_fxam_ST0(tcg_env);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x0d: /* grp d9/5 */
            switch (rm) {
            case 0:
                gen_helper_fpush(tcg_env);
                gen_helper_fld1_ST0(tcg_env);
                break;
            case 1:
                gen_helper_fpush(tcg_env);
                gen_helper_fldl2t_ST0(tcg_env);
                break;
            case 2:
                gen_helper_fpush(tcg_env);
                gen_helper_fldl2e_ST0(tcg_env);
                break;
            case 3:
                gen_helper_fpush(tcg_env);
                gen_helper_fldpi_ST0(tcg_env);
                break;
            case 4:
                gen_helper_fpush(tcg_env);
                gen_helper_fldlg2_ST0(tcg_env);
                break;
            case 5:
                gen_helper_fpush(tcg_env);
                gen_helper_fldln2_ST0(tcg_env);
                break;
            case 6:
                gen_helper_fpush(tcg_env);
                gen_helper_fldz_ST0(tcg_env);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x0e: /* grp d9/6 */
            switch (rm) {
            case 0: /* f2xm1 */
                gen_helper_f2xm1(tcg_env);
                break;
            case 1: /* fyl2x */
                gen_helper_fyl2x(tcg_env);
                break;
            case 2: /* fptan */
                gen_helper_fptan(tcg_env);
                break;
            case 3: /* fpatan */
                gen_helper_fpatan(tcg_env);
                break;
            case 4: /* fxtract */
                gen_helper_fxtract(tcg_env);
                break;
            case 5: /* fprem1 */
                gen_helper_fprem1(tcg_env);
                break;
            case 6: /* fdecstp */
                gen_helper_fdecstp(tcg_env);
                break;
            default:
            case 7: /* fincstp */
                gen_helper_fincstp(tcg_env);
                break;
            }
            break;
        case 0x0f: /* grp d9/7 */
            switch (rm) {
            case 0: /* fprem */
                gen_helper_fprem(tcg_env);
                break;
            case 1: /* fyl2xp1 */
                gen_helper_fyl2xp1(tcg_env);
                break;
            case 2: /* fsqrt */
                gen_helper_fsqrt(tcg_env);
                break;
            case 3: /* fsincos */
                gen_helper_fsincos(tcg_env);
                break;
            case 5: /* fscale */
                gen_helper_fscale(tcg_env);
                break;
            case 4: /* frndint */
                gen_helper_frndint(tcg_env);
                break;
            case 6: /* fsin */
                gen_helper_fsin(tcg_env);
                break;
            default:
            case 7: /* fcos */
                gen_helper_fcos(tcg_env);
                break;
            }
            break;
        case 0x00 ... 0x07: /* fxxx st, sti */
        case 0x22 ... 0x23: /* fcom2 and fcomp3, undocumented ops */
        case 0x32: /* fcomp5, undocumented op */
            gen_helper_fmov_FT0_STN(tcg_env,
                                    tcg_constant_i32(opreg));
            gen_helper_fp_arith_ST0_FT0(op & 7);
            if (op >= 0x30) {
                gen_helper_fpop(tcg_env);
            }
            break;

        case 0x20: case 0x21: case 0x24 ... 0x27: /* fxxx sti, st */
        case 0x30: case 0x31: case 0x34 ... 0x37: /* fxxxp sti, st */
            gen_helper_fp_arith_STN_ST0(op & 7, opreg);
            if (op >= 0x30) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x15: /* da/5 */
            switch (rm) {
            case 1: /* fucompp */
                gen_helper_fmov_FT0_STN(tcg_env, tcg_constant_i32(1));
                gen_helper_fucom_ST0_FT0(tcg_env);
                gen_helper_fpop(tcg_env);
                gen_helper_fpop(tcg_env);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x1c:
            switch (rm) {
            case 0: /* feni (287 only, just do nop here) */
                break;
            case 1: /* fdisi (287 only, just do nop here) */
                break;
            case 2: /* fclex */
                gen_helper_fclex(tcg_env);
                update_fip = false;
                break;
            case 3: /* fninit */
                gen_helper_fninit(tcg_env);
                update_fip = false;
                break;
            case 4: /* fsetpm (287 only, just do nop here) */
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x1d: /* fucomi */
        case 0x3d: /* fucomip */
            gen_update_cc_op(s);
            gen_helper_fmov_FT0_STN(tcg_env, tcg_constant_i32(opreg));
            gen_helper_fucomi_ST0_FT0(tcg_env);
            if (op >= 0x30) {
                gen_helper_fpop(tcg_env);
            }
            assume_cc_op(s, CC_OP_EFLAGS);
            break;
        case 0x1e: /* fcomi */
        case 0x3e: /* fcomip */
            gen_update_cc_op(s);
            gen_helper_fmov_FT0_STN(tcg_env, tcg_constant_i32(opreg));
            gen_helper_fcomi_ST0_FT0(tcg_env);
            if (op >= 0x30) {
                gen_helper_fpop(tcg_env);
            }
            assume_cc_op(s, CC_OP_EFLAGS);
            break;
        case 0x28: /* ffree sti */
        case 0x38: /* ffreep sti, undocumented op */
            gen_helper_ffree_STN(tcg_env, tcg_constant_i32(opreg));
            if (op >= 0x30) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x2a: /* fst sti */
        case 0x2b: /* fstp sti */
        case 0x0b: /* fstp1 sti, undocumented op */
        case 0x3a: /* fstp8 sti, undocumented op */
        case 0x3b: /* fstp9 sti, undocumented op */
            gen_helper_fmov_STN_ST0(tcg_env, tcg_constant_i32(opreg));
            if (op != 0x2a) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x2c: /* fucom st(i) */
        case 0x2d: /* fucomp st(i) */
            gen_helper_fmov_FT0_STN(tcg_env, tcg_constant_i32(opreg));
            gen_helper_fucom_ST0_FT0(tcg_env);
            if (op == 0x2d) {
                gen_helper_fpop(tcg_env);
            }
            break;
        case 0x33: /* de/3 */
	    /*
	     * TODO: does 0x32 also have the same limitation of requiring
	     * rm == 1?  If so, worth bundling it here and switch the fcom
	     * helper to gen_helper_fp_arith_ST0_FT0(op & 7).
	     */
            switch (rm) {
            case 1: /* fcompp */
                gen_helper_fmov_FT0_STN(tcg_env, tcg_constant_i32(1));
                gen_helper_fcom_ST0_FT0(tcg_env);
                gen_helper_fpop(tcg_env);
                gen_helper_fpop(tcg_env);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x3c: /* df/4 */
            switch (rm) {
            case 0:
                t32 = tcg_temp_new_i32();
                gen_helper_fnstsw(t32, tcg_env);
                tcg_gen_extu_i32_tl(s->T0, t32);
                gen_op_mov_reg_v(s, MO_16, R_EAX, s->T0);
                break;
            default:
                goto illegal_op;
            }
            break;
        case 0x10 ... 0x13: /* fcmovxx */
        case 0x18 ... 0x1b:
            {
                int op1;
                TCGLabel *l1;
                static const uint8_t fcmov_cc[8] = {
                    (JCC_B << 1),
                    (JCC_Z << 1),
                    (JCC_BE << 1),
                    (JCC_P << 1),
                };

                op1 = fcmov_cc[op & 3] | (((op >> 3) & 1) ^ 1);
                l1 = gen_new_label();
                gen_jcc_noeob(s, op1, l1);
                gen_helper_fmov_ST0_STN(tcg_env,
                                        tcg_constant_i32(opreg));
                gen_set_label(l1);
            }
            break;
        default:
            goto illegal_op;
        }
    }

    if (update_fip) {
        TCGv_i32 t32 = tcg_temp_new_i32();
        tcg_gen_ld_i32(t32, tcg_env,
                       offsetof(CPUX86State, segs[R_CS].selector));
        tcg_gen_st16_i32(t32, tcg_env,
                         offsetof(CPUX86State, fpcs));
        tcg_gen_st_tl(eip_cur_tl(s),
                      tcg_env, offsetof(CPUX86State, fpip));
    }
    return;

 illegal_op:
    gen_illegal_opcode(s);
}
