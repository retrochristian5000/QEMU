#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the actual native bootstrap's LLDB default/override negotiation.

Run only the pre-build policy prefix in a subprocess: no LLVM configure,
checkout, or compilation, and no second copy of the defaults to drift.
"""

from pathlib import Path
import os
import subprocess
import unittest


BOOTSTRAP = Path(__file__).resolve().parents[1] / "bootstrap-native-clang.bash"
BOUNDARY = '\ncase "$host_arch" in\n'


class LldbDefaultTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        source = BOOTSTRAP.read_text(encoding="utf-8")
        if source.count(BOUNDARY) != 1:
            raise RuntimeError("cannot isolate the pre-build host/LLDB policy")
        cls.prebuild = source.split(BOUNDARY, 1)[0]
        # bash -c has no BASH_SOURCE[0]. The isolated policy must resolve
        # the same real scripts directory without pretending that this
        # synthetic snippet was executed from bootstrap-native-clang.bash.
        assignments = [
            line for line in cls.prebuild.splitlines()
            if line.startswith("SCRIPT_DIR=")
        ]
        if len(assignments) != 1:
            raise RuntimeError("cannot identify the native LLVM script path")
        cls.prebuild = cls.prebuild.replace(
            assignments[0], 'SCRIPT_DIR="${WHP_TEST_NATIVE_LLVM_SCRIPT_DIR:?}"', 1
        )
        # Host admission has its own tests. This fixture injects the
        # already-validated host identity at the explicit policy boundary
        # so both macOS and Linux policies run on either CI host.
        begin = "# WHP_NATIVE_LLVM_HOST_IDENTITY_BEGIN"
        end = "# WHP_NATIVE_LLVM_HOST_IDENTITY_END"
        before, rest = cls.prebuild.split(begin, 1)
        _, after = rest.split(end, 1)
        cls.prebuild = before + 'host_os="${WHP_HOST_OS:?}"\n' + after
        cls.prebuild += (
            '\nprintf "WHP_LLDB_RESULT=%s:%s\\n" '
            '"$NATIVE_LLVM_ENABLE_LLDB" "$NATIVE_LLVM_ASAN_AUTO_DEBUG" >&2\n'
            'printf "WHP_TIMING_RESULT=%s\\n" "$LLVM_NINJA_CRITICAL_PATH_TIMES" >&2\n'
            'printf "WHP_ASAN_RESULT=%s\\n" "$NATIVE_LLVM_VALIDATE_ASAN" >&2\n'
        )

    def check_policy(self, host, enabled=None, auto_debug=None,
                     validate="auto", qemu_asan="0", timing="auto"):
        env = dict(os.environ)
        env["WHP_HOST_OS"] = host
        env["WHP_TEST_NATIVE_LLVM_SCRIPT_DIR"] = str(BOOTSTRAP.parent)
        env["WHP_HOST_ARCH"] = "aarch64"
        env["NATIVE_LLVM_VALIDATE_ASAN"] = validate
        env["QEMU_ASAN"] = qemu_asan
        env["NATIVE_LLVM_CRITICAL_PATH_TIMES"] = timing
        env["NATIVE_LLVM_ASAN_AUTO_DEBUG"] = "0" if auto_debug is None else auto_debug
        if enabled is None:
            env.pop("NATIVE_LLVM_ENABLE_LLDB", None)
        else:
            env["NATIVE_LLVM_ENABLE_LLDB"] = enabled
        return subprocess.run(
            ["bash", "-c", self.prebuild], env=env,
            capture_output=True, text=True, check=False,
        )

    def test_macos_defaults_to_fork_lldb_without_auto_replay(self):
        result = self.check_policy("macos")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("WHP_LLDB_RESULT=1:0", result.stderr)

    def test_linux_keeps_lightweight_default(self):
        result = self.check_policy("linux")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("WHP_LLDB_RESULT=0:0", result.stderr)

    def test_explicit_macos_opt_out_is_preserved(self):
        result = self.check_policy("macos", "0")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("WHP_LLDB_RESULT=0:0", result.stderr)

    def test_macos_auto_debug_uses_default_debugger(self):
        result = self.check_policy("macos", auto_debug="1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("WHP_LLDB_RESULT=1:1", result.stderr)

    def test_explicit_replay_requires_asan_validation(self):
        automatic = self.check_policy("macos", auto_debug="1", validate="auto")
        self.assertEqual(automatic.returncode, 0, automatic.stderr)
        self.assertIn("WHP_ASAN_RESULT=1", automatic.stderr)
        for asan in ("0", "1"):
            with self.subTest(qemu_asan=asan):
                disabled = self.check_policy("macos", auto_debug="1",
                                             validate="0", qemu_asan=asan)
                self.assertNotEqual(disabled.returncode, 0, disabled.stderr)
                self.assertIn("NATIVE_LLVM_VALIDATE_ASAN=0",
                              disabled.stderr)
                self.assertNotIn("WHP_ASAN_RESULT=", disabled.stderr)

    def test_explicit_opt_out_conflicts_with_auto_debug(self):
        result = self.check_policy("macos", "0", "1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("auto-debug requires", result.stderr)

    def test_linux_explicit_on_requires_later_host_capability_check(self):
        result = self.check_policy("linux", "1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("WHP_LLDB_RESULT=1:0", result.stderr)

    def test_auto_replay_follows_existing_validation_and_debugger(self):
        for host, enabled, validate, asan, expected in (
            ("macos", "auto", "auto", "1", "1:1"),
            ("macos", "auto", "1", "0", "1:1"),
            ("macos", "auto", "auto", "0", "1:0"),
            ("macos", "auto", "0", "1", "1:0"),
            ("macos", "0", "1", "0", "0:0"),
            ("linux", "auto", "auto", "1", "0:0"),
            ("linux", "1", "auto", "1", "1:0"),
        ):
            with self.subTest(host=host, enabled=enabled, validate=validate,
                              asan=asan):
                result = self.check_policy(host, enabled, "auto", validate, asan)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("WHP_LLDB_RESULT=" + expected, result.stderr)
                resolved = "1" if validate == "1" or (
                    validate == "auto" and asan == "1") else "0"
                self.assertIn("WHP_ASAN_RESULT=" + resolved, result.stderr)

    def test_timing_auto_and_explicit_overrides(self):
        for timing, expected in (("auto", "1"), ("1", "1"), ("0", "0")):
            result = self.check_policy("macos", timing=timing)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("WHP_TIMING_RESULT=" + expected, result.stderr)
        result = self.check_policy("macos", timing="invalid")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("NATIVE_LLVM_CRITICAL_PATH_TIMES must be", result.stderr)

    def test_invalid_setting_is_rejected(self):
        result = self.check_policy("macos", "yes")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("NATIVE_LLVM_ENABLE_LLDB must be", result.stderr)


if __name__ == "__main__":
    unittest.main()
