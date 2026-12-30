#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise optional argument lists under the selected GNU Bash."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
BASH = os.environ.get("WHP_TEST_BASH", "/bin/bash")


def source(path):
    return (ROOT / path).read_text()


def function(path, name):
    text = source(path)
    start = text.index(name + "()\n{")
    return text[start:text.index("\n}\n", start) + 3]


class BashArrayTests(unittest.TestCase):
    def run_bash(self, script):
        env = dict(os.environ)
        for name in ("BASH_ENV", "ENV", "SHELLOPTS", "BASHOPTS", "POSIXLY_CORRECT"):
            env.pop(name, None)
        result = subprocess.run(
            [BASH, "--noprofile", "--norc", "-eu", "-o", "pipefail", "-c", script],
            capture_output=True, text=True, env=env, timeout=20,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.splitlines()

    def test_build_script_syntax(self):
        paths = [ROOT / "builder.bash"]
        for pattern in ("scripts/macos-*.bash", "scripts/bootstrap-*.bash",
                        "scripts/whp-build/*.bash"):
            paths.extend(ROOT.glob(pattern))
        for path in sorted(paths):
            with self.subTest(path=path.relative_to(ROOT)):
                result = subprocess.run([BASH, "--noprofile", "--norc", "-n", str(path)],
                                        capture_output=True, text=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_macos_abi_regex_captures(self):
        path = shlex.quote(str(ROOT / "scripts/whp-build/macos-target-abi.bash"))
        result = self.run_bash(f"source {path}\n" + """
macos_default_deployment_version 27.3.1
macos_native_triple arm64e 27.3
macos_target_abi_key arm64e-apple-macosx27.3
darwin_target_identity aarch64-example-darwin26.3
if macos_target_abi_key arm64e-apple-ios27.3; then exit 1; fi
if macos_default_deployment_version 27x3; then exit 1; fi
""")
        self.assertEqual(result, ["27.3", "arm64e-apple-macosx27.3",
                                  "arm64e-apple-macosx27.3.0",
                                  "aarch64-example-darwin26.3"])

    def test_macos_empty_link_flags(self):
        text = "\n".join(function("scripts/macos-builder.bash", name) for name in
                         ("normalize_macho_thread_flags", "validate_macho_thread_flags"))
        result = self.run_bash(text + """
unset LDFLAGS
normalize_macho_thread_flags
validate_macho_thread_flags
LDFLAGS='-L/example -lm'
normalize_macho_thread_flags
validate_macho_thread_flags
printf '%s\\n' "$LDFLAGS"
LDFLAGS='--threads=2 -lm'
normalize_macho_thread_flags
printf '%s\\n' "$LDFLAGS"
""")
        self.assertEqual(result, ["-L/example -lm", "-Wl,--threads=2 -lm"])

    def test_all_cpu_flags_filtered(self):
        path = shlex.quote(str(ROOT / "scripts/whp-build/host-cpu-tuning.bash"))
        result = self.run_bash(f"source {path}\n" + """
CFLAGS='-mtune=apple-a18-pro -march armv8-a'
whp_strip_host_cpu_tuning_from CFLAGS
printf '<%s>\\n' "$CFLAGS"
CFLAGS='-O3 -fno-inline'
whp_strip_host_performance_overrides_from CFLAGS
printf '<%s>\\n' "$CFLAGS"
CFLAGS='-mtune=apple-a18-pro -D KEEP -O2'
whp_strip_host_cpu_tuning_from CFLAGS
whp_strip_host_performance_overrides_from CFLAGS
printf '<%s>\\n' "$CFLAGS"
CFLAGS='   '
whp_strip_host_cpu_tuning_from CFLAGS
printf '<%s>\\n' "$CFLAGS"
""")
        self.assertEqual(result, ["<>", "<>", "<-D KEEP>", "<>"])

    def check_optional_arguments(self, block, capture, required=()):
        arrays = set(re.findall(r"\$\{(\w+)\[@\]", block))
        scalars = set(re.findall(r"\$(?:\{(\w+)\}|(\w+))", block))
        setup = "\n".join(f"{a or b}=fixture" for a, b in sorted(scalars)
                          if (a or b) not in arrays)
        for populated in (False, True):
            with self.subTest(populated=populated):
                init = "\n".join(
                    f"{name}=(" + (f"'-D{name}=value with spaces' '-D{name}=second'" if populated or name in required else "") + ")"
                    for name in sorted(arrays)
                )
                args = self.run_bash(setup + "\n" + init + "\n" + capture(block))
                self.assertNotIn("<>", args)
                for name in arrays:
                    for value in ("value with spaces", "second"):
                        expected = f"<-D{name}={value}>"
                        self.assertEqual(args.count(expected), int(populated or name in required))

    def test_native_llvm_optional_cmake_arguments(self):
        text = source("scripts/bootstrap-native-clang.bash")
        start = text.index("\ncmake_args=(\n") + 1
        block = text[start:text.index("\n)\n", start) + 2]
        self.check_optional_arguments(
            block, lambda block: block + '\nprintf "<%s>\\n" "${cmake_args[@]}"',
            required=("cmake_compiler_launcher_args", "bootstrap_linker_args"))

    def test_powerpc_clang_and_lld_optional_cmake_arguments(self):
        for file, first in (
            ("bootstrap-powerpc-clang-base.bash", '"$whp_llvm_cmake_cmd" -S '),
            ("bootstrap-powerpc-clang-core.bash", "cmake -S "),
        ):
            text = source("scripts/" + file)
            start = text.index("\n" + first) + 1
            block = text[start:text.index("\n\n", start)]
            with self.subTest(file=file):
                self.check_optional_arguments(
                    block, lambda block: block.replace(first, 'printf "<%s>\\n" -S ', 1))

    def test_macos_sdk_probe_with_or_without_arch(self):
        text = source("scripts/macos-builder.bash")
        start = text.index("sdk_probe_arch=()")
        end = text.index("unset sdk_probe_arch", start) + len("unset sdk_probe_arch")
        for compiler in ("gcc", "clang"):
            with self.subTest(compiler=compiler):
                out = self.run_bash(
                    f"MACOS_EFFECTIVE_COMPILER_FAMILY={compiler}\n" +
                    """
CC=fixture_compiler
CXX=fixture_compiler
WHP_MACOS_ARCH=arm64e
SDKROOT='/SDK with spaces'
MACOSX_DEPLOYMENT_TARGET=15.0
fixture_compiler() { cat >/dev/null; printf '<%s>\\n' "$@"; }
""" + text[start:end])
                self.assertNotIn("<>", out)
                self.assertEqual(out.count("</SDK with spaces>"), 2)
                self.assertEqual(out.count("<-arch>"), 2 if compiler == "clang" else 0)
                self.assertEqual(out.count("<arm64e>"), 2 if compiler == "clang" else 0)

    def test_optional_linker_probe_flags(self):
        path = shlex.quote(str(ROOT / "scripts/whp-build/prepare-mold.bash"))
        self.assertEqual(self.run_bash(f"source {path}\n" + """
unset CPPFLAGS CFLAGS CXXFLAGS LDFLAGS
whp_mold_compiler_command() {
    WHP_MOLD_CC_CMD=(fixture_compiler)
}
fixture_compiler() {
    local output
    for arg in "$@"; do
        [[ "$arg" != "" ]] || return 1
        if [[ "${previous:-}" == -o ]]; then output=$arg; fi
        previous=$arg
    done
    printf '#!/bin/sh\\nexit 0\\n' > "$output"
    chmod +x "$output"
}
whp_linker_driver_probe system
printf 'linked\\n'
"""), ["linked"])


if __name__ == "__main__":
    unittest.main()
