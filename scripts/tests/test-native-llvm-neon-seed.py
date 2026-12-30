#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Hermetic seed-compiler NEON resource-header admission regression."""

import os
import platform
import sys
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BOOTSTRAP = ROOT / "scripts" / "bootstrap-native-clang.bash"


def function_source(name):
    script = BOOTSTRAP.read_text(encoding="utf-8")
    start = script.index(name + "()\n{")
    end = script.index("\n}\n", start) + len("\n}\n")
    return script[start:end]


def run_probe(function, compiler, environ, language="c"):
    program = "\n".join([
        "set -e",
        "darwin_cmake_arch=arm64e",
        "sdkroot=/fake/MacOSX.sdk",
        "deployment_target=15.0",
        function,
        f'macos_seed_has_neon "{compiler}" "{language}" "$WHP_NEON_TEST_LIPO"',
    ])
    return subprocess.run(
        ["bash", "-c", program], env=environ, capture_output=True,
        text=True, check=False,
    )


with tempfile.TemporaryDirectory(prefix="whp-native-neon-seed-") as temporary:
    root = Path(temporary)
    resource = root / "resources"
    headers = resource / "include"
    headers.mkdir(parents=True)
    fake = root / "clang"
    fake.write_text("""#!/usr/bin/env python3
import os
import platform
import sys
from pathlib import Path
import sys

args = sys.argv[1:]
if args == ['-print-resource-dir']:
    print(os.environ['WHP_NEON_TEST_RESOURCE'])
    sys.exit(0)
source = sys.stdin.read()
valid = all((
    '-arch' in args,
    'arm64e' in args,
    '-isysroot' in args,
    '/fake/MacOSX.sdk' in args,
    '-Werror' in args,
    '-c' in args,
    '-O2' in args,
    '-DNDEBUG' in args,
    '-fsyntax-only' not in args,
    '-mmacosx-version-min=15.0' in args,
    source.splitlines() == [
        '#include <arm_neon.h>',
        '#ifndef __ARM_NEON',
        '#error missing AArch64 NEON support',
        '#endif',
        'uint8x16_t whp_seed_neon_xor(uint8x16_t a, uint8x16_t b) {',
        '    return veorq_u8(a, b);',
        '}',
    ],
    os.environ.get('CPATH') is None,
))
if not valid:
    sys.exit(1)
mode = os.environ.get('WHP_NEON_TEST_MODE', 'ok')
if mode == 'backend-failure':
    sys.exit(70)
if mode != 'no-object':
    Path(args[args.index('-o') + 1]).write_text(
        '' if mode == 'empty-object' else 'object')
sys.exit(0)
""", encoding="utf-8")
    fake.chmod(0o755)
    lipo = root / "lipo"
    lipo.write_text("""#!/bin/sh
[ "$1" = -archs ] && [ -s "$2" ] || exit 1
case "${WHP_NEON_TEST_MODE:-ok}" in
    wrong-arch) echo arm64 ;;
    universal) echo 'arm64e arm64' ;;
    lipo-failure) exit 1 ;;
    *) echo ' arm64e ' ;;
esac
""", encoding="utf-8")
    lipo.chmod(0o755)
    env = {
        **os.environ, "WHP_NEON_TEST_LIPO": str(lipo), "WHP_NEON_TEST_RESOURCE": str(resource),
        "CPATH": "/poison/target/headers",
    }
    probe = function_source("macos_neon_codegen_usable") + function_source("macos_seed_has_neon")
    assert run_probe(probe, fake, env).returncode != 0, (
        "missing compiler resource header was accepted"
    )
    (headers / "arm_neon.h").write_text("/* generated fixture */\n", encoding="utf-8")
    for language in ("c", "c++"):
        result = run_probe(probe, fake, env, language)
        assert result.returncode == 0, (language, result.stderr)
        for mode in ("backend-failure", "no-object", "empty-object",
                     "wrong-arch", "universal", "lipo-failure"):
            result = run_probe(probe, fake, dict(env, WHP_NEON_TEST_MODE=mode),
                               language)
            assert result.returncode != 0, (language, mode)
    (headers / "arm_neon.h").unlink()
    assert run_probe(probe, fake, env).returncode != 0

