#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline checks for native Homebrew selection and explicit installation."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/brew.sh"


class BrewSeedTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="whp-brew-seed-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.prefix = self.root / "native"
        self.bin = self.prefix / "bin"
        self.bin.mkdir(parents=True)
        self.brew = self.make_brew(self.bin / "brew")
        self.log = self.root / "brew.log"
        self.env = {
            "PATH": f"{self.bin}:/usr/bin:/bin",
            "HOME": str(self.root),
            "HOMEBREW_PREFIX": str(self.prefix),
            "WHP_TEST_BREW_PREFIX": str(self.prefix),
            "WHP_TEST_BREW_LOG": str(self.log),
        }

    def make_brew(self, path, version="Homebrew 5.2.0"):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(
            "#!/bin/sh\n"
            'case "${1:-}" in\n'
            '  --whp-brew-adapter-probe) exit 2 ;;\n'
            f'  --version) printf "%s\\n" "{version}" ;;\n'
            '  --prefix)\n'
            '    if [ "$#" -eq 1 ]; then printf "%s\\n" "$WHP_TEST_BREW_PREFIX"; exit 0; fi\n'
            '    if [ "$#" -eq 3 ] && [ "$2" = --installed ]; then\n'
            '      if [ -n "${WHP_TEST_FORMULA_PATH:-}" ]; then\n'
            '        printf "%s\\n" "$WHP_TEST_FORMULA_PATH"; exit 0\n'
            '      fi\n'
            '      root="$WHP_TEST_BREW_PREFIX/opt/$3"\n'
            '      [ -d "$root" ] || exit 1\n'
            '      printf "%s\\n" "$root"; exit 0\n'
            '    fi\n'
            '    exit 2 ;;\n'
            '  list) printf "pkg 1.0\\n" ;;\n'
            '  install) printf "%s\\n" "$*" >> "$WHP_TEST_BREW_LOG" ;;\n'
            '  update) printf "%s\\n" "$*" >> "$WHP_TEST_BREW_LOG"; exit "${WHP_TEST_UPDATE_EXIT:-0}" ;;\n'
            '  upgrade) printf "%s auto=%s cleanup=%s\\n" "$*" "${HOMEBREW_NO_AUTO_UPDATE:-}" "${HOMEBREW_NO_INSTALL_CLEANUP:-}" >> "$WHP_TEST_BREW_LOG"; exit "${WHP_TEST_UPGRADE_EXIT:-0}" ;;\n'
            '  *) exit 7 ;;\n'
            'esac\n',
            encoding="utf-8",
        )
        path.chmod(0o755)
        return path

    def run_seed(self, *args, **changes):
        return subprocess.run(
            ["/bin/sh", str(SEED), *args],
            env={**self.env, **changes}, text=True,
            capture_output=True, check=False, timeout=10,
        )

    def test_prefix_first_and_check_without_install(self):
        selected = self.run_seed("--print-seed")
        self.assertEqual(selected.returncode, 0, selected.stderr)
        self.assertEqual(selected.stdout, str(self.brew) + "\n")
        check = self.run_seed("--check")
        self.assertEqual(check.returncode, 0, check.stderr)
        self.assertIn(str(self.prefix), check.stdout)
        self.assertFalse(self.log.exists())

    def test_forwarding_is_explicit(self):
        result = self.run_seed("list", "--formula", "--versions")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "pkg 1.0\n")
        self.assertFalse(self.log.exists())
        result = self.run_seed("install", "glib", "pixman")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.log.read_text(), "install glib pixman\n")
        result = self.run_seed("nonexistent")
        self.assertEqual(result.returncode, 7)

    def test_explicit_upgrade_refreshes_once_and_skips_casks(self):
        plan = self.run_seed("--upgrade-plan", "glib")
        self.assertEqual(plan.returncode, 0, plan.stderr)
        self.assertEqual(self.log.read_text(),
                         "upgrade --formula --dry-run glib auto=1 cleanup=\n")
        result = self.run_seed("--upgrade-formulae", "glib", "pixman")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.log.read_text().splitlines(), [
            "upgrade --formula --dry-run glib auto=1 cleanup=",
            "update", "upgrade --formula glib pixman auto=1 cleanup=1",
        ])
        for formula in ("--cask", "../bad", "bad name"):
            self.assertEqual(self.run_seed("--upgrade-formulae", formula).returncode, 2)
        self.assertEqual(len(self.log.read_text().splitlines()), 3)

    def test_failed_update_does_not_upgrade_and_failed_upgrade_surfaces(self):
        result = self.run_seed("--upgrade-formulae", WHP_TEST_UPDATE_EXIT="6")
        self.assertEqual(result.returncode, 6)
        self.assertEqual(self.log.read_text(), "update\n")
        result = self.run_seed("--upgrade-formulae", WHP_TEST_UPGRADE_EXIT="7")
        self.assertEqual(result.returncode, 7)
        self.assertEqual(self.log.read_text().splitlines(),
                         ["update", "update", "upgrade --formula auto=1 cleanup=1"])

    def run_preflight(self, *args, **changes):
        uname = self.bin / "uname"
        uname.write_text("#!/bin/sh\nprintf '%s\\n' \"${WHP_TEST_HOST:-Darwin}\"\n",
                         encoding="utf-8")
        uname.chmod(0o755)
        script = ROOT / "scripts/whp-build/brew-upgrade.sh"
        return subprocess.run(
            ["/bin/sh", "-c", '. "$1"; shift; whp_prepare_homebrew_upgrade "$@" && '
             'whp_prepare_homebrew_upgrade "$@"', "test", str(script), *args],
            env={**self.env, "SEEDS_DIR": str(SEED.parent), **changes},
            capture_output=True, text=True, timeout=10, check=False
        )

    def test_preflight_is_opt_in_and_once_per_launcher(self):
        self.assertEqual(self.run_preflight().returncode, 0)
        self.assertEqual(self.run_preflight("menuconfig", WHP_BREW_UPGRADE="1").returncode, 0)
        self.assertEqual(self.run_preflight("clean", WHP_BREW_UPGRADE="1").returncode, 0)
        for flag in ("WHP_SHELL_PROBE_ONLY", "WHP_BUILD_DIR_PROBE_ONLY",
                     "WHP_PORTABLE_PROBE_ONLY"):
            self.assertEqual(self.run_preflight(WHP_BREW_UPGRADE="1",
                                                **{flag: "1"}).returncode, 0)
        self.assertFalse(self.log.exists())
        result = self.run_preflight(WHP_BREW_UPGRADE="1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.log.read_text().splitlines(),
                         ["update", "upgrade --formula auto=1 cleanup=1"])

    def test_preflight_refuses_incompatible_provider_and_propagates_failure(self):
        for changes in ({"WHP_MACOS_DEPENDENCY_PROVIDER": "macports"},
                        {"WHP_MACOS_DEPENDENCY_PROVIDER": "system"},
                        {"WHP_TEST_HOST": "Linux"}, {"WHP_BREW_UPGRADE": "maybe"}):
            result = self.run_preflight(**{"WHP_BREW_UPGRADE": "1", **changes})
            self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.log.exists())
        result = self.run_preflight(WHP_BREW_UPGRADE="1", WHP_TEST_UPDATE_EXIT="6")
        self.assertEqual(result.returncode, 6)
        self.assertEqual(self.log.read_text(), "update\n")

    def test_invalid_explicit_never_falls_back(self):
        result = self.run_seed("--print-seed", WHP_BREW_SEED=str(self.root / "missing"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("WHP_BREW_SEED", result.stderr)

    def test_existing_lock_and_conflicting_override(self):
        other = self.make_brew(self.root / "other-brew")
        result = self.run_seed("--print-seed", WHP_HOMEBREW_BREW=str(other))
        self.assertEqual(result.stdout, str(other) + "\n")
        result = self.run_seed("--print-seed", WHP_BREW_SEED=str(self.brew),
                               WHP_HOMEBREW_BREW=str(other))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("conflicts", result.stderr)
        result = self.run_seed("--print-seed", WHP_BREW_SEED=str(self.brew),
                               WHP_HOMEBREW_BREW=str(self.brew))
        self.assertEqual(result.stdout, str(self.brew) + "\n")

    def test_wrong_prefix_is_not_silently_accepted(self):
        result = self.run_seed("--check", WHP_BREW_SEED=str(self.brew),
                               HOMEBREW_PREFIX=str(self.root / "incorrect"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("WHP_BREW_SEED", result.stderr)

    def test_rejects_non_homebrew_and_recursion(self):
        not_brew = self.make_brew(self.root / "not-brew", "NotBrew 5.2.0")
        result = self.run_seed("--print-seed", WHP_BREW_SEED=str(not_brew))
        self.assertNotEqual(result.returncode, 0)
        result = self.run_seed("--print-seed", WHP_BREW_SEED=str(SEED))
        self.assertNotEqual(result.returncode, 0)
        adapter_link = self.root / "brew-link"
        adapter_link.symlink_to(SEED)
        result = self.run_seed("--print-seed", WHP_BREW_SEED=str(adapter_link))
        self.assertNotEqual(result.returncode, 0)


    def install_formula_tool(self, formula, name, directory="bin"):
        path = self.prefix / "opt" / formula / directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        path.chmod(0o755)
        return path

    def test_keg_only_formula_binary_without_mutation(self):
        expected = self.install_formula_tool("m4", "m4")
        result = self.run_seed("--formula-bin", "m4", "m4")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, str(expected) + "\n")
        self.assertFalse((self.bin / "m4").exists())
        self.assertFalse(self.log.exists())
        expected = self.install_formula_tool("bison", "bison", "sbin")
        result = self.run_seed("--formula-bin", "bison", "bison")
        self.assertEqual(result.stdout, str(expected) + "\n")

    def test_missing_formula_and_missing_executable(self):
        result = self.run_seed("--formula-bin", "m4", "m4")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not installed", result.stderr)
        self.install_formula_tool("m4", "m4")
        result = self.run_seed("--formula-bin", "m4", "missing")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not an installed executable", result.stderr)

    def test_invalid_formula_arguments_and_prefix_escape(self):
        for args in (("m4",), ("../m4", "m4"),
                     ("m4", "../m4"), ("m4", "m4", "unexpected")):
            with self.subTest(args=args):
                self.assertNotEqual(self.run_seed("--formula-bin", *args).returncode, 0)
        result = self.run_seed("--formula-bin", "m4", "m4",
                               WHP_TEST_FORMULA_PATH=str(self.root / "outside"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("outside selected prefix", result.stderr)

    def test_formula_lookup_preserves_brew_lock(self):
        self.install_formula_tool("m4", "m4")
        other = self.make_brew(self.root / "other-brew")
        result = self.run_seed("--formula-bin", "m4", "m4",
                               WHP_BREW_SEED=str(self.brew),
                               WHP_HOMEBREW_BREW=str(other))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("conflicts", result.stderr)

    def test_audit_installed_missing_incomplete_and_native_tools(self):
        installed = self.install_formula_tool("m4", "m4")
        (self.prefix / "opt" / "texinfo").mkdir(parents=True)
        result = self.run_seed("--audit-tools")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("inventory only", result.stdout)
        self.assertIn(
            f"gnu-m4: formula=m4 executable=m4 homebrew=installed:{installed}",
            result.stdout,
        )
        self.assertIn(
            "bison: formula=bison executable=bison homebrew=missing",
            result.stdout,
        )
        self.assertIn(
            "texinfo: formula=texinfo executable=makeinfo homebrew=incomplete",
            result.stdout,
        )
        self.assertIn("native=unverified:", result.stdout)
        self.assertFalse(self.log.exists())
        self.assertEqual(self.run_seed("--audit-tools", "extra").returncode, 2)

    def test_audit_skips_non_homebrew_providers_and_rejects_bad_lock(self):
        system = self.run_seed(
            "--audit-tools", WHP_MACOS_DEPENDENCY_PROVIDER="system"
        )
        self.assertEqual(system.returncode, 0, system.stderr)
        self.assertIn("provider=system (not selected)", system.stdout)
        self.assertIn("homebrew=unavailable", system.stdout)
        self.assertFalse(self.log.exists())

        bad = self.run_seed("--audit-tools",
                            WHP_BREW_SEED=str(self.root / "nonexistent"))
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("WHP_BREW_SEED", bad.stderr)
        self.assertNotIn("homebrew=missing", bad.stdout)

    def test_provider_integration(self):
        prepare = (ROOT / "scripts/whp-build/prepare-build.bash").read_text()
        refresh = (ROOT / "scripts/whp-build/homebrew-deps.bash").read_text()
        self.assertIn('$SEEDS_DIR/brew.sh" --print-seed', prepare)
        self.assertIn('WHP_HOMEBREW_BREW="$selected_brew"', prepare)
        self.assertIn('"$selected_brew" --prefix', prepare)
        self.assertIn('export WHP_HOMEBREW_BREW HOMEBREW_PREFIX', prepare)
        self.assertIn('manager="$(whp_homebrew_brew_command)" || return 1', refresh)


if __name__ == "__main__":
    unittest.main()
