#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check Git-source Automake's GNU Texinfo preflight and tool-role boundary."""

import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "whp_automake_makeinfo_test", ROOT / "scripts/ensure-automake.py"
)
assert SPEC and SPEC.loader
module = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(module)


class AutomakeMakeinfoTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="whp-automake-texinfo-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        # Tests must not depend on machine-specific selected makeinfo seeds.
        clean_seeds = mock.patch.dict(os.environ, {
            "WHP_MAKEINFO_SEED": "",
            "WHP_AUTOMAKE_MAKEINFO_SEED": "",
            "MAKEINFO": "",
        })
        clean_seeds.start()
        self.addCleanup(clean_seeds.stop)
        self.good = self.create_tool(
            self.root / "tools with spaces" / "makeinfo",
            "texi2any (GNU texinfo) 7.2",
        )

    def create_tool(self, path, banner, *, converts=True):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(
            "#!/bin/sh\n"
            'case "$1" in\n'
            f"  --version) printf '%s\\n' '{banner}' ;;\n"
            "  --no-split)\n"
            '    [ "$2" = -o ] || exit 9\n'
            + ('    printf "GNU Texinfo test output\\n" > "$3"\n'
               if converts else '    exit 14\n')
            + "    ;;\n"
            "  *) exit 9 ;;\n"
            "esac\n",
            encoding="utf-8",
        )
        path.chmod(0o755)
        return path

    def test_explicit_tool_with_spaces_preserves_absolute_path(self):
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": str(self.good),
            "MAKEINFO": "/missing/unrelated-makeinfo",
        }):
            self.assertEqual(module.select_makeinfo(), str(self.good))

    def test_environment_makeinfo_reused_without_rediscovery(self):
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": "",
            "MAKEINFO": str(self.good),
        }):
            self.assertEqual(module.select_makeinfo(), str(self.good))

    def test_wrong_provider_is_rejected_even_with_valid_exit(self):
        wrong = self.create_tool(self.root / "fake", "Fake Docs 7.2")
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": str(wrong),
        }):
            with self.assertRaisesRegex(RuntimeError, "GNU Texinfo"):
                module.select_makeinfo()

    def test_version_only_script_is_not_an_admitted_generator(self):
        bad = self.create_tool(
            self.root / "version-only", "makeinfo (GNU texinfo) 7.2",
            converts=False,
        )
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": str(bad),
        }):
            with self.assertRaisesRegex(RuntimeError, "cannot convert"):
                module.select_makeinfo()

    def test_invalid_explicit_implementation_does_not_fallback(self):
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": str(self.root / "missing"),
            "MAKEINFO": str(self.good),
        }):
            with self.assertRaisesRegex(RuntimeError, "invalid explicit GNU makeinfo seed"):
                module.select_makeinfo()
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": "makeinfo --force",
            "MAKEINFO": str(self.good),
        }):
            with self.assertRaisesRegex(RuntimeError, "invalid explicit GNU makeinfo seed"):
                module.select_makeinfo()

    def test_missing_texinfo_reports_required_git_source_dependency(self):
        # Only the PATH lookup is unavailable; /bin/sh remains callable as
        # the seed interpreter, so absence is deterministic on every runner.
        with mock.patch.dict(os.environ, {
            "PATH": str(self.root / "empty bin"),
            "WHP_AUTOMAKE_MAKEINFO_SEED": "",
            "WHP_MAKEINFO_SEED": "",
            "MAKEINFO": "",
        }):
            with self.assertRaisesRegex(RuntimeError, "required for a Git-source"):
                module.select_makeinfo()

    def test_generic_makeinfo_seed_precedes_makeinfo_environment(self):
        another = self.create_tool(
            self.root / "preferred" / "makeinfo",
            "makeinfo (GNU texinfo) 7.2",
        )
        with mock.patch.dict(os.environ, {
            "WHP_MAKEINFO_SEED": str(another),
            "WHP_AUTOMAKE_MAKEINFO_SEED": "",
            "MAKEINFO": "/missing/unrelated-makeinfo",
        }):
            self.assertEqual(module.select_makeinfo(), str(another))

    def test_automake_specialization_takes_priority_over_generic_seed(self):
        with mock.patch.dict(os.environ, {
            "WHP_AUTOMAKE_MAKEINFO_SEED": str(self.good),
            "WHP_MAKEINFO_SEED": "/missing/unrelated-makeinfo",
            "MAKEINFO": "/missing/another",
        }):
            self.assertEqual(module.select_makeinfo(), str(self.good))

    def test_failed_preflight_never_starts_source_reconciliation(self):
        with (
            mock.patch.object(module, "documentation_enabled", return_value=True),
            mock.patch.object(module, "select_seed_sed", return_value="/sed"),
            mock.patch.object(module, "select_seed_perl", return_value="/perl"),
            # The test targets makeinfo alone: unrelated GNU M4 admission
            # must not hide the intentionally missing documentation tool.
            mock.patch.object(module, "select_gnu_m4", return_value="/m4"),
            mock.patch.object(
                module, "select_seed_autoconf_pair",
                return_value=("/autoconf", "/autom4te"),
            ),
            mock.patch.object(module, "select_gnu_make", return_value="/make"),
            mock.patch.object(
                module, "select_makeinfo",
                side_effect=RuntimeError("missing GNU Texinfo"),
            ),
            mock.patch.object(module, "ensure_source") as reconcile,
        ):
            with self.assertRaisesRegex(RuntimeError, "missing GNU Texinfo"):
                module.bootstrap(self.root / "build")
            reconcile.assert_not_called()

    def test_installed_automake_requires_its_macro_data(self):
        # Version banners alone cannot admit a stale Homebrew/managed prefix.
        prefix = self.root / "managed-automake"
        bindir = prefix / "bin"
        bindir.mkdir(parents=True)
        for name in ("automake", "aclocal"):
            binary = bindir / name
            binary.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            binary.chmod(0o755)

        def execute(args, **kwargs):
            if args[-1] == "--version":
                return module.subprocess.CompletedProcess(
                    args, 0, f"{Path(args[0]).name} (GNU automake) 1.19\n", ""
                )
            self.assertEqual(args[-1], "--check-macros")
            self.assertEqual(kwargs["env"]["WHP_AUTOMAKE_SEED"],
                             str(bindir / "automake"))
            self.assertEqual(kwargs["env"]["WHP_ACLOCAL_SEED"],
                             str(bindir / "aclocal"))
            return module.subprocess.CompletedProcess(
                args, 1, "", "missing init.m4"
            )

        with mock.patch.object(module.subprocess, "run", side_effect=execute):
            self.assertFalse(module.automake_pair_usable(prefix))

    def test_documentation_policy_defaults_to_disabled(self):
        with mock.patch.dict(os.environ):
            os.environ.pop("WHP_AUTOMAKE_DOCS", None)
            self.assertFalse(module.documentation_enabled())
        self.assertEqual(module.documentation_make_args(True), [])
        self.assertEqual(module.documentation_make_args(False), [
            "INFO_DEPS=", "info_TEXINFOS=", "man1_MANS=",
            "dist_doc_DATA=", "am__can_run_installinfo=false",
        ])

    def test_documentation_policy_explicit_selection(self):
        for value, expected in (("1", True), ("y", True), ("0", False), ("n", False)):
            with mock.patch.dict(os.environ, {"WHP_AUTOMAKE_DOCS": value}):
                self.assertEqual(module.documentation_enabled(), expected)
        with mock.patch.dict(os.environ, {"WHP_AUTOMAKE_DOCS": "invalid"}):
            with self.assertRaisesRegex(RuntimeError, "WHP_AUTOMAKE_DOCS"):
                module.documentation_enabled()


if __name__ == "__main__":
    unittest.main()
