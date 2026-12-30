#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Validate installed and promoted autoreconf without building Autoconf."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/autoreconf.sh"


def tool(path, version, role=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    name = role or path.name
    path.write_text(
        "#!/bin/sh\n"
        'case "$1" in\n'
        f'--version) printf "%s\\n" "{name} (GNU Autoconf) {version}";;\n'
        '--whp-*) exit 2;;\n'
        '*) printf "%s\\n" "$AUTOCONF" "$AUTOM4TE" "$@";;\n'
        'esac\n', encoding="utf-8")
    path.chmod(0o755)


class AutoreconfSeedTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="whp-autoreconf-seed-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.host = self.root / "host with spaces"
        self.other = self.root / "other"
        self.managed = self.root / "managed"
        for name in ("autoconf", "autom4te", "autoreconf"):
            tool(self.host / name, "2.72")
            tool(self.managed / "bin" / name, "2.73.git-abcdef123456")
        tool(self.other / "autoreconf", "2.71")
        self.marker = self.managed / ".whp-autoconf-bootstrap"
        self.marker.write_text("fixture\n", encoding="utf-8")
        self.env = dict(os.environ)
        for key in ("WHP_AUTOCONF_PREFIX", "WHP_AUTOCONF_SEED", "WHP_AUTOM4TE_SEED",
                    "WHP_AUTORECONF_SEED", "AUTOCONF", "AUTOM4TE", "AUTORECONF"):
            self.env.pop(key, None)
        self.env.update(PATH=f"{self.other}{os.pathsep}{self.host}{os.pathsep}/usr/bin:/bin")

    def run_seed(self, *args, **overrides):
        return subprocess.run(["/bin/sh", str(SEED), *args],
                              env={**self.env, **overrides},
                              text=True, capture_output=True, timeout=10)

    def test_same_installation_beats_path(self):
        result = self.run_seed("--print-seed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.host / "autoreconf"))

    def test_explicit_matching_release_and_wrong_role(self):
        candidate = self.other / "autoreconf"
        self.assertNotEqual(self.run_seed("--print-seed", AUTORECONF=str(candidate)).returncode, 0)
        tool(candidate, "2.72")
        result = self.run_seed("--print-seed", WHP_AUTORECONF_SEED=str(candidate),
                               AUTORECONF="/missing")
        self.assertEqual(result.stdout.strip(), str(candidate), result.stderr)
        self.assertNotEqual(self.run_seed("--print-seed",
                            AUTORECONF=str(self.host / "autoconf")).returncode, 0)

    def test_missing_sibling_fails_without_path_fallback(self):
        (self.host / "autoreconf").unlink()
        tool(self.other / "autoreconf", "2.72")
        self.assertNotEqual(self.run_seed("--print-seed").returncode, 0)

    def test_managed_promotion_and_exact_revision(self):
        env = {"WHP_AUTOCONF_PREFIX": str(self.managed),
               "WHP_AUTORECONF_SEED": str(self.host / "autoreconf")}
        result = self.run_seed("--print-seed", **env)
        self.assertEqual(result.stdout.strip(), str(self.managed / "bin/autoreconf"),
                         result.stderr)
        tool(self.managed / "bin/autoreconf", "2.73.git-000000000000")
        self.assertNotEqual(self.run_seed("--print-seed", **env).returncode, 0)
        self.marker.unlink()
        self.assertNotEqual(self.run_seed("--print-seed", **env).returncode, 0)

    def test_forwarding_and_recursion(self):
        result = self.run_seed("-fi", "source with spaces",
                               AUTOCONF=str(self.host / "autoconf"),
                               AUTOM4TE=str(self.host / "autom4te"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(),
                         [str(self.host / "autoconf"), str(self.host / "autom4te"),
                          "-fi", "source with spaces"])
        alias = self.root / "alias"
        alias.write_bytes(SEED.read_bytes())
        alias.chmod(0o755)
        self.assertNotEqual(self.run_seed("--print-seed", AUTORECONF=str(alias)).returncode, 0)

    def test_symlink_launcher(self):
        alias = self.root / "entry"
        alias.symlink_to(SEED)
        result = subprocess.run(["/bin/sh", str(alias), "--check"],
                                env=self.env, text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(str(self.host / "autoreconf"), result.stdout)


if __name__ == "__main__":
    unittest.main()
