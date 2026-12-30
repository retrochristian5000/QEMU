#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Guard ARM64e Mach-O LLD admission against rebase-only false positives.

The native link probe is exercised on macOS with the selected Clang + ld64.lld.
This portable check guards its producer/consumer binding topology and the
pinned LLVM Mach-O decoder dependency; it is not a substitute for that link.
"""

from pathlib import Path
import os
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
probe = (ROOT / "scripts/whp-build/arm64e-lld-probe.bash").read_text(
    encoding="utf-8"
)
policy = (ROOT / "scripts/macos-arch-policy.bash").read_text(
    encoding="utf-8"
)
bootstrap = (ROOT / "scripts/bootstrap-native-clang.bash").read_text(
    encoding="utf-8"
)
decoder = (
    "lld/test/MachO/Inputs/arm64e-auth-metadata.py"
)
source = probe.split("cat > \"$probe_dir/consumer.s\" <<'ASM'", 1)[1].split(
    "\nASM\n", 1
)[0]

# The original local-rebase-only test remains active. The new consumer must
# contain *four* authenticated same-image rebases followed by four imported
# authenticated binds for all four PAC keys, diverse discriminator values,
# and address diversity on alternating slots. Order matters to the decoder.
assert "arm64e PAC probe: expected 4 authenticated rebases" in probe
expected = (
    ("ia", 42, True),
    ("ib", 513, False),
    ("da", 7, True),
    ("db", 65535, False),
)
slots = re.findall(
    r"^\.quad (_whp_auth_(?:local|external))@AUTH\((ia|ib|da|db),"
    r"(\d+)(,addr)?\)$",
    source, re.MULTILINE,
)
assert len(slots) == 8, slots
for index, (symbol, key, diversity, address) in enumerate(slots):
    assert symbol == ("_whp_auth_local" if index < 4
                      else "_whp_auth_external")
    exp_key, exp_div, exp_addr = expected[index % 4]
    assert (key, int(diversity), bool(address)) == (
        exp_key, exp_div, exp_addr
    )

assert ".globl _whp_auth_caller" in source
assert "bl _whp_auth_external" in source
assert 'cat > "$probe_dir/provider.s"' in probe
assert '"$probe_dir/provider.o" -o "$probe_dir/libwhp_auth_provider.dylib"' in probe
assert '-dylib -fixup_chains -install_name @rpath/libwhp_auth_consumer.dylib' in probe
assert '"$probe_dir/consumer.o" "$probe_dir/libwhp_auth_provider.dylib"' in probe
assert '-o "$probe_dir/libwhp_auth_consumer.dylib"' in probe
assert decoder in probe
assert '[[ ! -f "$auth_decoder" ]]' in probe
assert 'python3 "$auth_decoder" "$probe_dir/libwhp_auth_consumer.dylib"' in probe
assert "ARM64e LLD PAC imported bind or local rebase metadata invalid" in probe
assert "ARM64e LLD PAC consumer dylib bind link failed" in probe
assert "ARM64e LLD PAC consumer lost USERLAND24 or imported symbol" in probe
assert 'grep -Fq \'_whp_auth_external\'' in probe
assert 'grep -Fq \'DYLD_CHAINED_PTR_ARM64E_USERLAND24\'' in probe
assert "ARM64e LLD imported branch lost authenticated BRAA stub" in probe
assert "--section=__TEXT,__auth_stubs" in probe
assert "braa[[:space:]]+x16," in probe

# Both binary and SDK text-stub providers with ordinary ARM64 exports
# must traverse the same authenticated bind checks as an ARM64e provider.
assert ' -arch arm64 -isysroot "$sdkroot"' in probe
assert '"$probe_dir/provider-arm64.o" -o "$probe_dir/libwhp_auth_plain.dylib"' in probe
assert 'targets:         [ arm64-macos ]' in probe
assert 'symbols:         [ _whp_auth_external ]' in probe
assert 'for provider in "$probe_dir/libwhp_auth_plain.dylib" "$probe_dir/libwhp_auth_plain.tbd"; do' in probe
assert '"$probe_dir/consumer.o" "$provider"' in probe
assert 'python3 "$auth_decoder" "$mixed"' in probe
assert 'ARM64e LLD lost authenticated stub for ARM64 import' in probe

# ld64.lld treats presence of the environment variable as strict mode,
# including a value of "0". Explain this before attempting compilation.
# sys.executable is present on both macOS and Linux, unlike /bin/false.
# No tool may be invoked while strict mode is set, even when tool paths
# are missing. In particular, invalid prerequisites must not mask the
# actionable strict-mode diagnostic.
probe_script = ROOT / "scripts/whp-build/arm64e-lld-probe.bash"
missing_tool = ROOT / "nonexistent-arm64e-lld-test-tool"
assert not missing_tool.exists()
for tool in (sys.executable, str(missing_tool)):
    for value in ("", "0", "1"):
        env = dict(os.environ, LD_DYLIB_CPU_SUBTYPES_MUST_MATCH=value)
        strict_result = subprocess.run(
            ["bash", str(probe_script), tool, str(ROOT), "26.0", tool, tool],
            env=env, capture_output=True, text=True, check=False,
        )
        assert strict_result.returncode == 1, strict_result
        assert ("unset it to admit compatible ARM64 dylib imports"
                in strict_result.stderr), strict_result

# Normal mode must still fail on missing prerequisites, not admit a
# linker just because its strict-mode environment variable is absent.
env = os.environ.copy()
env.pop("LD_DYLIB_CPU_SUBTYPES_MUST_MATCH", None)
missing_result = subprocess.run(
    ["bash", str(probe_script), sys.executable, str(ROOT), "26.0",
     str(missing_tool), sys.executable],
    env=env, capture_output=True, text=True, check=False,
)
assert missing_result.returncode == 1, missing_result
assert "ARM64e LLD PAC probe prerequisites unavailable" in missing_result.stderr
assert "unset it" not in missing_result.stderr

# Every LLD selection path must still call the shared probe. On a failing
# imported bind, don't promote arm64e to the native Mach-O linker.
assert 'whp_bootstrap_arm64e_lld_auth_probe' in bootstrap
assert "whp-build/arm64e-lld-probe.bash" in bootstrap
assert policy.count("whp-build/arm64e-lld-probe.bash") == 2
assert 'WHP_ARM64E_USE_LLD' in policy

result = subprocess.run(
    ["bash", "-n", str(ROOT / "scripts/whp-build/arm64e-lld-probe.bash")],
    capture_output=True, text=True, check=False,
)
assert result.returncode == 0, result.stderr

print("ARM64e Mach-O LLD authenticated rebases/imported binds gate: verified")
