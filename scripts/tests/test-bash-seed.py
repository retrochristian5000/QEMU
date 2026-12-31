#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test the independent Bash seed without building Bash or QEMU."""
import os
from pathlib import Path
import shutil
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/bash.sh"
HOST_TOOLS = ROOT / "scripts/whp-build/host-tools.sh"

class BashSeedTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="whp-bash-seed-")
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)
        self.native = shutil.which("bash")
        if not self.native:
            self.skipTest("native Bash required")
        self.env = dict(os.environ)
        for key in ("WHP_BASH_SEED", "WHP_BASH_BOOTSTRAP_SEED", "WHP_BUILD_BASH"):
            self.env.pop(key, None)

    def run_seed(self, *args, override=None):
        return subprocess.run(
            ["/bin/sh", str(SEED), *args],
            env=override or self.env, capture_output=True, text=True,
            check=False, timeout=15,
        )

    def test_host_seed_and_forwarded_arguments(self):
        selected = self.run_seed("--print-seed")
        self.assertEqual(selected.returncode, 0, selected.stderr)
        self.assertTrue(Path(selected.stdout.strip()).is_file())
        self.assertEqual(self.run_seed("--check").returncode, 0)
        env = dict(self.env, WHP_BASH_SEED=self.native)
        chosen = self.run_seed("--print-bash", override=env)
        self.assertEqual(chosen.returncode, 0, chosen.stderr)
        self.assertEqual(Path(chosen.stdout.strip()).resolve(),
                         Path(self.native).resolve())
        run = self.run_seed("--noprofile", "--norc", "-c",
                            'a=(one two); printf "%s:%s" "${#a[@]}" "$1"',
                            "seed", "two words", override=env)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(run.stdout, "2:two words")

    def test_promoted_bash_supersedes_root_for_active_calls(self):
        root = self.dir / "root-bash"
        active = self.dir / "active-bash"
        for path in (root, active):
            # Preserve executable contents/mode, not protected macOS
            # system file flags which cannot be copied into a fixture.
            shutil.copy(self.native, path)
        env = dict(self.env, WHP_BASH_BOOTSTRAP_SEED=str(root),
                   WHP_BUILD_BASH=str(active))
        self.assertEqual(self.run_seed("--print-seed", override=env).stdout.strip(),
                         str(root))
        self.assertEqual(self.run_seed("--print-bash", override=env).stdout.strip(),
                         str(active))
        run = self.run_seed("--noprofile", "--norc", "-c",
                            'printf "%s" "$BASH"', override=env)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(run.stdout, str(active))
        env["WHP_BUILD_BASH"] = str(self.dir / "missing-bash")
        for args in (("--print-bash",), ("-c", "exit 0")):
            result = self.run_seed(*args, override=env)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("WHP_BUILD_BASH", result.stderr)
        self.assertEqual(self.run_seed("--print-seed", override=env).stdout.strip(),
                         str(root))

    def test_explicit_bad_seed_never_falls_back(self):
        weak = self.dir / "version-only-bash"
        weak.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        weak.chmod(0o755)
        for candidate in (str(self.dir / "missing"), "bash --noprofile",
                          str(SEED), str(weak)):
            with self.subTest(candidate=candidate):
                result = self.run_seed("--print-seed", override=dict(
                    self.env, WHP_BASH_SEED=candidate))
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("WHP_BASH_SEED", result.stderr)

    def test_sh_alias_is_not_a_native_bash_seed(self):
        alias = self.dir / "sh"
        alias.symlink_to(self.native)
        for key, flag in (("WHP_BASH_SEED", "--print-seed"),
                          ("WHP_BUILD_BASH", "--print-bash")):
            result = self.run_seed(flag, override=dict(
                self.env, **{key: str(alias)}))
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn(key, result.stderr)

    def test_copy_or_symlink_cannot_recurse(self):
        copied = self.dir / "copied-seed"
        copied.write_bytes(SEED.read_bytes())
        copied.chmod(0o755)
        symlink = self.dir / "bash-alias"
        symlink.symlink_to(copied)
        for candidate in (copied, symlink):
            with self.subTest(path=str(candidate)):
                result = self.run_seed("--print-seed", override=dict(
                    self.env, WHP_BASH_SEED=str(candidate)))
                self.assertNotEqual(result.returncode, 0)

    def test_startup_hooks_cannot_override_selection_or_execution(self):
        hook = self.dir / "startup"
        hook.write_text("exit 79\n", encoding="utf-8")
        env = dict(self.env, WHP_BASH_SEED=self.native, BASH_ENV=str(hook),
                   ENV=str(hook), POSIXLY_CORRECT="y")
        self.assertEqual(self.run_seed("--print-seed", override=env).returncode, 0)
        run = self.run_seed("-c", 'test -z "${BASH_ENV:-}" && printf clean',
                            override=env)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(run.stdout, "clean")

    def version_fixture(self, path, version):
        # Run the real Bash capability probe, then substitute only the
        # reported release. This lets Linux test ordering without installing
        # multiple Bash builds; macOS separately tests its real system shell.
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(
            '#!/bin/sh\n'
            'if [ "${1:-}" = --noprofile ] && [ "${2:-}" = --norc ] && '
            '[ "${3:-}" = -c ]; then\n'
            '  case "$4" in *whp-bash-seed-ok*)\n'
            f'    {shlex.quote(self.native)} "$@" >/dev/null || exit $?\n'
            f'    printf "whp-bash-seed-ok {version}\\n"; exit 0 ;;\n'
            '  esac\nfi\n'
            f'exec {shlex.quote(self.native)} "$@"\n')
        path.chmod(0o755)
        return path

    def test_darwin_prefers_newer_installed_homebrew_even_off_path(self):
        bin_dir = self.dir / "path"
        prefix = self.dir / "brew prefix"
        brew = prefix / "bin/brew"
        brew.parent.mkdir(parents=True)
        brew_log = self.dir / "brew.log"
        brew.write_text(
            '#!/bin/sh\n'
            'printf "%s\\n" "$*" >> "$WHP_TEST_BREW_LOG"\n'
            'case "$*" in\n'
            '  --version) echo "Homebrew 5.0" ;;\n'
            '  --prefix) printf "%s\\n" "$HOMEBREW_PREFIX" ;;\n'
            '  "--prefix --installed bash") printf "%s/opt/bash\\n" "$HOMEBREW_PREFIX" ;;\n'
            '  *) exit 1 ;;\nesac\n')
        brew.chmod(0o755)
        path_bash = self.version_fixture(bin_dir / "bash", "99.2.9")
        formula = self.version_fixture(prefix / "opt/bash/bin/bash", "99.2.10")
        uname = bin_dir / "uname"
        uname.write_text('#!/bin/sh\ncase "$1" in -s) echo Darwin ;; -m) echo arm64 ;; esac\n')
        uname.chmod(0o755)
        env = dict(self.env, PATH=f"{bin_dir}:/usr/bin:/bin",
                   HOMEBREW_PREFIX=str(prefix), WHP_BREW_SEED=str(brew),
                   WHP_HOMEBREW_BREW="", WHP_MACOS_DEPENDENCY_PROVIDER="auto",
                   WHP_TEST_BREW_LOG=str(brew_log))

        result = self.run_seed("--print-seed", override=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(formula))

        # A stale managed Bash on PATH is not an independent seed.
        managed = self.version_fixture(self.dir / "build/deps/bash/bin/bash", "100.0.0")
        managed_env = dict(env, BUILD_DIR=str(self.dir / "build"),
                           PATH=f"{managed.parent}:{env['PATH']}")
        self.assertEqual(self.run_seed("--print-seed", override=managed_env).stdout.strip(),
                         str(formula))

        # Compare numeric patch levels, not lexicographic banners or PATH.
        self.version_fixture(formula, "99.2.8")
        result = self.run_seed("--print-seed", override=env)
        self.assertEqual(result.stdout.strip(), str(path_bash))
        formula.unlink()
        result = self.run_seed("--print-seed", override=env)
        self.assertEqual(result.stdout.strip(), str(path_bash))
        self.assertTrue(all(line in ("--whp-brew-adapter-probe", "--version",
                                    "--prefix", "--prefix --installed bash")
                            for line in brew_log.read_text().splitlines()))
        # An explicitly selected older Bash is not overridden.
        result = self.run_seed("--print-seed",
                               override=dict(env, WHP_BASH_SEED=self.native))
        self.assertEqual(result.stdout.strip(), self.native)

    def run_handoff(self, *, host="linux", mode="auto", cache=True,
                    managed_works=True, seed_works=True, explicit=False,
                    portable=False, formula_seed=False, binutils=False):
        # Run the production handoff stage in isolation. The expensive
        # bootstrap is represented by a validated copied Bash and a call log.
        source = HOST_TOOLS.read_text(encoding="utf-8")
        start = source.index("BOOTSTRAP_BASH=$(whp_normalize_auto_switch")
        end = source.find("# Git source acquisition", start)
        section = source[start:end if end >= 0 else len(source)]

        build = self.dir / "build"
        active = build / "deps/bash/bin/bash"
        root = self.dir / ("brew/opt/bash/bin/bash" if formula_seed else "root-bash")
        root.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(self.native, root)
        active.parent.mkdir(parents=True, exist_ok=True)
        if cache or managed_works:
            shutil.copy(self.native, active)
        if cache:
            (active.parent.parent / ".whp-bash-bootstrap").touch()
        log = self.dir / "calls"
        log.write_text("")
        seeds = self.dir / "seeds"
        seeds.mkdir(exist_ok=True)
        adapter = seeds / "bash.sh"
        adapter.write_text(
            '#!/bin/sh\nprintf "seed\\n" >> "$WHP_TEST_CALLS"\n'
            f'exec /bin/sh "{SEED}" "$@"\n'
        )
        adapter.chmod(0o755)
        python = self.dir / "fixture-python"
        python.write_text(
            '#!/bin/sh\nprintf "managed\\n" >> "$WHP_TEST_CALLS"\n'
            + ('printf "%s\\n" "$WHP_TEST_ACTIVE"\n' if managed_works else 'exit 1\n')
        )
        python.chmod(0o755)
        env = dict(
            self.env, SOURCE_DIR=str(ROOT), SEEDS_DIR=str(seeds),
            BUILD_DIR=str(build), PYTHON=str(python), WHP_HOST_OS=host,
            WHP_BUILD_BASH_EXPLICIT="1" if explicit else "0",
            WHP_BUILD_BASH=str(root) if explicit else "",
            WHP_BASH_SEED=str(root if seed_works else self.dir / "missing"),
            BOOTSTRAP_BASH=mode, WHP_FORCE_PORTABLE_CORE="1" if portable else "0",
            WHP_TEST_CALLS=str(log), WHP_TEST_ACTIVE=str(active),
            BOOTSTRAP_NATIVE_BINUTILS="1" if binutils else "0",
            WHP_ACTIVE_TOOL_DIRS="", CONFIG_SHELL="/unrelated/old-shell",
        )
        for key in ("WHP_NATIVE_TOOL_PREFIX", "WHP_SHELL_PROBE_ONLY",
                    "WHP_PORTABLE_PROBE_ONLY", "WHP_BUILD_DIR_PROBE_ONLY"):
            env.pop(key, None)
        script = (
            '. "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"\n'
            '. "$SOURCE_DIR/scripts/whp-build/native-tool-prefix.sh"\n'
            'whp_native_tool_prefix_init || exit 1\n'
            'whp_native_binutils_promote() {\n'
            '  test "$WHP_BUILD_BASH_ADMITTED" = 1 && test "$CONFIG_SHELL" = "$WHP_BUILD_BASH" &&\n'
            '  test "$1" = "$PYTHON" && printf "binutils\\n" >> "$WHP_TEST_CALLS"\n'
            '}\n'
            + section + '\nprintf "%s|%s|%s\\n" "$WHP_BUILD_BASH" "$CONFIG_SHELL" "$(command -v bash)"\n'
        )
        result = subprocess.run(["/bin/sh", "-c", script], env=env,
                                capture_output=True, text=True, timeout=15)
        return result, log.read_text().splitlines(), root, active

    def test_managed_cache_wins_before_seed_on_linux(self):
        result, calls, root, active = self.run_handoff(seed_works=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["managed"])
        self.assertEqual(result.stdout.strip(), f"{active}|{active}|{active}")

    def test_macos_managed_shell_wins_before_seed(self):
        result, calls, root, active = self.run_handoff(host="macos", seed_works=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["managed"])
        self.assertEqual(result.stdout.strip(), f"{active}|{active}|{active}")

    def test_failed_managed_auto_uses_independent_seed(self):
        result, calls, root, active = self.run_handoff(managed_works=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["managed", "seed"])
        self.assertTrue(result.stdout.startswith(f"{root}|{root}|"))

    def test_keg_only_fallback_is_published_for_env_bash(self):
        result, calls, root, active = self.run_handoff(
            host="macos", mode="0", formula_seed=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["seed"])
        self.assertEqual(result.stdout.strip(), f"{root}|{root}|{root}")

    def test_forced_managed_failure_does_not_fall_back(self):
        result, calls, root, active = self.run_handoff(mode="1", managed_works=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, ["managed"])

    def test_disabled_and_portable_do_not_bootstrap(self):
        for options in ({"mode": "0"}, {"portable": True}):
            with self.subTest(options=options):
                result, calls, root, active = self.run_handoff(**options)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(calls, ["seed"])
                self.assertTrue(result.stdout.startswith(f"{root}|{root}|"))

    def test_explicit_shell_remains_authoritative(self):
        result, calls, root, active = self.run_handoff(explicit=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("managed", calls)
        self.assertTrue(result.stdout.startswith(f"{root}|{root}|"))

    def test_auto_with_no_cache_uses_host_without_build(self):
        result, calls, root, active = self.run_handoff(cache=False, managed_works=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["seed"])
        self.assertTrue(result.stdout.startswith(f"{root}|{root}|"))

    def test_bash_before_native_binutils(self):
        result, calls, _, _ = self.run_handoff(host="macos", mode="1", seed_works=False,
                                               binutils=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["managed", "binutils"])
        result, calls, _, _ = self.run_handoff(host="macos", mode="1", managed_works=False,
                                               binutils=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, ["managed"])

    def test_handoff_precedes_autotools_and_other_managed_hosts(self):
        source = HOST_TOOLS.read_text(encoding="utf-8")
        self.assertLess(source.index('CONFIG_SHELL="$WHP_BUILD_BASH"'),
                        source.index('whp_prepare_bootstrap_zlib'))
        self.assertLess(source.index('CONFIG_SHELL="$WHP_BUILD_BASH"'),
                        source.index('scripts/ensure-autoconf.py'))


if __name__ == "__main__":
    unittest.main()
