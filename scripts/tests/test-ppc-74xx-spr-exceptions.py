#!/usr/bin/env python3
"""Guard the 74xx undefined-SPR program exception classification."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
translate = (root / "target/ppc/translate.c").read_text()
excp = (root / "target/ppc/excp_helper.c").read_text()

for start, end in (
    ("static inline void gen_op_mfspr(", "static void gen_mfspr("),
    ("static void gen_mtspr(", "/* setb */"),
):
    fn = translate.split(start, 1)[1].split(end, 1)[0]
    guard = fn.index("ctx->excp_model == POWERPC_EXCP_74xx")
    assert "ctx->spr_cb[sprn].name == NULL" in fn[guard:]
    assert guard < fn.index("gen_exception_err(ctx, POWERPC_EXCP_PROGRAM,", guard)
    assert "POWERPC_EXCP_INVAL | POWERPC_EXCP_INVAL_SPR" in fn[guard:]
    assert guard < fn.index("if (sprn & 0x10)")
    assert "SPR_NOACCESS" in fn[:guard]

assert "powerpc_excp_t excp_model;\n#if defined(TARGET_PPC64)" in translate
assert "ctx->excp_model = env->excp_model;\n#if defined(TARGET_PPC64)" in translate
handler = excp.split("static void powerpc_excp_74xx(", 1)[1].split(
    "static void ", 1)[0]
assert "excp = POWERPC_EXCP_PROGRAM;" in handler
assert "msr |= 0x00080000;" in handler
assert "msr |= 0x00040000;" in handler
assert "((target_ulong)1 << MSR_EP)" in handler
assert "((target_ulong)1 << MSR_ILE)" in handler
print("74xx SPR exception source guards passed")
