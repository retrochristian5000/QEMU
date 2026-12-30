#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Search past unusable PATH entries without overriding explicit selections."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class SeedSearchOrder(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.first = self.root / "old tools"
        self.second = self.root / "new tools [native]"
        self.first.mkdir()
        self.second.mkdir()

    @staticmethod
    def tool(directory, name, body):
        path = directory / name
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)
        return path

    def run_seed(self, seed, *args, **overrides):
        env = dict(PATH=f"{self.first}:{self.second}:{os.defpath}",
                   HOME=str(self.root), WHP_HOST_KERNEL="Linux",
                   BOOTSTRAP_CMAKE="0")
        env.update(overrides)
        return subprocess.run(
            ["/bin/sh", str(ROOT / "seeds" / seed), *args],
            cwd=self.root, env=env, capture_output=True, text=True,
            timeout=10,
        )

    def check(self, seed, name, banner, explicit):
        self.tool(self.first, name, "exit 1")
        good = self.tool(self.second, name, banner)
        result = self.run_seed(seed, "--print-seed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(good))
        result = self.run_seed(seed, "--print-seed", **{explicit: name})
        self.assertNotEqual(result.returncode, 0)
        result = self.run_seed(seed, "--print-seed", **{explicit: str(good)})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(good))

    def test_git(self):
        self.check("git.sh", "git", 'test "$1" = --version && echo "git version 2.50.0"', "WHP_GIT_SEED")

    def test_cmake(self):
        self.check("cmake.sh", "cmake", 'test "$1" = --version && echo "cmake version 4.0.0"', "WHP_CMAKE_SEED")

    def test_pkg_config(self):
        self.check("pkg-config.sh", "pkg-config", 'test "$1" = --version && echo 2.2.0', "WHP_PKG_CONFIG_SEED")

    def test_pkgconf(self):
        self.check("pkgconf.sh", "pkgconf",
                   'case "$1" in --version) echo 2.2.0;; --about) echo "pkgconf 2.2.0";; *) exit 1;; esac',
                   "WHP_PKGCONF_SEED")

    def test_relative_search_and_no_shell_globbing(self):
        self.tool(self.first, "pkg-config", "exit 1")
        good = self.tool(self.second, "pkg-config", 'test "$1" = --version && echo 2.2.0')
        result = self.run_seed("pkg-config.sh", "--print-seed",
                               PATH=f"old tools:new tools [native]:{os.defpath}")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(good))

    def test_darwin_git_finds_later_path_before_system_default(self):
        self.tool(self.first, "git", "exit 1")
        good = self.tool(self.second, "git", 'test "$1" = --version && echo "git version 2.50.0"')
        result = self.run_seed("git.sh", "--print-seed", WHP_HOST_KERNEL="Darwin")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(good))

    def test_cmake_rejects_obsolete_version_before_valid_candidate(self):
        self.tool(self.first, "cmake", 'test "$1" = --version && echo "cmake version 3.19.9"')
        good = self.tool(self.second, "cmake", 'test "$1" = --version && echo "cmake version 4.0.0"')
        result = self.run_seed("cmake.sh", "--print-seed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(good))

    def test_adapters_on_path_do_not_hide_real_providers(self):
        for seed, name, banner in (
            ("git.sh", "git", 'test "$1" = --version && echo "git version 2.50.0"'),
            ("cmake.sh", "cmake", 'test "$1" = --version && echo "cmake version 4.0.0"'),
            ("pkg-config.sh", "pkg-config", 'test "$1" = --version && echo 2.2.0'),
        ):
            with self.subTest(seed=seed):
                (self.first / name).symlink_to(ROOT / "seeds" / seed)
                good = self.tool(self.second, name, banner)
                result = self.run_seed(seed, "--print-seed")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.strip(), str(good))

    def test_interrupted_search_does_not_hide_killed_tool(self):
        for seed, name, banner in (
            ("git.sh", "git", 'test "$1" = --version && echo "git version 2.50.0"'),
            ("cmake.sh", "cmake", 'test "$1" = --version && echo "cmake version 4.0.0"'),
            ("pkg-config.sh", "pkg-config", 'test "$1" = --version && echo 2.2.0'),
        ):
            with self.subTest(seed=seed):
                self.tool(self.first, name, 'test "$1" = --version && kill -KILL $$; exit 1')
                self.tool(self.second, name, banner)
                result = self.run_seed(seed, "--print-seed")
                self.assertEqual(result.returncode, 137, result)
                self.assertFalse(result.stdout)

    def test_cmake_version_does_not_depend_on_sed(self):
        self.tool(self.first, "sed", "exit 1")
        good = self.tool(self.second, "cmake", 'test "$1" = --version && echo "cmake version 4.0.0"')
        result = self.run_seed("cmake.sh", "--print-seed", WHP_CMAKE_SEED=str(good))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(good))


if __name__ == "__main__":
    unittest.main()
