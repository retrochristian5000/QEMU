#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the native Zsh public entry and its shared POSIX policy."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ZSH = shutil.which("zsh")
ARGS = ["qemu-system-ppc", "two words", "literal;command", "*", "-n"]
BUILD = (ROOT / "build.sh").read_text()


@unittest.skipUnless(ZSH, "native Zsh unavailable")
class ZshLauncherTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="whp-zsh-launcher-")
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name).resolve()
        self.checkout = self.work / "checkout with spaces"
        self.checkout.mkdir()
        self.cwd = self.work / "unrelated workdir"
        self.cwd.mkdir()
        helper = self.checkout / "scripts/whp-build"
        helper.mkdir(parents=True)
        (self.checkout / "seeds").mkdir()
        shutil.copy(ROOT / "scripts/whp-build/shell-functions.sh", helper)
        shutil.copy(ROOT / "build.zsh", self.checkout)
        # Execute the actual launcher prefix plus the real source-refresh and
        # PGO recursion entry commands, without downloading/building anything.
        prefix = BUILD.split(
            '. "$SOURCE_DIR/scripts/whp-build/compiler-seed-session.sh"', 1
        )[0]
        source_reentry = next(line.strip() for line in BUILD.splitlines()
                              if 'exec "$WHP_PUBLIC_BUILD_LAUNCHER"' in line)
        pgo_reentry = next(line.strip() for line in BUILD.splitlines()
                           if '"$WHP_PUBLIC_BUILD_LAUNCHER" "$@" || exit 1' in line)
        body = prefix + """
if [ "${TEST_REENTERED:-0}" != 1 ]; then
    case "${TEST_REENTRY:-none}" in
        source)
            export TEST_REENTERED=1
            """ + source_reentry + """
            ;;
        pgo)
            TEST_REENTERED=1 """ + pgo_reentry + """
            exit 0 ;;
    esac
fi
printf 'launcher=%s\\n' "$WHP_PUBLIC_BUILD_LAUNCHER"
printf 'zsh=%s\\n' "${ZSH_VERSION:+yes}"
printf '%s\\n' "$@"
"""
        launcher = self.checkout / "build.sh"
        launcher.write_text(body)
        launcher.chmod(0o755)
        self.alias_dir = self.work / "external bin"
        self.alias_dir.mkdir()
        self.alias = self.alias_dir / "qemu-build"
        self.alias.symlink_to(os.path.relpath(self.checkout / "build.zsh", self.alias_dir))

    def run_entry(self, command, **extra):
        env = dict(os.environ, PATH=f"{self.alias_dir}:{os.environ['PATH']}",
                   WHP_BREW_UPGRADE="0", BUILD_SEEDS_DIR="")
        env.update(extra)
        return subprocess.run(command + ARGS, cwd=self.cwd, env=env,
                              capture_output=True, text=True, timeout=30)

    def assert_entry(self, result, kind):
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(),
                         [f"launcher={self.checkout / ('build.' + kind)}",
                          "zsh=yes" if kind == "zsh" else "zsh=", *ARGS])

    def test_real_zsh_and_symlink_path(self):
        for command in ([str(self.checkout / "build.zsh")],
                        [ZSH, "-f", str(self.alias)], [self.alias.name]):
            self.assert_entry(self.run_entry(command), "zsh")

    def test_reentry_preserves_public_shell_and_arguments(self):
        for mode in ("source", "pgo"):
            for kind in ("sh", "zsh"):
                self.assert_entry(self.run_entry(
                    [str(self.checkout / ("build." + kind))],
                    TEST_REENTRY=mode), kind)

    def test_direct_entry_uses_path_zsh_and_preserves_f(self):
        selected = self.work / "selected shell"
        selected.mkdir()
        wrapper = selected / "zsh"
        log = self.work / "zsh-argv"
        wrapper.write_text('#!/bin/sh\n'
                           'printf "%s\\n" "$@" > "$WHP_TEST_ZSH_LOG"\n'
                           'exec "$WHP_TEST_REAL_ZSH" "$@"\n')
        wrapper.chmod(0o755)
        dotdir = self.work / "poison startup"
        dotdir.mkdir()
        (dotdir / ".zshenv").write_text("exit 72\n")
        self.assert_entry(self.run_entry(
            [str(self.checkout / "build.zsh")],
            PATH=f"{selected}:{os.environ['PATH']}",
            ZDOTDIR=str(dotdir), WHP_TEST_ZSH_LOG=str(log),
            WHP_TEST_REAL_ZSH=ZSH), "zsh")
        self.assertEqual(log.read_text().splitlines(),
                         ["-f", str(self.checkout / "build.zsh"), *ARGS])

    def test_startup_hooks_not_loaded(self):
        hook = self.work / "hook"
        hook.write_text("exit 71\n")
        dotdir = self.work / "zshenv"
        dotdir.mkdir()
        (dotdir / ".zshenv").write_text("exit 72\n")
        self.assert_entry(self.run_entry([str(self.checkout / "build.zsh")],
                                        ENV=str(hook), BASH_ENV=str(hook),
                                        ZDOTDIR=str(dotdir)), "zsh")

    def test_sourcing_is_rejected_without_exiting_parent(self):
        result = subprocess.run([ZSH, "-f", "-c",
                                 'source "$1"; print -r -- "$?"',
                                 "zsh-test", str(self.checkout / "build.zsh")],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), "2")
        self.assertIn("rather than sourcing", result.stderr)

    def test_actual_public_shell_probe_matches_posix(self):
        for policy in ("bash", "auto"):
            env = dict(os.environ, WHP_SOURCE_UPDATE="0", WHP_BREW_UPGRADE="0",
                       WHP_SHELL_PROBE_ONLY="1", WHP_BUILD_SHELL=policy,
                       BUILD_SEEDS_DIR="")
            expected = subprocess.run(["/bin/sh", str(ROOT / "build.sh")],
                                      cwd=self.cwd, env=env, capture_output=True,
                                      text=True, timeout=120)
            actual = subprocess.run([str(ROOT / "build.zsh")], cwd=self.cwd,
                                    env=env, capture_output=True, text=True,
                                    timeout=120)
            self.assertEqual(expected.returncode, 0, expected.stderr)
            self.assertEqual(actual.returncode, 0, actual.stderr)
            self.assertEqual(actual.stdout, expected.stdout)
            self.assertIn("WHP build shell:", actual.stdout)


if __name__ == "__main__":
    unittest.main()
