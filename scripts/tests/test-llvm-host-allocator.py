#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check host allocator selection without loading a native dylib."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

POLICY = Path(__file__).resolve().parents[1] / "whp-build/llvm-host-allocator.bash"

class HostAllocatorTest(unittest.TestCase):
    def select(self, host, mode, library=""):
        env = os.environ.copy()
        env.update(PYTHON=sys.executable, NATIVE_LLVM_HOST_ALLOCATOR=mode,
                   NATIVE_LLVM_JEMALLOC_LIBRARY=str(library))
        return subprocess.run(
            ["bash", "-c", 'set -eu; source "$1"; '
             'whp_select_llvm_host_allocator "$2"; '
             'printf "%s|%s|%s|%s" "$llvm_host_allocator" '
             '"$llvm_jemalloc_library" "$llvm_jemalloc_sha256" '
             '"$llvm_allocator_suffix"', "bash", str(POLICY), host],
            env=env, text=True, capture_output=True, check=False)

    def test_system_default(self):
        result = self.select("linux", "system")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "system|||")

    def test_invalid_selection(self):
        for host, mode in (("macos", "invalid"), ("linux", "jemalloc"),
                           ("macos", "jemalloc")):
            with self.subTest(host=host, mode=mode):
                self.assertNotEqual(self.select(host, mode).returncode, 0)

    def test_provider_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            library = Path(directory) / "libjemalloc.2.dylib"
            library.write_bytes(b"first")
            alias = library.with_name("libjemalloc.dylib")
            alias.symlink_to(library)
            result = self.select("macos", "jemalloc", alias)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, "jemalloc|" + str(library.resolve())
                             + "|" + hashlib.sha256(b"first").hexdigest()
                             + "|-jemalloc")
            library.write_bytes(b"second")
            second = self.select("macos", "jemalloc", alias)
            self.assertEqual(second.returncode, 0, second.stderr)
            self.assertNotEqual(second.stdout, result.stdout)

if __name__ == "__main__":
    unittest.main()
