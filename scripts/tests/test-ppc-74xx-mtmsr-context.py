#!/usr/bin/env python3
"""Guard full 74xx mtmsr local TLB synchronization and interrupt exit."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
src = (root / "target/ppc/translate.c").read_text()
fn = src.split("static void gen_mtmsr(", 1)[1].split("/* mtspr */", 1)[0]
flush = fn.index("gen_check_tlb_flush(ctx, false);")
store = fn.index("gen_helper_store_msr(tcg_env, t0);")
assert "ctx->excp_model == POWERPC_EXCP_74xx" in fn[:flush]
assert "!(ctx->opcode & 0x00010000)" in fn[:flush]
assert fn.index("CHK_SV(ctx);") < flush < store
assert fn.index("gen_update_nip(ctx, ctx->base.pc_next);") < store
assert store < fn.index("ctx->base.is_jmp = DISAS_EXIT_UPDATE;")
helper = src.split("static inline void gen_check_tlb_flush(", 1)[1].split(
    "#else", 1)[0]
assert "offsetof(CPUPPCState, tlb_need_flush)" in helper
assert "TCG_COND_EQ, t, 0, l" in helper
assert "gen_helper_check_tlb_flush_local(tcg_env);" in helper
print("74xx mtmsr source guards passed")
