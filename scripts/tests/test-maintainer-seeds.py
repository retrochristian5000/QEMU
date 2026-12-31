#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ADAPTER = ROOT / "seeds/maintainer-tool.py"


class MaintainerSeeds(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="whp-maintainer-seeds-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.first = self.root / "old tools"
        self.second = self.root / "new tools [native]"
        self.first.mkdir()
        self.second.mkdir()

    def tool(self, directory, role, body):
        path = directory / role
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)
        return path

    def seed(self, role, *args, **overrides):
        env = {"PATH": f"{self.first}:{self.second}", "HOME": str(self.root),
               "WHP_MACOS_DEPENDENCY_PROVIDER": "system"}
        env.update(overrides)
        return subprocess.run([sys.executable, str(ADAPTER), role, "--print-seed", *args],
                              env=env, capture_output=True, text=True, timeout=10)

    def test_gperf(self):
        self.tool(self.first, "gperf", 'echo "GNU gperf 3.0"')
        good = self.tool(self.second, "gperf", '''
case "$1" in
--version) echo "GNU gperf 3.1";;
-L) echo "in_word_set whp_alpha whp_beta";;
*) exit 1;;
esac''')
        self.assertEqual(self.seed("gperf").stdout.strip(), str(good))
        self.assertNotEqual(self.seed("gperf", GPERF="gperf").returncode, 0)
        self.assertEqual(self.seed("gperf", GPERF=str(good)).stdout.strip(), str(good))
        self.tool(self.first, "gperf", 'test "$1" = --version && echo "GNU gperf 3.1"')
        self.assertEqual(self.seed("gperf").stdout.strip(), str(good))
        good.unlink()
        self.assertIn("GNU gperf >= 3.1", self.seed("gperf").stderr)

    def test_gettext(self):
        self.tool(self.first, "gettext", 'echo "gettext (GNU gettext-runtime) 0.18"')
        good = self.tool(self.second, "gettext", '''
case "$1" in
--version) echo "gettext (GNU gettext-runtime) 0.23.1";;
-s) printf '%s\\n' "$2";;
*) exit 1;;
esac''')
        self.assertEqual(self.seed("gettext").stdout.strip(), str(good))
        self.assertNotEqual(self.seed("gettext", WHP_GETTEXT_SEED="gettext").returncode, 0)
        self.assertEqual(self.seed("gettext", GETTEXT=str(good)).stdout.strip(), str(good))

    def test_autopoint_requires_macro_data(self):
        self.tool(self.first, "autopoint", 'test "$1" = --version && echo "autopoint (GNU gettext-tools) 0.23.1"')
        good = self.tool(self.second, "autopoint", '''
case "$1" in
--version) echo "autopoint (GNU gettext-tools) 0.23.1";;
--force) /bin/mkdir m4 && printf 'macro\\n' > m4/gettext.m4;;
*) exit 1;;
esac''')
        self.assertEqual(self.seed("autopoint").stdout.strip(), str(good))
        self.assertNotEqual(self.seed("autopoint", AUTOPOINT="autopoint").returncode, 0)
        self.assertEqual(self.seed("autopoint", AUTOPOINT=str(good)).stdout.strip(), str(good))
        self.assertFalse((self.root / "m4").exists())
        self.tool(self.first, "autopoint", """
case "$1" in
--version) echo "autopoint (GNU gettext-tools) 0.19.2";;
--force) /bin/mkdir m4 && printf 'macro\n' > m4/gettext.m4;;
esac""")
        self.assertEqual(self.seed("autopoint").stdout.strip(), str(self.first / "autopoint"))
        self.assertEqual(self.seed("autopoint", "--autopoint-version", "0.19.4").stdout.strip(), str(good))

    def test_killed_probe_does_not_fall_through(self):
        self.tool(self.first, "gperf", 'kill -9 $$')
        self.tool(self.second, "gperf", 'echo "GNU gperf 3.1"')
        result = self.seed("gperf")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("signal 9", result.stderr)


if __name__ == "__main__":
    unittest.main()
