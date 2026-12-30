#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Host-independent regression tests for the Darwin ASan global-link probe."""

from __future__ import annotations

import importlib.util
import os
import pathlib
import subprocess
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROBE = ROOT / "scripts" / "verify-native-asan-darwin.py"
BOOTSTRAP = ROOT / "scripts" / "bootstrap-native-clang.bash"


def load_probe():
    spec = importlib.util.spec_from_file_location("whp_asanglobals", PROBE)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class NativeASanGlobalsTests(unittest.TestCase):
    def setUp(self):
        self.module = load_probe()
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.prefix = pathlib.Path(self.temp.name)
        self.resource = self.prefix / "clang-resource"
        self.runtime = (
            self.resource / "lib" / "darwin" /
            "libclang_rt.asan_osx_dynamic.dylib"
        )
        self.runtime.parent.mkdir(parents=True)
        self.runtime.write_bytes(b"runtime fixture")
        # A real arm64e ASan probe requires llvm-lipo to inspect the runtime.
        (self.prefix / "llvm-lipo").write_text("lipo fixture", encoding="utf-8")
        self.calls = []

    def fake_run(self, cmd):
        command = list(cmd)
        self.calls.append(command)
        if command[-1] == "--print-resource-dir":
            return subprocess.CompletedProcess(command, 0, stdout=str(self.resource))
        if "-archs" in command:
            return subprocess.CompletedProcess(command, 0, stdout="arm64e\n")
        if "--sections" in command:
            return subprocess.CompletedProcess(
                command, 0, stdout="Section { Name: __asan_globals }\n"
            )
        if "-c" in command:
            return subprocess.CompletedProcess(command, 0, stdout="")
        pathlib.Path(command[-1]).write_bytes(b"linked test fixture")
        return subprocess.CompletedProcess(command, 0, stdout="")

    def verify(self, use_lld=True):
        self.module.verify(
            self.prefix / "clang", self.prefix / "llvm-readobj",
            "arm64", self.prefix / "MacOSX.sdk", "15.0", use_lld,
        )

    def test_native_lld_compiles_macho_globals_and_links_with_asan_driver(self):
        with mock.patch.object(self.module, "run", side_effect=self.fake_run):
            self.verify()
        self.assertEqual(len(self.calls), 4)
        self.assertIn("-fsanitize=address", self.calls[1])
        self.assertIn("-c", self.calls[1])
        self.assertIn("--sections", self.calls[2])
        self.assertIn("-fuse-ld=lld", self.calls[3])
        self.assertIn("-fsanitize=address", self.calls[3])

    def test_apple_ld_path_does_not_force_lld(self):
        with mock.patch.object(self.module, "run", side_effect=self.fake_run):
            self.verify(use_lld=False)
        self.assertNotIn("-fuse-ld=lld", self.calls[-1])
        self.assertIn("-fsanitize=address", self.calls[-1])

    def test_missing_compiler_rt_fails_before_compiling(self):
        self.runtime.unlink()
        with mock.patch.object(self.module, "run", side_effect=self.fake_run):
            with self.assertRaisesRegex(RuntimeError, "dylib is missing"):
                self.verify()
        self.assertEqual(len(self.calls), 1)

    def test_missing_macho_global_metadata_is_rejected(self):
        def missing_section(cmd):
            if "--sections" in cmd:
                return subprocess.CompletedProcess(cmd, 0, stdout="no ASan")
            return self.fake_run(cmd)
        with mock.patch.object(self.module, "run", side_effect=missing_section):
            with self.assertRaisesRegex(RuntimeError, "lacks Mach-O __asan_globals"):
                self.verify()

    def test_asan_globals_required_is_diagnosed_not_faked(self):
        def link_error(cmd):
            if "-fsanitize=address" in cmd and "-c" not in cmd:
                return subprocess.CompletedProcess(
                    cmd, 1, stdout="",
                    stderr="ld64.lld: error: undefined symbol: __asan_globals_required",
                )
            return self.fake_run(cmd)
        with mock.patch.object(self.module, "run", side_effect=link_error):
            with self.assertRaisesRegex(RuntimeError, "__asan_globals_required"):
                self.verify()
        self.assertEqual(len(self.calls), 3)

    def test_lld_missing_symbol_isolated_by_successful_apple_ld(self):
        def only_lld_fails(cmd):
            if "-fsanitize=address" in cmd and "-c" not in cmd:
                if "-fuse-ld=lld" in cmd:
                    return subprocess.CompletedProcess(
                        cmd, 1, stdout="",
                        stderr="undefined symbol: __asan_globals_required",
                    )
            return self.fake_run(cmd)
        with mock.patch.object(self.module, "run", side_effect=only_lld_fails):
            with self.assertRaisesRegex(RuntimeError, "Apple ld linked"):
                self.verify()
        self.assertNotIn("-fuse-ld=lld", self.calls[-1])

    def test_arm64e_asan_runtime_accepts_pac_calls_and_detects_overflow(self):
        observed = []

        def executed(cmd, **kwargs):
            observed.append((list(cmd), kwargs))
            self.assertNotIn("DYLD_FALLBACK_LIBRARY_PATH", kwargs["env"])
            self.assertNotIn("DYLD_INSERT_LIBRARIES", kwargs["env"])
            self.assertIn("detect_leaks=0", kwargs["env"]["ASAN_OPTIONS"])
            if pathlib.Path(cmd[0]).name in {"startup", "allocator", "healthy"}:
                return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")
            return subprocess.CompletedProcess(
                cmd, 1, stdout="",
                stderr="ERROR: AddressSanitizer: heap-buffer-overflow",
            )

        with mock.patch.object(self.module, "run", side_effect=self.fake_run):
            with mock.patch.object(self.module.subprocess, "run",
                                   side_effect=executed):
                self.module.verify_runtime(
                    self.prefix / "clang", self.prefix / "clang++", "arm64e",
                    self.prefix / "MacOSX.sdk", "15.0", False,
                )
        self.assertEqual(len(observed), 4)
        self.assertEqual(len(self.calls), 7)
        self.assertEqual(self.calls[2][1], "-archs")
        for command in self.calls[3:]:
            self.assertIn("-arch", command)
            self.assertIn("arm64e", command)
            self.assertIn("-DWHP_REQUIRE_ARM64E=1", command)
            self.assertIn("-fsanitize=address", command)
            self.assertNotIn("-fuse-ld=lld", command)
        self.assertIn("__PTRAUTH__", self.module.RUNTIME_OK)

    def test_apple_lipo_fallback_keeps_arm64e_slice_validation(self):
        self.prefix.joinpath("llvm-lipo").unlink()
        checked = []

        def inspect(command):
            checked.append(list(command))
            if "-archs" in command:
                return subprocess.CompletedProcess(command, 0, stdout="arm64")
            return self.fake_run(command)

        with mock.patch.object(self.module.sys, "platform", "darwin"):
            with mock.patch.object(pathlib.Path, "is_file", autospec=True,
                                   side_effect=lambda path: (
                                       True if str(path) == "/usr/bin/lipo"
                                       else path.exists()
                                   )):
                with mock.patch.object(self.module, "run", side_effect=inspect):
                    with self.assertRaisesRegex(
                        RuntimeError, "lacks an arm64e slice"
                    ):
                        self.module.require_runtime_arch(
                            self.prefix / "clang", self.runtime, "arm64e"
                        )
        self.assertIn("/usr/bin/lipo", checked[0][0])
        self.assertEqual(checked[0][1], "-archs")

    def test_arm64e_asan_must_report_real_heap_overflow(self):
        def silent_execution(cmd, **kwargs):
            return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

        with mock.patch.object(self.module, "run", side_effect=self.fake_run):
            with mock.patch.object(self.module.subprocess, "run",
                                   side_effect=silent_execution):
                with self.assertRaisesRegex(RuntimeError,
                                            "did not diagnose"):
                    self.module.verify_runtime(
                        self.prefix / "clang", self.prefix / "clang++", "arm64e",
                        self.prefix / "MacOSX.sdk", "15.0", False,
                    )

    def test_arm64e_asan_reports_healthy_process_load_failure(self):
        def dyld_error(cmd, **kwargs):
            if pathlib.Path(cmd[0]).name in {"startup", "allocator"}:
                return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")
            return subprocess.CompletedProcess(
                cmd, 1, stdout="",
                stderr="dyld: Library not loaded: libclang_rt.asan_osx_dynamic.dylib",
            )

        with mock.patch.object(self.module, "run", side_effect=self.fake_run):
            with mock.patch.object(self.module.subprocess, "run",
                                   side_effect=dyld_error):
                with self.assertRaisesRegex(RuntimeError,
                                            "healthy process failed to load/run"):
                    self.module.verify_runtime(
                        self.prefix / "clang", self.prefix / "clang++", "arm64e",
                        self.prefix / "MacOSX.sdk", "15.0", False,
                    )

    def test_arm64e_asan_rejects_mixed_clang_runtime_directories(self):
        def mixed_runtimes(cmd):
            if cmd[-1] == "--print-resource-dir" and "clang++" in str(cmd[0]):
                return subprocess.CompletedProcess(
                    cmd, 0, stdout=str(self.resource / "different"),
                )
            return self.fake_run(cmd)

        with mock.patch.object(self.module, "run", side_effect=mixed_runtimes):
            with self.assertRaisesRegex(RuntimeError,
                                        "same compiler-rt resource"):
                self.module.verify_runtime(
                    self.prefix / "clang", self.prefix / "clang++", "arm64e",
                    self.prefix / "MacOSX.sdk", "15.0", False,
                )

    def test_asan_and_arm64e_use_apple_ld_consistently(self):
        build = (ROOT / "build.sh").read_text(encoding="utf-8")
        bootstrap = BOOTSTRAP.read_text(encoding="utf-8")
        self.assertIn('case "${QEMU_ASAN:-n}:${WHP_MACOS_ARCH:-auto}" in', build)
        self.assertIn("1:*|y:*)", build)
        self.assertIn("*:arm64e)", build)
        self.assertIn('WHP_ARM64E_USE_LLD', build)
        self.assertIn("LD=$(whp_apple_find_tool ld system) || exit 1", build)
        self.assertIn("NATIVE_LLVM_LDFLAG=", build)
        self.assertIn('LD="$NATIVE_LLVM_DIR/bin/ld64.lld"', build)
        self.assertIn("NATIVE_LLVM_LDFLAG=-fuse-ld=lld", build)
        self.assertIn('"${QEMU_ASAN:-0}" != 1 && "${QEMU_ASAN:-0}" != y', bootstrap)
        self.assertIn("asan_args+=(--use-lld)", bootstrap)
        self.assertIn('asan_args+=(--execute)', bootstrap)
        self.assertIn('--clangxx "$prefix/bin/clang++"', bootstrap)
        macos = (ROOT / "scripts/macos-builder.bash").read_text(encoding="utf-8")
        self.assertIn('1:arm64e|y:arm64e)', macos)
        self.assertIn('--runtime-only || exit 1', macos)
        self.assertIn('ARM64e ASan runtime admission requires Apple ld', macos)

    def test_native_linker_selection_honors_asan_and_arm64e(self):
        # Exercise the actual POSIX linker decision with a fixture for the
        # pinned Apple developer-tool resolver and installed LLD executable.
        build = (ROOT / "build.sh").read_text(encoding="utf-8")
        start = build.index("    # Keep Clang, compiler-rt, and Mach-O linker selection coherent.")
        start = build.index('    if [ "$WHP_HOST_OS" = macos ]; then', start)
        end_text = "        export LD LIPO NATIVE_LLVM_LDFLAG LDFLAGS WHP_ARM64E_USE_LLD\n    fi"
        end = build.index(end_text, start) + len(end_text)
        shell_code = (
            'whp_apple_find_tool() { test "$1:$2" = ld:system || return 1; '
            'printf "%s\\n" "$WHP_TEST_APPLE_LD"; }\n'
            'whp_native_macho_link_probe() { case "$1" in lld) return "${WHP_TEST_LLD_STATUS:-0}";; apple) return "${WHP_TEST_APPLE_STATUS:-0}";; esac; }\n'
            + build[start:end]
        ) + (
            '\nprintf "%s|%s|%s\\n" "$LD" "$NATIVE_LLVM_LDFLAG" "$LDFLAGS"\n'
        )
        with tempfile.TemporaryDirectory() as temp:
            root = pathlib.Path(temp)
            llvm = root / "llvm"
            lld = llvm / "bin/ld64.lld"
            apple_ld = root / "Apple/ld"
            for tool in (lld, apple_ld):
                tool.parent.mkdir(parents=True, exist_ok=True)
                tool.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
                tool.chmod(0o755)
            lld_result = f"{lld}|-fuse-ld=lld|-fuse-ld=lld --ld-path={lld}"
            apple_result = f"{apple_ld}||"
            env = os.environ.copy()
            env.update({
                "WHP_HOST_OS": "macos",
                "NATIVE_LLVM_DIR": str(llvm),
                "WHP_TEST_APPLE_LD": str(apple_ld),
                "QEMU_HOST_LINKER": "auto",
                **dict.fromkeys(("CC", "CXX", "OBJC", "CFLAGS", "CXXFLAGS",
                                 "OBJCFLAGS", "CPPFLAGS", "LDFLAGS"), ""),
            })
            for asan, arch, expected in (
                ("n", "arm64", lld_result),
                ("y", "arm64", apple_result),
                ("1", "arm64", apple_result),
                ("n", "arm64e", apple_result),
                ("n", "x86_64", lld_result),
            ):
                with self.subTest(asan=asan, arch=arch):
                    local = dict(env, QEMU_ASAN=asan, WHP_MACOS_ARCH=arch,
                                 WHP_ARM64E_USE_LLD="0", LDFLAGS="")
                    proc = subprocess.run(
                        ["sh", "-c", shell_code], text=True, capture_output=True,
                        env=local, check=False,
                    )
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    self.assertEqual(proc.stdout.splitlines()[-1], expected)
            # Auto falls back before injecting any LLD flags.
            for choice, status, accepted in (
                ("auto", "1", True), ("lld", "1", False),
                ("auto", "137", False),
            ):
                local = dict(env, QEMU_HOST_LINKER=choice, QEMU_ASAN="n",
                             WHP_MACOS_ARCH="arm64", WHP_ARM64E_USE_LLD="0",
                             WHP_TEST_LLD_STATUS=status)
                proc = subprocess.run(["sh", "-c", shell_code], env=local,
                                      text=True, capture_output=True)
                self.assertEqual(proc.returncode == 0, accepted, proc.stderr)
                if accepted:
                    self.assertEqual(proc.stdout.splitlines()[-1], apple_result)
                elif status == "137":
                    self.assertEqual(proc.returncode, 137)

            # The arm64e Mach-O LLD path is explicitly opt-in. This tests
            # the POSIX selection logic; a separate probe checks actual
            # authenticated relocations before the macOS wrapper links QEMU.
            local = dict(env, QEMU_ASAN="n", WHP_MACOS_ARCH="arm64e",
                         WHP_ARM64E_USE_LLD="1", LDFLAGS="")
            proc = subprocess.run(
                ["sh", "-c", shell_code], text=True, capture_output=True,
                env=local, check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(
                proc.stdout.splitlines()[-1],
                lld_result,
            )

            # An explicit host-linker choice reaches the same validated LLD.
            proc = subprocess.run(
                ["sh", "-c", shell_code], text=True, capture_output=True,
                env=dict(local, QEMU_HOST_LINKER="lld"), check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(proc.stdout.splitlines()[-1], lld_result)

            local = dict(env, QEMU_ASAN="y", WHP_MACOS_ARCH="arm64",
                         WHP_ARM64E_USE_LLD="0", LDFLAGS="-fuse-ld=lld")
            proc = subprocess.run(
                ["sh", "-c", shell_code], text=True, capture_output=True,
                env=local, check=False,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("overrides", proc.stderr)

            # This early POSIX guard must protect both driver commands and
            # per-language flags before the macOS Bash wrapper runs.
            for variable, injected in (
                ("CC", "clang -fuse-ld=lld"),
                ("CXX", "clang++ -fuse-ld=lld"),
                ("CFLAGS", "--ld-path=/mock/llvm/bin/ld64.lld"),
                ("CXXFLAGS", "-fuse-ld=lld"),
                ("OBJCFLAGS", "-fuse-ld=lld"),
                ("CPPFLAGS", "--ld-path=/mock/other/ld"),
                ("LDFLAGS", "--ld-path=/mock/other/ld"),
            ):
                with self.subTest(early_linker_override=variable):
                    local = dict(env, QEMU_ASAN="n", WHP_MACOS_ARCH="arm64e",
                                 WHP_ARM64E_USE_LLD="0",
                                 CC="", CXX="", CFLAGS="", CXXFLAGS="",
                                 OBJCFLAGS="", CPPFLAGS="", LDFLAGS="")
                    local[variable] = injected
                    proc = subprocess.run(
                        ["sh", "-c", shell_code], text=True,
                        capture_output=True, env=local, check=False,
                    )
                    self.assertNotEqual(proc.returncode, 0)
                    self.assertIn(variable, proc.stderr)

    def test_native_bootstrap_runs_probe_only_for_requested_sanitizer(self):
        code = BOOTSTRAP.read_text(encoding="utf-8")
        self.assertIn('NATIVE_LLVM_VALIDATE_ASAN=', code)
        self.assertIn('verify_asan_when_requested()', code)
        self.assertIn('scripts/verify-native-asan-darwin.py', code)
        self.assertIn('asan_args+=(--use-lld)', code)
        self.assertIn('verify_asan_when_requested "$TOOLCHAIN_DIR" || exit 1', code)
        self.assertIn('verify_asan_when_requested "$staged_toolchain" || exit 1',
                      code)
        self.assertNotIn('undefined dynamic_lookup', code)


if __name__ == "__main__":
    unittest.main()
