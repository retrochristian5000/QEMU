#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise iASL seed selection without installing ACPICA."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


SEED = Path(__file__).resolve().parents[2] / "seeds/iasl.sh"


class IaslSeedTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.seed = self.root / "iasl.sh"
        shutil.copyfile(SEED, self.seed)
        self.seed.chmod(0o755)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.env = {"PATH": str(self.bin), "LC_ALL": "C"}
        self.fake("uname", 'printf "Linux\\n"')
        self.iasl = self.fake("iasl", '''case "$1" in
-v) printf '\\nASL+ Optimizing Compiler/Disassembler version 20260408\\n' >&2 ;;
--whp-iasl-adapter-probe) exit 1 ;;
*) printf '<%s>\\n' "$@"; exit 23 ;;
esac''')

    def fake(self, name, script):
        path = self.bin / name
        path.write_text("#!/bin/sh\n" + script + "\n", encoding="utf-8")
        path.chmod(0o755)
        return path

    def run_seed(self, *args, **overrides):
        return subprocess.run(["/bin/sh", str(self.seed), *args],
                              env={**self.env, **overrides}, text=True,
                              capture_output=True, check=False)

    def test_path_and_alias(self):
        for arg in ("--print-seed", "--print-iasl"):
            result = self.run_seed(arg)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), str(self.iasl))

    def test_explicit_precedence(self):
        result = self.run_seed("--print-seed", WHP_IASL_SEED=str(self.iasl),
                               IASL="missing")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.iasl))
        self.assertNotEqual(self.run_seed("--print-seed", WHP_IASL_SEED="missing",
                                         IASL=str(self.iasl)).returncode, 0)

    def test_iasl_override(self):
        self.assertEqual(self.run_seed("--print-seed", IASL="iasl").stdout.strip(),
                         str(self.iasl))

    def test_invalid_and_recursive_override(self):
        other = self.fake("other", 'printf "not ACPICA\\n"')
        alias = self.bin / "recursive"
        alias.symlink_to(self.seed)
        for path in (other, self.seed, alias):
            result = self.run_seed("--print-seed", IASL=str(path))
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, "")

    def test_forwarding(self):
        result = self.run_seed("-d", "table with spaces.aml")
        self.assertEqual(result.returncode, 23)
        self.assertEqual(result.stdout, "<-d>\n<table with spaces.aml>\n")

    def test_check(self):
        result = self.run_seed("--check")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(str(self.iasl), result.stdout)

    def test_darwin_provider(self):
        self.fake("uname", 'printf "Darwin\\n"')
        # dirname is required for discovery of the sibling brew adapter.
        self.fake("dirname", 'printf "%s\\n" "${2%/*}"')
        brew = self.fake("brew-iasl", 'printf "ASL+ Optimizing Compiler version 20170119-64\\n"')
        (self.root / "brew.sh").write_text(
            'test "$*" = "--formula-bin acpica iasl" || exit 1\n'
            + f'printf "%s\\n" "{brew}"\n', encoding="utf-8")
        for provider, expected in (("homebrew", brew), ("macports", self.iasl),
                                   ("system", self.iasl)):
            result = self.run_seed("--print-seed", WHP_MACOS_DEPENDENCY_PROVIDER=provider)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), str(expected))


if __name__ == "__main__":
    unittest.main()
