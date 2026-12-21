#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify WHP forbids unsigned C++ virtual calls in the ARM64e build lane.

The production macOS policy function is extracted, executed, and tested
against all compiler and flag sources. Object-level Clang++ verification
lives in test-arm64e-object-emission.py and macOS native toolchain CI.
"""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]
policy = (ROOT / "scripts/macos-arch-policy.bash").read_text(
    encoding="utf-8"
)
builder = (ROOT / "scripts/macos-builder.bash").read_text(
    encoding="utf-8"
)
start = policy.index("\nwhp_macos_audit_arm64e_codegen_flags()\n{") + 1
end = policy.index("\n}\n", start) + 2
source = policy[start:end]
assert "whp_macos_audit_arm64e_codegen_flags || exit 1" in builder
assert builder.index("whp_macos_audit_arm64e_codegen_flags || exit 1") < (
    builder.index("whp_macos_audit_linker_driver_flags || exit 1")
)
assert "-fno-ptrauth-calls" in source
# The object-level regression must inspect the actual virtual-dispatch
# function, not accept a PAC instruction emitted by an unrelated function.
object_test = (ROOT / "scripts/tests/test-arm64e-object-emission.py").read_text(
    encoding="utf-8"
)
assert 'def disassemble_symbol(objdump, path, symbol):' in object_test
assert '"--disassemble-symbols=" + symbol' in object_test
assert object_test.count('"_whp_virtual")') == 5
assert 'def emit_darwin_arch(cc, initial_target, selected_arch, source, output):' in object_test
assert 'initial_target, "-arch", selected_arch' in object_test
assert 'secure_dis = disassemble_symbol(' in object_test
assert 'unsafe_dis = disassemble_symbol(' in object_test

assert "whp_macos_audit_arm64e_codegen_flags()" in source

variables = ("CC", "CXX", "OBJC", "CFLAGS", "CXXFLAGS",
             "OBJCFLAGS", "CPPFLAGS", "LDFLAGS")
dangerous_flags = (
    "-fno-ptrauth-calls",
    "-fno-ptrauth-vtable-pointer-address-discrimination",
    "-fno-ptrauth-vtable-pointer-type-discrimination",
    "-fno-ptrauth-type-info-vtable-pointer-discrimination",
    "-fptrauth-function-pointer-type-discrimination",
    "-fno-ptrauth-intrinsics",
    "-fno-ptrauth-objc-isa",
    "-fno-ptrauth-objc-class-ro",
    "-fno-ptrauth-objc-interface-sel",
)


def run_case(arch, flags=None):
    env = os.environ.copy()
    for variable in variables:
        env.pop(variable, None)
    for variable in ("BASH_ENV", "ENV", "SHELLOPTS", "BASHOPTS",
                     "POSIXLY_CORRECT"):
        env.pop(variable, None)
    env["WHP_MACOS_ARCH"] = arch
    env.update(flags or {})
    return subprocess.run(
        ["bash", "--noprofile", "--norc", "-c",
         source + "\nwhp_macos_audit_arm64e_codegen_flags"],
        env=env, capture_output=True, text=True, check=False,
    )


for arch in ("arm64e", "arm64", "x86_64", "auto"):
    result = run_case(arch)
    assert result.returncode == 0, (arch, result.stderr)

for variable in variables:
    prefix = "clang++ " if variable in ("CXX", "CC", "OBJC") else "-O2 "
    for dangerous_flag in dangerous_flags:
        flag = prefix + dangerous_flag
        result = run_case("arm64e", {variable: flag})
        assert result.returncode != 0, (variable, flag, result.stderr)
        assert variable in result.stderr, (variable, flag, result.stderr)
        assert dangerous_flag in result.stderr, (variable, flag, result.stderr)

        # These flags must not block ordinary arm64 compilation.
        result = run_case("arm64", {variable: flag})
        assert result.returncode == 0, (variable, flag, result.stderr)

    for compatible_flag in ("-fno-omit-frame-pointer",
                            "-fno-ptrauth-function-pointer-type-discrimination"):
        result = run_case("arm64e", {variable: prefix + compatible_flag})
        assert result.returncode == 0, (variable, compatible_flag, result.stderr)

# No global ban on return-address policy: there are distinct PAC operations.
# We specifically reject the option that defeats arm64e indirect call ABI.
for local_flag in ("-fno-ptrauth-returns", "-fno-ptrauth-auth-traps",
                   "-fno-ptrauth-indirect-gotos"):
    assert run_case("arm64e", {"CXXFLAGS": "-O2 " + local_flag}).returncode == 0

# TCG signs its JIT entry through <ptrauth.h>, which is a no-op without the
# intrinsics; the source must refuse that combination itself.
tcg = (ROOT / "tcg/tcg.c").read_text(encoding="utf-8")
assert ("#if __has_feature(ptrauth_calls) != __has_feature(ptrauth_intrinsics)"
        in tcg)

# The effective-flag check asks each compiler, so it must run after QEMU's
# arch flags are appended and cover every language with its own flags.
start = policy.index("\nwhp_macos_verify_arm64e_language_abi()\n{") + 1
end = policy.index("\n}\n", start) + 2
abi_source = policy[start:end]
assert builder.index("whp_macos_verify_arm64e_language_abi || exit 1") > (
    builder.index('whp_append_flag "$variable" "-arch $WHP_MACOS_ARCH"'))

import tempfile
with tempfile.TemporaryDirectory() as tmp:
    fake = Path(tmp, "fake-clang")
    fake.write_text(
        "#!/bin/sh\n"
        "lang=; prev=; out=; asm=0\n"
        "for arg; do\n"
        "  [ \"$prev\" = -x ] && lang=$arg\n"
        "  [ \"$prev\" = -o ] && out=$arg\n"
        "  [ \"$arg\" = -S ] && asm=1\n"
        "  prev=$arg\n"
        "done\n"
        # Code generation probe: emit what the flags would leave behind.
        'if [ "$asm" = 1 ]; then\n'
        '  case " $* " in\n'
        '    *" -nopauth-test "*) body="\\tadrp x8, _p@PAGE\\n\\tblr x8\\n\\tret" ;;\n'
        '    *" -noreturns-test "*) body="\\tpaciza x16\\n\\tblraaz x8\\n\\tret" ;;\n'
        '    *) body="\\tpacibsp\\n\\tpaciza x16\\n\\tblraaz x8\\n\\tretab" ;;\n'
        '  esac\n'
        '  printf "_f:\\n$body\\n" > "$out"\n'
        '  exit 0\n'
        'fi\n'
        'cat > "$PROBE_DIR/$lang"\n'
        'case " $* " in *" $FAIL_ON "*) echo "#error from $lang" >&2; exit 1;; esac\n'
        "exit 0\n")
    fake.chmod(0o755)

    def run_abi(arch, fail_on="", **flags):
        env = {"PATH": os.environ["PATH"], "WHP_MACOS_ARCH": arch,
               "PROBE_DIR": tmp, "FAIL_ON": fail_on or "never-matches",
               "CC": str(fake), "CXX": str(fake), "OBJC": str(fake)}
        env.update(flags)
        return subprocess.run(
            ["bash", "--noprofile", "--norc", "-c",
             abi_source + "\nwhp_macos_verify_arm64e_language_abi"],
            env=env, capture_output=True, text=True, check=False)

    result = run_abi("arm64e")
    assert result.returncode == 0, result.stderr
    probes = {lang: Path(tmp, lang).read_text() for lang in
              ("c", "c++", "objective-c")}
    for lang, text in probes.items():
        for feature in ("ptrauth_calls", "ptrauth_intrinsics"):
            assert f"!__has_feature({feature})" in text, (lang, feature)
        assert "__has_feature(ptrauth_function_pointer_type_discrimination)" in text
    assert "ptrauth_vtable_pointer_type_discrimination" in probes["c++"]
    assert "ptrauth_vtable_pointer_type_discrimination" not in probes["c"]
    assert "ptrauth_objc_isa" in probes["objective-c"]

    # Each language is checked with its own flag variable.
    result = run_abi("arm64e", fail_on="-ptrauth-test", CXXFLAGS="-ptrauth-test")
    assert result.returncode != 0
    assert "CXX with CXXFLAGS" in result.stderr, result.stderr
    result = run_abi("arm64e", fail_on="-ptrauth-test", OBJCFLAGS="-ptrauth-test")
    assert "OBJC with OBJCFLAGS" in result.stderr, result.stderr
    # Feature macros survive a CPU override such as -Xarch_arm64e
    # -mcpu=generic in CPPFLAGS; the generated code does not.
    result = run_abi("arm64e", CPPFLAGS="-nopauth-test")
    assert result.returncode != 0
    assert "CC with CPPFLAGS and CFLAGS drops ARM64e" in result.stderr, result.stderr
    result = run_abi("arm64e", OBJCFLAGS="-nopauth-test")
    assert "OBJC with OBJCFLAGS drops ARM64e signed-pointers" in result.stderr, result.stderr
    # Return signing stays a local, user-owned choice.
    result = run_abi("arm64e", CPPFLAGS="-noreturns-test")
    assert result.returncode == 0, result.stderr
    # Ordinary arm64 builds are not probed.
    assert run_abi("arm64", fail_on="-ptrauth-test",
                   CFLAGS="-ptrauth-test").returncode == 0

# Exercise the real symbol filtering helper with a minimal llvm-objdump
# rendering. This catches invalid regex escapes without needing a Mac SDK.
import importlib.util
from unittest import mock

spec = importlib.util.spec_from_file_location(
    "whp_arm64e_object_emission",
    ROOT / "scripts/tests/test-arm64e-object-emission.py",
)
object_module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(object_module)
with mock.patch.object(
        object_module, "run",
        return_value="0000000000000000 <_whp_virtual>:\n  0: blraa x8, x9\n"):
    parsed = object_module.disassemble_symbol(
        "llvm-objdump", ROOT / "virtual.o", "_whp_virtual")
    assert "blraa" in parsed
with mock.patch.object(
        object_module, "run",
        return_value="0000000000000000 <_wrong_symbol>:\n  0: blraa x8, x9\n"):
    try:
        object_module.disassemble_symbol(
            "llvm-objdump", ROOT / "virtual.o", "_whp_virtual")
    except AssertionError:
        pass
    else:
        raise AssertionError("unrelated C++ symbol passed PAC call filtering")

print("ARM64e Clang++ authenticated-call/discriminator guards and symbol filtering: verified")
