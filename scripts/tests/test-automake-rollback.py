#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline tests for managed Automake GNU M4 and installation recovery."""

import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "whp_automake_recovery", ROOT / "scripts/ensure-automake.py"
)
if spec is None or spec.loader is None:
    raise RuntimeError("cannot import Automake bootstrap helper")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)


class AutomakeRecoveryTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(prefix="whp-automake-recovery-")
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.prefix = self.root / "deps/automake"
        self.backup = self.root / "bootstrap/automake-previous-install"

    def old_install(self, path):
        path.mkdir(parents=True, exist_ok=True)
        (path / ".whp-automake-bootstrap").write_text("old\n")
        (path / "healthy").write_text("old-suite")

    def mocked_inputs(self, runner):
        # Exercise prefix replacement, M4 forwarding, and marker generation
        # with fixed tools; real GNU provider checks stay in gnum4.sh.
        return patch.multiple(
            helper,
            ensure_source=lambda: "revision",
            select_seed_sed=lambda: "/dummy/sed",
            select_seed_perl=lambda: "/dummy/perl",
            select_gnu_m4=lambda: "/dummy/gnu-m4",
            select_seed_autoconf_pair=lambda root: (
                "/dummy/autoconf", "/dummy/autom4te"
            ),
            select_gnu_make=lambda: "/dummy/make",
            documentation_enabled=lambda: False,
            select_makeinfo=lambda: self.fail("disabled docs selected makeinfo"),
            select_native_sdk=lambda root: None,
            select_native_cc=lambda root: "/dummy/cc",
            select_bootstrap_cflags=lambda *args: "",
            select_bootstrap_ldflags=lambda *args, **kwargs: "",
            explicit_tool=lambda name: None,
            first_line=lambda command: "GNU test tool",
            perl_runtime_identity=lambda perl: "archname=darwin-thread-multi-2level;ptrsize=8",
            tolerant_identity=lambda command: "seed test tool",
            automake_pair_usable=lambda path: (path / "healthy").is_file(),
            copy_source=lambda rev, path: path.mkdir(parents=True),
            run_logged=runner,
        )

    def test_archive_cache_tracks_macro_content(self):
        source = self.root / "archive"
        for name in ("bootstrap", "configure.ac", "Makefile.am",
                     "bin/automake.in", "bin/aclocal.in", "m4/python.m4",
                     "lib/am/test.am"):
            path = source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("old")
        macro = source / "m4/python.m4"
        with patch.object(helper, "SUBMODULE_DIR", source):
            first = helper.archive_source_signature()
            self.assertEqual(first, helper.archive_source_signature())
            before = macro.stat()
            macro.write_text("new")
            helper.os.utime(macro, ns=(before.st_atime_ns, before.st_mtime_ns))
            second = helper.archive_source_signature()
            self.assertNotEqual(first, second)
            (source / ".git").mkdir()
            (source / ".git" / "ignored").write_text("metadata")
            self.assertEqual(second, helper.archive_source_signature())
            fragment = source / "lib/am/test.am"
            fragment.unlink()
            third = helper.archive_source_signature()
            self.assertNotEqual(second, third)
            fragment.write_text("old")
            self.assertEqual(second, helper.archive_source_signature())
            fragment.chmod(0o755)
            self.assertNotEqual(second, helper.archive_source_signature())

    def test_failed_install_restores_previous(self):
        self.old_install(self.prefix)

        def fail(command, *, cwd, env):
            if command[1].endswith("/bootstrap"):
                (cwd / "configure").touch()
            elif command[1] == "install":
                self.prefix.mkdir(parents=True)
                (self.prefix / "partial").touch()
                raise RuntimeError("simulated Automake install failure")

        with self.mocked_inputs(fail):
            with self.assertRaisesRegex(RuntimeError, "simulated Automake install failure"):
                helper.bootstrap(self.root)
        self.assertEqual((self.prefix / "healthy").read_text(), "old-suite")
        self.assertEqual(
            (self.prefix / ".whp-automake-bootstrap").read_text(), "old\n"
        )
        self.assertFalse((self.prefix / "partial").exists())
        self.assertFalse(self.backup.exists())

    def test_interrupted_rebuild_restores_previous(self):
        self.old_install(self.backup)
        self.prefix.mkdir(parents=True)
        (self.prefix / "partial").touch()

        def fail(command, *, cwd, env):
            raise RuntimeError("simulated Automake restart failure")

        with self.mocked_inputs(fail):
            with self.assertRaisesRegex(RuntimeError, "simulated Automake restart failure"):
                helper.bootstrap(self.root)
        self.assertEqual((self.prefix / "healthy").read_text(), "old-suite")
        self.assertFalse((self.prefix / "partial").exists())
        self.assertFalse(self.backup.exists())

    def test_success_commits_replacement_and_locks_m4(self):
        self.old_install(self.prefix)
        seen_env = []

        def succeed(command, *, cwd, env):
            seen_env.append(env)
            self.assertEqual(env["MAKEINFO"], "false")
            if command[0] == "/dummy/make":
                self.assertTrue(set(helper.documentation_make_args(False)).issubset(command))
            if command[1].endswith("/bootstrap"):
                self.assertEqual(env["M4"], "/dummy/gnu-m4")
                self.assertEqual(
                    (self.root / "bootstrap/automake/seed-bin/m4").readlink(),
                    Path("/dummy/gnu-m4"),
                )
                (cwd / "configure").touch()
            elif command[1] == "install":
                self.prefix.mkdir(parents=True)
                (self.prefix / "healthy").write_text("new-suite")

        with self.mocked_inputs(succeed):
            installed = helper.bootstrap(self.root)
        self.assertEqual(installed, self.prefix)
        self.assertEqual((self.prefix / "healthy").read_text(), "new-suite")
        marker = (self.prefix / ".whp-automake-bootstrap").read_text()
        self.assertIn("AUTOMAKE_BOOTSTRAP_SCHEMA=10\n", marker)
        self.assertIn("BUILD_DOCS=0\nMAKEINFO=disabled\n", marker)
        self.assertIn("PERL_RUNTIME=archname=darwin-thread-multi-2level;ptrsize=8\n", marker)
        self.assertIn("M4_PATH=/dummy/gnu-m4\n", marker)
        self.assertEqual(len(seen_env), 4)
        self.assertFalse(self.backup.exists())

    def test_perl_runtime_identity_isolated(self):
        with patch.object(helper, "run_text", return_value="archname=darwin\nptrsize=8") as probe:
            with patch.dict(helper.os.environ, {"PERL5LIB": "/foreign", "DYLD_LIBRARY_PATH": "/foreign"}):
                self.assertEqual(helper.perl_runtime_identity("/native/perl"),
                                 "archname=darwin;ptrsize=8")
        command = probe.call_args.args[0]
        self.assertEqual(command[:2], ["/native/perl", "-e"])
        self.assertIn("threads->create", command[2])
        self.assertNotIn("PERL5LIB", probe.call_args.kwargs["env"])
        self.assertNotIn("DYLD_LIBRARY_PATH", probe.call_args.kwargs["env"])

    def test_perl_runtime_identity_reports_native_failure(self):
        with patch.object(helper, "run_text", side_effect=RuntimeError("XS load failed")):
            with self.assertRaisesRegex(RuntimeError, "Perl native runtime probe failed.*XS load failed"):
                helper.perl_runtime_identity("/native/perl")

    def test_rejects_unavailable_gnu_m4(self):
        missing = subprocess.CompletedProcess(
            ["/bin/sh", "gnum4.sh", "--print-seed"],
            1, "", "no GNU M4 with trace support",
        )
        with patch.object(helper.subprocess, "run", return_value=missing):
            with self.assertRaisesRegex(RuntimeError, "validated GNU M4"):
                helper.select_gnu_m4()


if __name__ == "__main__":
    unittest.main()
