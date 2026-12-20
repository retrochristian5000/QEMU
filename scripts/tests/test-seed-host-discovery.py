#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise early host seed discovery without modifying system directories."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class HostSeedDiscovery(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="whp-seed-host-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.tools = self.root / "path"
        self.arm = self.root / "opt" / "homebrew" / "bin"
        self.intel = self.root / "usr" / "local" / "bin"
        self.system = self.root / "usr" / "bin"
        for path in (self.tools, self.arm, self.intel, self.system):
            path.mkdir(parents=True)

        self.script(
            self.tools / "uname",
            'case "$1" in\n'
            '    -s) printf "%s\\n" "$WHP_TEST_KERNEL" ;;\n'
            '    -m) printf "%s\\n" "$WHP_TEST_ARCH" ;;\n'
            '    *) exit 2 ;;\n'
            'esac\n',
        )
        for name in ("readlink", "cat"):
            binary = shutil.which(name)
            self.assertIsNotNone(binary)
            (self.tools / name).symlink_to(binary)

        for name in ("grep", "python", "cargo", "rustc", "make"):
            self.copy_script(f"seeds/{name}.sh")
        self.copy_script("scripts/whp-build/gnu-make.bash")

        for prefix in (self.arm, self.intel):
            (prefix / "python3").symlink_to(sys.executable)
            self.script(prefix / "cargo", 'test "$1" = --version && echo "cargo 1.91.0"\n')
            self.script(prefix / "rustc", 'test "$1" = --version && echo "rustc 1.91.0"\n')

    @staticmethod
    def script(path, body):
        path.write_text("#!/bin/sh\n" + body, encoding="utf-8")
        path.chmod(0o755)

    def copy_script(self, file):
        copied = self.root / file
        copied.parent.mkdir(parents=True, exist_ok=True)
        # Keep the exact selection code; redirect only literal host paths.
        content = (ROOT / file).read_text(encoding="utf-8")
        for path in ("/opt/homebrew", "/usr/local", "/usr/bin/grep", "/bin/grep"):
            # Avoid rewriting /bin/grep inside the already relocated /usr/bin/grep.
            content = content.replace("=" + path, f"={self.root}{path}")
            content = content.replace(" " + path, f" {self.root}{path}")
        copied.write_text(content, encoding="utf-8")
        return copied

    def select(self, seed, kernel, arch, **overrides):
        env = {
            "PATH": str(self.tools),
            "HOME": str(self.root / "home"),
            "WHP_TEST_KERNEL": kernel,
            "WHP_TEST_ARCH": arch,
            **overrides,
        }
        return subprocess.run(
            ["/bin/sh", str(self.root / f"seeds/{seed}.sh"), "--print-seed"],
            cwd=self.root,
            env=env,
            capture_output=True,
            text=True,
            timeout=15,
        )

    def assert_selection(self, seed, kernel, arch, expected, **overrides):
        result = self.select(seed, kernel, arch, **overrides)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(expected))

    def test_bsd_grep_prefers_native_and_keeps_fallback(self):
        binary = shutil.which("grep")
        self.assertIsNotNone(binary)
        native = self.system / "grep"
        ggrep = self.tools / "ggrep"
        native.symlink_to(binary)
        ggrep.symlink_to(binary)
        for kernel in ("Darwin", "FreeBSD", "OpenBSD", "NetBSD", "DragonFly"):
            with self.subTest(kernel=kernel):
                self.assert_selection("grep", kernel, "arm64", native)
                self.assert_selection("grep", kernel, "arm64", ggrep, WHP_GREP_SEED=str(ggrep))
        self.assert_selection("grep", "Linux", "aarch64", ggrep)
        native.unlink()
        native.symlink_to("/bin/false")
        self.assert_selection("grep", "FreeBSD", "arm64", ggrep)

    def test_apple_homebrew_fallback_matches_host_arch(self):
        for arch, prefix in (("arm64", self.arm), ("arm64e", self.arm), ("x86_64", self.intel)):
            for seed, name in (("python", "python3"), ("cargo", "cargo"), ("rustc", "rustc")):
                with self.subTest(arch=arch, seed=seed):
                    self.assert_selection(seed, "Darwin", arch, prefix / name)

    def test_arm64e_early_gnu_make_discovery(self):
        make = shutil.which("gmake") or shutil.which("make")
        self.assertIsNotNone(make)
        # Keep the original invocation name: Apple's developer-tool shim can
        # look up a different tool when called via a symlink named gmake.
        for arch, prefix in (("arm64e", self.arm), ("x86_64", self.intel)):
            with self.subTest(arch=arch, make=make):
                candidate = prefix / "gmake"
                self.script(candidate, f'exec {shlex.quote(make)} "$@"\n')
                self.assert_selection("make", "Darwin", arch, candidate)

    def test_non_darwin_ignores_homebrew_and_explicit_rust_choice_wins(self):
        for seed, name in (("python", "python3"), ("cargo", "cargo"), ("rustc", "rustc")):
            for kernel in ("Linux", "FreeBSD"):
                with self.subTest(kernel=kernel, seed=seed):
                    unavailable = self.select(seed, kernel, "aarch64")
                    self.assertNotEqual(unavailable.returncode, 0)
                    self.assertFalse(unavailable.stdout)
            (self.tools / name).symlink_to(self.arm / name)
            for kernel in ("Linux", "FreeBSD"):
                with self.subTest(kernel=kernel, seed=seed):
                    self.assert_selection(seed, kernel, "aarch64", self.tools / name)
        self.assert_selection(
            "cargo", "Darwin", "arm64e", self.intel / "cargo",
            WHP_CARGO_SEED=str(self.intel / "cargo"),
        )
        self.assert_selection(
            "rustc", "Darwin", "arm64e", self.intel / "rustc",
            WHP_CARGO_SEED=str(self.intel / "cargo"),
        )
        result = self.select("cargo", "Darwin", "arm64e", WHP_CARGO_SEED="/missing/tool")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("WHP_CARGO_SEED", result.stderr)


if __name__ == "__main__":
    unittest.main()
