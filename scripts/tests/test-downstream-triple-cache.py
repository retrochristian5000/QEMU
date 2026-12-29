#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check post-LLVM target cache provenance without building dependencies."""

import importlib.util
import os
import signal
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import (compiler_target_identity, compiler_target_marker,
                           darwin_target_flags, native_cmake_environment,
                           probe_timeout, wrapped_crash_signal, wrapped_failure_signal)


class TripleCacheTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.cc = Path(self.temp.name) / "clang"
        self.cc.write_text("#!/bin/sh\nexit 0\n")
        self.cc.chmod(0o755)
        self.env = {"PATH": self.temp.name}

    def query(self, command, **kwargs):
        flags = command[1:-1]
        arch = flags[flags.index("-arch") + 1] if "-arch" in flags else self.default_arch
        target = arch + "-apple-" + self.os_version
        return subprocess.CompletedProcess(command, 0, target + "\n", "")

    def test_default_changes_at_same_path(self):
        self.default_arch, self.os_version = "arm64e", "macosx27.2"
        with mock.patch("bootstrap_env.subprocess.run", side_effect=self.query):
            old = compiler_target_marker("CC", [str(self.cc)], env=self.env)
            self.default_arch = "arm64"
            new = compiler_target_marker("CC", [str(self.cc)], env=self.env)
            self.assertNotEqual(old, new)

    def test_effective_arch_and_deployment(self):
        self.default_arch, self.os_version = "arm64e", "macosx27.2"
        with mock.patch("bootstrap_env.subprocess.run", side_effect=self.query):
            flags = darwin_target_flags("/SDK", "arm64", "27.2")
            info = compiler_target_identity([str(self.cc)], flags, env=self.env)
            self.assertEqual(info["default"]["triple"], "arm64e-apple-macosx27.2")
            self.assertEqual(info["selected"]["triple"], "arm64-apple-macosx27.2")
            self.assertNotEqual(info, compiler_target_identity(
                [str(self.cc)], darwin_target_flags("/SDK", "arm64", "27.3"),
                env=self.env))
            self.os_version = "darwin27.3"
            self.assertNotEqual(info, compiler_target_identity(
                [str(self.cc)], flags, env=self.env))

    def test_gcc_fallback(self):
        def query(command, **kwargs):
            if command[-1] == "-dumpmachine":
                return subprocess.CompletedProcess(command, 0, "x86_64-linux-gnu\n", "")
            return subprocess.CompletedProcess(command, 1, "", "unsupported")
        with mock.patch("bootstrap_env.subprocess.run", side_effect=query):
            result = compiler_target_identity([str(self.cc)], env=self.env)
        self.assertEqual(result["selected"], {
            "query": "-dumpmachine", "triple": "x86_64-linux-gnu"})

    def test_signal_not_treated_as_unsupported(self):
        with mock.patch("bootstrap_env.subprocess.run", return_value=
                        subprocess.CompletedProcess([], -11, "", "")):
            with self.assertRaises(subprocess.CalledProcessError):
                compiler_target_identity([str(self.cc)], env=self.env)

    def test_wrapped_crash_not_treated_as_unsupported(self):
        # A launcher such as sccache reports a crashed compiler as 128 + N.
        for signum in (signal.SIGSEGV, signal.SIGBUS, signal.SIGTRAP):
            with self.subTest(signal=signum.name), \
                 mock.patch("bootstrap_env.subprocess.run", return_value=
                            subprocess.CompletedProcess([], 128 + signum, "", "")):
                with self.assertRaises(subprocess.CalledProcessError):
                    compiler_target_identity([str(self.cc)], env=self.env)

    def test_real_killed_target_query_never_retries(self):
        for action, code in (("kill -KILL $$", -signal.SIGKILL),
                             ("kill -TERM $$", -signal.SIGTERM),
                             ("/bin/sh -c 'kill -KILL $$'; exit $?",
                              128 + signal.SIGKILL),
                             ("exit 137", 128 + signal.SIGKILL),
                             ("exit 143", 128 + signal.SIGTERM)):
            with self.subTest(action=action):
                # A fallback would falsely succeed and hide the interruption.
                self.cc.write_text(
                    '#!/bin/sh\n'
                    'if [ "$1" = -dumpmachine ]; then echo arm64-apple-darwin; '
                    'exit 0; fi\n' + action + '\n')
                with self.assertRaises(subprocess.CalledProcessError) as exc:
                    compiler_target_identity([str(self.cc)], env=self.env)
                self.assertEqual(exc.exception.returncode, code)

    def test_crash_signals_use_host_numbers(self):
        self.assertEqual(wrapped_crash_signal(128 + signal.SIGBUS), signal.SIGBUS)
        self.assertIsNone(wrapped_crash_signal(128 + signal.SIGKILL))
        self.assertIsNone(wrapped_crash_signal(1))
        for name in ("SIGEMT", "SIGPIPE", "SIGXCPU", "SIGXFSZ", "SIGSYS"):
            if hasattr(signal, name):
                signum = getattr(signal, name)
                self.assertEqual(wrapped_failure_signal(128 + signum), signum)
        self.assertIsNone(wrapped_failure_signal(128 + signal.SIGUSR1))
        if sys.platform == "darwin":
            self.assertEqual(wrapped_crash_signal(138), signal.SIGBUS)

    def test_probe_timeout_allows_first_run_checks(self):
        # macOS scans a new executable before its first run; probes only
        # need a limit that catches hangs.
        self.default_arch, self.os_version = "arm64e", "macosx27.2"
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("WHP_PROBE_TIMEOUT", None)
            self.assertEqual(probe_timeout(), 120)
            with mock.patch("bootstrap_env.subprocess.run", side_effect=self.query) as run:
                compiler_target_identity([str(self.cc)], env=self.env)
            self.assertTrue(all(call.kwargs["timeout"] == 120
                                for call in run.call_args_list))
        with mock.patch.dict(os.environ, {"WHP_PROBE_TIMEOUT": "300"}):
            self.assertEqual(probe_timeout(), 300)
        for bad in ("0", "-5", "ten", "1.5"):
            with self.subTest(value=bad), \
                 mock.patch.dict(os.environ, {"WHP_PROBE_TIMEOUT": bad}), \
                 self.assertRaisesRegex(RuntimeError, "WHP_PROBE_TIMEOUT"):
                probe_timeout()

    def test_cmake_environment_boundary(self):
        original = {
            "CMAKE_TOOLCHAIN_FILE": "/guest.cmake",
            "CMAKE_C_COMPILER_TARGET": "arm64e-apple-ios27.0",
            "CMAKE_OSX_ARCHITECTURES": "arm64e",
            "CCC_OVERRIDE_OPTIONS": "^--target=powerpc-unknown-linux-gnu",
            "CMAKE_PREFIX_PATH": "/native/deps",
            "PKG_CONFIG_PATH": "/native/lib/pkgconfig",
            "SDKROOT": "/native/MacOSX.sdk",
            "WHP_MACOS_ARCH": "arm64",
        }
        cleaned = native_cmake_environment(original)
        self.assertEqual(cleaned, {key: original[key] for key in (
            "CMAKE_PREFIX_PATH", "PKG_CONFIG_PATH", "SDKROOT", "WHP_MACOS_ARCH")})
        self.assertIn("CMAKE_TOOLCHAIN_FILE", original)


if __name__ == "__main__":
    unittest.main()
