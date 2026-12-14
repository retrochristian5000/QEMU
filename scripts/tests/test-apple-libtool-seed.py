#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline Apple cctools libtool admission; no Apple toolchain needed."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class AppleLibtoolSeedTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(prefix="whp-apple-libtool-")
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.seed = self.root / "Applelibtool.sh"
        shutil.copyfile(ROOT / "seeds/Applelibtool.sh", self.seed)
        self.apple = self.fake("Apple tools/libtool", '''case "$1" in
    -V) printf '%s\\n' 'Apple Inc. version cctools-1058.2' 'Usage: libtool -static ...' >&2; exit 1 ;;
    --whp-*) exit 2 ;;
    *) printf '%s\\n' "$@" ;;
esac''')
        self.gnu = self.fake("libtool", "printf '%s\\n' 'libtool (GNU libtool) 2.5.4'")
        self.llvm = self.fake("llvm-libtool-darwin", "printf '%s\\n' 'LLVM version 22.0.0'")
        self.fake("uname", "printf '%s\\n' Darwin")
        self.fake("xcrun.sh", 'test "$1" = --print-seed && printf "%s\\n" "$FAKE_XCRUN"')
        self.xcrun = self.fake("xcrun", '''test "$1" = --sdk && test "$2" = "$EXPECTED_SDK" &&
    test "$3" = --find && test "$4" = libtool || exit 2
printf '%s\\n' "$FAKE_APPLE"''')

    def fake(self, name, body):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
        path.chmod(0o755)
        return str(path)

    def run_seed(self, *args, **overrides):
        env = {"PATH": str(self.root) + os.pathsep + "/usr/bin:/bin",
               "FAKE_XCRUN": self.xcrun, "FAKE_APPLE": self.apple,
               "EXPECTED_SDK": "macosx", **overrides}
        return subprocess.run(["/bin/sh", str(self.seed), *args], env=env,
                              text=True, capture_output=True, timeout=10)

    def test_xcrun_selection_and_gnu_environment_isolation(self):
        result = self.run_seed("--print-seed", LIBTOOL=self.gnu,
                               WHP_LIBTOOL_SEED=self.gnu)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), self.apple)

    def test_sdk_is_forwarded(self):
        result = self.run_seed("--print-seed", SDKROOT="/SDK with spaces",
                               EXPECTED_SDK="/SDK with spaces")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), self.apple)

    def test_explicit_precedence_and_forwarding(self):
        result = self.run_seed("-static", "a b.o", "-o", "lib a.a",
                               APPLE_LIBTOOL=self.gnu,
                               WHP_APPLE_LIBTOOL_SEED=self.apple)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), ["-static", "a b.o", "-o", "lib a.a"])

    def test_wrong_roles_and_invalid_override_fail_closed(self):
        for candidate in (self.gnu, self.llvm, str(self.root / "missing")):
            with self.subTest(candidate=candidate):
                result = self.run_seed("--print-seed", APPLE_LIBTOOL=candidate)
                self.assertNotEqual(result.returncode, 0)
        self.assertNotEqual(self.run_seed("--print-seed", FAKE_APPLE=self.gnu).returncode, 0)

    def test_adapter_recursion(self):
        self.seed.chmod(0o755)
        self.assertNotEqual(self.run_seed("--print-seed", APPLE_LIBTOOL=str(self.seed)).returncode, 0)
        probe = self.run_seed("--whp-libtool-adapter-probe")
        self.assertEqual(probe.stdout.strip(), "whp-qemu-apple-libtool-seed-adapter")

    def test_non_darwin_not_required(self):
        self.fake("uname", "printf '%s\\n' Linux")
        result = self.run_seed("--check")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("not applicable", result.stdout)
        self.assertNotEqual(self.run_seed("--print-seed").returncode, 0)


if __name__ == "__main__":
    unittest.main()
