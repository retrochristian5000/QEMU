#!/usr/bin/env python3
"""Guard local isync synchronization and translation-block termination."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
src = (root / "target/ppc/translate.c").read_text()
fn = src.split("static void gen_isync(", 1)[1].split("static void ", 1)[0]
assert "if (!ctx->pr || ctx->excp_model == POWERPC_EXCP_74xx)" in fn
assert fn.index("gen_check_tlb_flush(ctx, false);") < fn.index(
    "tcg_gen_mb(TCG_MO_ALL | TCG_BAR_SC);")
assert fn.index("tcg_gen_mb(") < fn.index("DISAS_EXIT_UPDATE")
helper = src.split("static inline void gen_check_tlb_flush(", 1)[1].split(
    "#else", 1)[0]
assert "if (!ctx->lazy_tlb_flush)" in helper
assert "if (!global) {\n        tcg_gen_andi_i32(t, t, TLB_NEED_LOCAL_FLUSH);" in helper
assert helper.index("tcg_gen_andi_i32") < helper.index("tcg_gen_brcondi_i32")
assert "gen_helper_check_tlb_flush_global(tcg_env);" in helper
assert "gen_helper_check_tlb_flush_local(tcg_env);" in helper
print("74xx isync source guards passed")