# A fixed Apple lipo path must not override a functional selected inspector.
with tempfile.TemporaryDirectory(prefix="whp-native-lipo-") as tmp:
    root = Path(tmp)
    obj = root / "object"
    obj.touch()
    explicit = root / "selected lipo"
    explicit.write_text("#!/bin/sh\nprintf 'arm64e\\n'\n")
    explicit.chmod(0o755)
    path_tool = root / "llvm-lipo"
    path_tool.write_text("#!/bin/sh\nprintf 'arm64\\n'\n")
    path_tool.chmod(0o755)
    fallback = root / "xcode lipo"
    fallback.write_text("#!/bin/sh\nprintf 'arm64e\\n'\n")
    fallback.chmod(0o755)
    program = (
        'source "$1"; TOOLCHAIN_DIR="$2"; shift 2\n'
        'whp_apple_find_tool() { printf "%s\\n" "$WHP_TEST_FALLBACK"; }\n'
        + function_source("native_llvm_macho_archs") +
        '\nnative_llvm_macho_archs "$1"'
    )
    env = dict(os.environ, PATH=f"{root}:/usr/bin:/bin", WHP_TEST_FALLBACK=str(fallback))
    env.pop("LIPO", None)
    def inspect(**settings):
        return subprocess.run(
            ["bash", "-c", program, "fixture",
             str(ROOT / "scripts/whp-build/shell-functions.sh"), str(root / "old"), str(obj)],
            env=dict(env, **settings), capture_output=True, text=True, check=False)
    selected = inspect(LIPO=str(explicit))
    assert selected.returncode == 0 and selected.stdout.strip() == "arm64e", selected
    # A successful wrong-architecture report is authoritative; do not retry
    # another provider merely because its answer is more convenient.
    wrong = inspect()
    assert wrong.returncode == 0 and wrong.stdout.strip() == "arm64", wrong
    path_tool.write_text("#!/bin/sh\nexit 1\n")
    previous = root / "old/bin/llvm-lipo"
    previous.parent.mkdir(parents=True)
    previous.write_text("#!/bin/sh\nprintf 'arm64e\\n'\n")
    previous.chmod(0o755)
    cached = inspect()
    assert cached.returncode == 0 and cached.stdout.strip() == "arm64e", cached
    previous.unlink()
    failed = inspect(LIPO=str(root / "missing"))
    assert failed.returncode != 0 and "no usable Mach-O architecture inspector" in failed.stderr
    # The chosen Python computes the hash, not an assumed /usr/bin/shasum.
    header = root / "SDK/usr/include/TargetConditionals.h"
    header.parent.mkdir(parents=True)
    header.write_bytes(b"fixture")
    import hashlib
    result = subprocess.run(
        ["bash", "-c", function_source("native_llvm_sdk_header_fingerprint") +
         '\nnative_llvm_sdk_header_fingerprint "$1"', "fixture", str(root / "SDK")],
        env=dict(os.environ, PYTHON=sys.executable), capture_output=True, text=True, check=True)
    assert result.stdout.strip() == hashlib.sha256(b"fixture").hexdigest()

bootstrap = BOOTSTRAP.read_text(encoding="utf-8")
assert bootstrap.index("macos_seed_has_neon()") < bootstrap.index(
    '"$cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution'
)
assert bootstrap.index("native_neon_headers_usable()") < bootstrap.index(
    'if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0'
)
assert 'native_neon_headers_usable "$prefix" || return 1' in bootstrap
print("native LLVM seed NEON object admission: verified (C/C++, 12 rejection cases)")

if "--native" in sys.argv:
    assert platform.system() == "Darwin" and platform.machine() == "arm64"
    sdk = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-path"],
                                  text=True).strip()
    lipo = subprocess.check_output(["xcrun", "--find", "lipo"], text=True).strip()
    probe = function_source("macos_neon_codegen_usable") + function_source("macos_seed_has_neon")
    for arch in ("arm64", "arm64e"):
        for driver, language in (("clang", "c"), ("clang++", "c++")):
            compiler = subprocess.check_output(["xcrun", "--find", driver],
                                               text=True).strip()
            program = ("set -euo pipefail\n" + probe +
                       '\ndarwin_cmake_arch="$1"; sdkroot="$2"; deployment_target=15.0\n'
                       'macos_seed_has_neon "$3" "$4" "$5"')
            subprocess.run(["bash", "-c", program, "--", arch, sdk,
                            compiler, language, lipo], check=True)
    print("Apple SDK seed NEON object generation: C/C++ arm64 and arm64e passed")
