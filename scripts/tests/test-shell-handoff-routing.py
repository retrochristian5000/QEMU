#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the actual POSIX, Bash, Zsh, and Windows command boundaries."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HELPERS = ROOT / "scripts/whp-build/shell-functions.sh"
BUILD = (ROOT / "build.sh").read_text()
PYTHON = (ROOT / "scripts/bootstrap-python.sh").read_text()
SHELL_ENV = ("BASH_ENV", "ENV", "ZDOTDIR", "SHELLOPTS", "BASHOPTS",
             "POSIXLY_CORRECT")


def clean_env():
    return {k: v for k, v in os.environ.items() if k not in SHELL_ENV}


class ShellRouting(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="whp-shell-routing-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.bash = shutil.which("bash")
        self.assertIsNotNone(self.bash)
        self.hook = self.root / "poison"
        self.hook.write_text("exit 79\n")
        self.args = ["a b", "; no command", "*", "-n"]

    def run_shell(self, program, *args, **settings):
        return subprocess.run(
            ["/bin/sh", "-c", '. "$1"; shift\n' + program,
             "whp-fixture", str(HELPERS), *map(str, args)],
            env={**clean_env(), "WHP_BUILD_BASH": self.bash,
                 "BASH_ENV": str(self.hook), "ENV": str(self.hook), **settings},
            text=True, capture_output=True, check=False,
        )

    def test_posix_and_bash_use_their_own_interpreters(self):
        posix = self.root / "POSIX launcher.sh"
        posix.write_text(
            '#!/bin/sh\n[ -z "${BASH_ENV:-}${ENV:-}" ] || exit 81\n'
            'printf "%s\\n" "$@"\n'
        )
        bash = self.root / "Bash implementation.bash"
        bash.write_text(
            '#!/usr/bin/env bash\nset -euo pipefail\n'
            'a=(one two)\n[[ "${a[1]}" = two ]]\n'
            '[[ -z "${BASH_ENV:-}${ENV:-}" ]]\n'
            'printf "%s\\n" "$@"\n'
        )
        result = self.run_shell('whp_run_posix "$@" && printf "parent\\n"',
                                posix, *self.args)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), self.args + ["parent"])
        result = self.run_shell('whp_exec_bash "$@"', bash, *self.args)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), self.args)

    def test_admitted_macos_bash_replaces_posix_launcher_only_in_posix_mode(self):
        candidate = self.root / "brew bash"
        # Copy the contents, not macOS protected file flags.
        shutil.copy(self.bash, candidate)
        program = (
            'test -n "${BASH_VERSION:-}" && shopt -oq posix && '
            '[ -z "${BASH_ENV:-}${ENV:-}" ] && printf "%s\\n" "$BASH" "$@"'
        )
        settings = dict(WHP_HOST_OS="macos", WHP_BUILD_BASH=str(candidate),
                        WHP_BUILD_BASH_ADMITTED="1")
        result = self.run_shell('code=$1; shift; whp_run_posix -c "$code" whp "$@"',
                                program, *self.args, **settings)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [str(candidate), *self.args])

        result = self.run_shell('whp_exec_bash -c "if shopt -oq posix; then exit 1; fi; printf native"',
                                **settings)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "native")
        # Missing admitted shell must not silently switch interpreters.
        candidate.unlink()
        result = self.run_shell('whp_run_posix -c "exit 0"', **settings)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("admitted POSIX Bash", result.stderr)
        settings["WHP_BUILD_BASH_ADMITTED"] = "0"
        result = self.run_shell('whp_run_posix -c "exit 0"', **settings)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_admitted_system_bash_is_not_replaced_by_sh(self):
        # A deliberate system Bash choice is still a verified interpreter;
        # /bin/sh may be a different implementation or an older dispatcher.
        result = self.run_shell(
            '''whp_run_posix -c 'test -n "${BASH_VERSION:-}" && shopt -oq posix && printf "%s" "$BASH"' ''',
            WHP_HOST_OS="macos", WHP_BUILD_BASH="/bin/bash",
            WHP_BUILD_BASH_ADMITTED="1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "/bin/bash")

    def test_host_metadata_seed_uses_admitted_shell(self):
        # Execute the actual host-tools preparation entry with a readable
        # non-executable seed, not a source-text-only assertion.
        seeds = self.root / "seed directory"
        seeds.mkdir()
        seed = seeds / "pkg-config.sh"
        seed.write_text(
            '#!/bin/sh\n'
            'test -n "${BASH_VERSION:-}" && shopt -oq posix || exit 91\n'
            '[ -z "${BASH_ENV:-}${ENV:-}" ] || exit 92\n'
            'printf "/fixture/pkgconf\n"\n'
        )
        seed.chmod(0o600)
        env = dict(clean_env(), SOURCE_DIR=str(ROOT),
                   BUILD_SEEDS_DIR=str(seeds), HOST_OS="Darwin",
                   WHP_HOST_OS="macos", WHP_BUILD_BASH=self.bash,
                   WHP_BUILD_BASH_ADMITTED="1",
                   DEVELOPER_DIR="/fixture/developer", SDKROOT="/fixture/sdk",
                   MACOS_SDK_VERSION="15.0", MACOS_ARCH_FLAGS="0",
                   CC="cc", CXX="c++", OBJC="cc",
                   CC_FOR_BUILD="cc", CXX_FOR_BUILD="c++", OBJC_FOR_BUILD="cc",
                   STRIP_FOR_BUILD="strip", WHP_MACOS_DEPENDENCY_PROVIDER="system",
                   PKG_CONFIG_FOR_BUILD="pkgconf")
        prepare = ROOT / "scripts/whp-build/prepare-build.bash"
        result = subprocess.run(
            [self.bash, "-c", 'source "$1"; export BASH_ENV="$2" ENV="$2"; '
             'whp_prepare_host_tools && printf "%s" "$PKG_CONFIG_FOR_BUILD"',
             "fixture", str(prepare), str(self.hook)], env=env,
            capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "/fixture/pkgconf")

    @unittest.skipUnless(shutil.which("zsh"), "optional native Zsh unavailable")
    def test_selected_zsh_is_retained_if_bash_not_admitted(self):
        result = self.run_shell(
            '''whp_run_posix -c 'test -n "${ZSH_VERSION:-}" && printf zsh' ''',
            WHP_HOST_OS="macos", WHP_BUILD_BASH_ADMITTED="0",
            WHP_BUILD_FRONTEND_KIND="zsh",
            WHP_BUILD_FRONTEND_SHELL=shutil.which("zsh"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "zsh")

    @unittest.skipUnless(shutil.which("zsh"), "optional native Zsh unavailable")
    def test_zsh_selects_sh_emulation_before_parsing(self):
        # The selected Zsh must parse the POSIX wrapper in sh emulation,
        # without re-entering the system sh front door.
        script = self.root / "POSIX launcher.sh"
        script.write_text(
            '#!/bin/sh\n[ -n "${ZSH_VERSION:-}" ] || exit 82\n'
            '[ -z "${BASH_ENV:-}${ENV:-}${ZDOTDIR:-}" ] || exit 81\n'
            'words="one two"; set -- "$@" $words; [ "$#" = 6 ] || exit 85\n'
            'printf "%s\\n" "$@"\n'
        )
        result = self.run_shell('whp_exec_zsh_posix "$@"', script,
                                *self.args, WHP_BUILD_FRONTEND_SHELL=shutil.which("zsh"),
                                ZDOTDIR=str(self.root))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), self.args + ["one", "two"])

    @unittest.skipUnless(shutil.which("zsh"), "optional native Zsh unavailable")
    def test_real_macos_wrapper_hands_off_to_bash(self):
        checkout = self.root / "checkout with spaces"
        scripts = checkout / "scripts"
        whp = scripts / "whp-build"
        whp.mkdir(parents=True)
        (checkout / "build.sh").touch()
        shutil.copy(HELPERS, whp / HELPERS.name)
        wrapper = scripts / "macos-builder.sh"
        shutil.copy(ROOT / "scripts/macos-builder.sh", wrapper)
        (scripts / "macos-builder.bash").write_text(
            '#!/usr/bin/env bash\nset -euo pipefail\n'
            'if shopt -oq posix; then exit 86; fi\n'
            'a=(one two); [[ "${a[1]}" = two ]]\n'
            '[[ -z "${BASH_ENV:-}${ENV:-}" ]]\n'
            'printf "%s\\n" "$@"\n'
        )
        alias = self.root / "wrapper alias"
        alias.symlink_to(wrapper)
        result = self.run_shell(
            'whp_exec_zsh_posix "$@"', alias, *self.args,
            WHP_BUILD_FRONTEND_SHELL=shutil.which("zsh"),
            WHP_BUILD_ENTRY_NORMALIZED="1", CONFIG_SHELL=self.bash)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), self.args)

    def test_native_llvm_wrapper_cannot_run_bash_env_before_cleanup(self):
        directory = self.root / "scripts"
        directory.mkdir()
        # The exact public assignment must run the POSIX wrapper even if Bash
        # would execute a poisoned startup file before the wrapper can clean it.
        line = next(line for line in BUILD.splitlines()
                    if line.lstrip().startswith("NATIVE_LLVM_DIR=$("))
        self.assertIn("whp_run_frontend_posix", line)
        (directory / "bootstrap-native-clang.sh").write_text(
            '#!/bin/sh\n[ -z "${BASH_ENV:-}" ] || exit 83\n'
            'case "${WHP_BUILD_FRONTEND_KIND:-bash}" in\n'
            ' zsh) [ -n "${ZSH_VERSION:-}" ] || exit 87 ;;\n'
            ' *) [ -z "${ZSH_VERSION:-}" ] || exit 88 ;;\n'
            'esac\n'
            'printf "/test/llvm\\n"\n'
        )
        for kind in ("bash", "zsh"):
            if kind == "zsh" and not shutil.which("zsh"):
                continue
            result = self.run_shell(
                line + '\nprintf "%s\\n" "$NATIVE_LLVM_DIR"',
                SOURCE_DIR=str(self.root), WHP_BUILD_FRONTEND_KIND=kind,
                WHP_BUILD_FRONTEND_SHELL=shutil.which("zsh") or "")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), "/test/llvm")

    def test_preflight_returns_failure_when_called_in_conditional(self):
        whp = self.root / "scripts/whp-build"
        whp.mkdir(parents=True)
        shutil.copy(HELPERS, whp / HELPERS.name)
        (whp / "shell-inventory.bash").write_text(
            'WHP_POSIX_BUILD_SCRIPTS=("$SOURCE_DIR/posix.sh")\n'
            'WHP_BASH_BUILD_SCRIPTS=("$SOURCE_DIR/bash.bash")\n'
        )
        preflight = ROOT / "scripts/whp-build/preflight.bash"
        for bad in (None, "posix.sh", "bash.bash"):
            for name in ("posix.sh", "bash.bash"):
                (self.root / name).write_text("if true; then\n" if bad == name
                                              else "printf ok\\n\n")
            result = subprocess.run(
                [self.bash, "-c",
                 'source "$1"; export BASH_ENV="$2"; '
                 'if whp_validate_build_scripts; then exit 0; else exit 2; fi',
                 "whp-fixture", str(preflight), str(self.hook)],
                env=dict(clean_env(), SOURCE_DIR=str(self.root),
                         WHP_BUILD_BASH=self.bash),
                text=True, capture_output=True,
            )
            self.assertEqual(result.returncode, 2 if bad else 0,
                             result.stdout + result.stderr)
            self.assertEqual("syntax: verified" in result.stdout, bad is None)

    def test_pcbuild_cmd_switches_exclude_msys_argument_rewriting(self):
        cmd = self.root / "cmd.exe"
        cmd.write_text(
            '#!/bin/sh\n[ "$MSYS2_ARG_CONV_EXCL" = "*" ] && '
            '[ "$MSYS_NO_PATHCONV" = 1 ] || exit 84\n'
            'printf "%s\\n" "$@"\n'
        )
        cmd.chmod(0o755)
        (self.root / "PCbuild").mkdir()
        start = PYTHON.index('        (\n            cd "$windows_source/PCbuild"')
        end = PYTHON.index('\n        built_python=', start)
        block = PYTHON[start:end]
        for platform in ("x64", "Win32", "ARM64"):
            result = subprocess.run(
                ["/bin/sh", "-c", block],
                env=dict(clean_env(), PATH=f"{self.root}:{os.environ['PATH']}",
                         windows_source=str(self.root), pc_platform=platform),
                text=True, capture_output=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.splitlines(),
                             ["/d", "/s", "/c", f"build.bat -p {platform} -q"])


if __name__ == "__main__":
    unittest.main()
