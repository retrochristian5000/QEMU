#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise a rendered required seed using the real shared POSIX contract."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
TEMPLATE = ROOT / "scripts/templates/seed-adapter.sh.in"
COMMON = ROOT / "scripts/whp-build/seed-selection.sh"


class SeedTemplate(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="whp-seed-template-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        seeds = self.root / "seeds"
        common_dir = self.root / "scripts/whp-build"
        seeds.mkdir()
        common_dir.mkdir(parents=True)
        shutil.copyfile(COMMON, common_dir / COMMON.name)
        self.adapter = seeds / "sample.sh"
        probe = '''
    version=$("$1" --version) || exit "$?"
    [ "$version" = "sample 2" ] || exit 1
    result=$("$1" --capability) || exit "$?"
    [ "$result" = "sample-works" ] || exit 1'''
        self.adapter.write_text(TEMPLATE.read_text().replace("@ROLE@", "sample")
                                .replace("@UPPER@", "SAMPLE")
                                .replace("@FORMULA@", "")
                                .replace("@CAPABILITY_PROBE@", probe))
        self.first = self.root / "old tools"
        self.second = self.root / "new tools [native]"
        self.first.mkdir()
        self.second.mkdir()
        self.good = self.provider(self.second, '''
case "${1:-}" in
--version) echo 'sample 2';;
--capability) echo 'sample-works';;
--whp-*) exit 2;;
*) printf '%s\\n' "$@";;
esac''')
        self.env = {"PATH": f"{self.first}:{self.second}:{os.defpath}",
                    "HOME": str(self.root), "WHP_MACOS_DEPENDENCY_PROVIDER": "system"}

    def provider(self, directory, body):
        path = directory / "sample"
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)
        return path

    def run_seed(self, *args, entry=None, **env):
        return subprocess.run(["/bin/sh", str(entry or self.adapter), *args],
                              cwd=self.root, env={**self.env, **env},
                              text=True, capture_output=True, timeout=10)

    def test_required_and_metadata(self):
        result = self.run_seed("--print-seed")
        self.assertEqual(result.stdout, str(self.good) + "\n")
        self.assertEqual(result.returncode, 0)
        self.assertNotEqual(self.run_seed("--print-optional").returncode, 0)
        self.assertEqual(self.run_seed("--whp-sample-adapter-probe", PATH="").stdout,
                         "whp-qemu-sample-seed-adapter\n")

    def test_wrong_role_and_explicit_failure(self):
        self.provider(self.first, 'echo "sample 2"')
        self.assertEqual(self.run_seed("--print-seed").stdout.strip(), str(self.good))
        self.assertNotEqual(self.run_seed("--print-seed", SAMPLE="sample").returncode, 0)
        self.assertEqual(self.run_seed("--print-seed", SAMPLE=str(self.good)).stdout.strip(),
                         str(self.good))

    def test_interrupt(self):
        self.provider(self.first, 'case "$1" in --version) kill -9 $$;; *) exit 2;; esac')
        result = self.run_seed("--print-seed")
        self.assertEqual(result.returncode, 137)
        self.assertEqual(result.stdout, "")

    def test_invocation_alias_and_forwarding(self):
        alias = self.root / "adapter alias"
        alias.symlink_to(self.adapter)
        result = self.run_seed("a b", "*", "", entry=alias)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), ["a b", "*", ""])
        result = self.run_seed("--print-seed", PATH="old tools:new tools [native]:" + os.defpath)
        self.assertEqual(result.stdout.strip(), str(self.good))

    def test_adapter_recursion(self):
        self.adapter.chmod(0o755)
        first = self.first / "sample"
        first.symlink_to(self.adapter)
        result = self.run_seed("--print-seed")
        self.assertEqual(result.stdout.strip(), str(self.good))
        self.assertNotEqual(self.run_seed("--print-seed", SAMPLE=str(first)).returncode, 0)


if __name__ == "__main__":
    unittest.main()
