#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify arm64e helper pointer ownership and cross-compile PAC boundaries."""

import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
common = (root / "tcg/tcg.c").read_text()
native = (root / "tcg/aarch64/tcg-target.c.inc").read_text()
interpreter = (root / "tcg/tci/tcg-target.c.inc").read_text()
runtime = (root / "tcg/tci.c").read_text()

assert "tcg_out_call(s, tcg_call_func(op), info);" in common
assert "defined(__PTRAUTH__)" not in common + native
assert "ptrauth_strip(" not in common
assert "tcg_ptrauth_init_ldst_helpers" not in common
assert "new_pool_l2(s, 20, s->code_ptr, 0, (uintptr_t)func" in interpreter
assert "ffi_call(cif, func, stack, call_slots)" in runtime

start = native.index("static void tcg_out_call_int(")
end = native.index("\n}", start)
emit = native[start:end]
assert emit.index("ptrauth_strip(") < emit.index("tcg_pcrel_diff(")
assert "tcg_out_call_int(s, target);" in native
assert "tcg_out_call_int(s, qemu_ld_helpers[" in native
assert "tcg_out_call_int(s, qemu_st_helpers[" in native

# Isolate the actual pointer conversion and native JIT entry helper.
strip = re.search(r"target = ptrauth_strip\([^;]+;", emit).group()
start = common.index("static inline tcg_prologue_fn *tcg_ptrauth_sign_jit_entry(")
end = common.index("\n}", start) + 2
sign = common[start:end]
harness = """
#if defined(__arm64e__)
#include <ptrauth.h>
#endif
typedef void tcg_insn_unit;
typedef void tcg_prologue_fn(void);
""" + sign + """
const void *native_target(const tcg_insn_unit *target)
{
#if defined(__arm64e__)
    """ + strip + """
#endif
    return target;
}
tcg_prologue_fn *jit_entry(const void *entry)
{
    return tcg_ptrauth_sign_jit_entry(entry);
}
"""

with tempfile.TemporaryDirectory(prefix="tcg-arm64e-") as directory:
    src = Path(directory) / "calls.c"
    src.write_text(harness)
    for arch in ("arm64e", "arm64"):
        asm = subprocess.check_output(
            [os.environ.get("CLANG", "clang"), "-target",
             arch + "-apple-macos12", "-O2", "-Wall", "-Wextra",
             "-Werror", "-S", str(src), "-o", "-"], text=True)
        if arch == "arm64e":
            assert re.search(r"\bxpaci\b", asm), asm
            assert re.search(r"\bpaciza\b", asm), asm
        else:
            assert not re.search(r"\b(?:xpaci|paciza)\b", asm), asm

print("ARM64/ARM64e native and TCI helper pointer boundaries verified")
