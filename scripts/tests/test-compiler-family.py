#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test macOS policy compiler identity without running Xcode bootstrap.

Invoke the actual policy functions in Bash; isolate only the top-level
Xcode-dependent bootstrapping, not the compiler classification logic.
"""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

# macOS reaches the temporary directory through a symlink (/var/folders is
# /private/var/folders) and reports working directories physically. Create
# temporary roots in their physical spelling so expected paths match.
tempfile.tempdir = os.path.realpath(tempfile.gettempdir())

ROOT = Path(__file__).resolve().parents[2]
POLICY = ROOT / "scripts/macos-compiler-policy.bash"
SOURCE = POLICY.read_text(encoding="utf-8")
BEGIN = SOURCE.index("set_compiler_command()\n")
END = SOURCE.index("compiler_target_triple()\n", BEGIN)
FUNCTIONS = SOURCE[BEGIN:END]


class CompilerFamilyTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="whp-compiler-family-")
        self.addCleanup(directory.cleanup)
        self.directory = Path(directory.name)

    def identify(self, executable, *, macros="", verbose="unknown compiler",
                 banner="unknown compiler", fail_preprocessor=False):
        env = dict(os.environ)
        env.update(
            WHP_TEST_MACROS=macros,
            WHP_TEST_VERBOSE=verbose,
            WHP_TEST_BANNER=banner,
            WHP_TEST_PREPROCESS_FAIL="1" if fail_preprocessor else "0",
        )
        return subprocess.run(
            ["bash", "-c", FUNCTIONS + '\ncompiler_family "$1"\n',
             "whp-family-test", str(executable)],
            env=env, capture_output=True, text=True, timeout=20, check=False,
        )

    def wrapper(self, name):
        path = self.directory / name
        path.write_text(
            "#!/bin/sh\n"
            'case "$1" in\n'
            '  -dM)\n'
            '    [ "$WHP_TEST_PREPROCESS_FAIL" != 1 ] || exit 77\n'
            '    printf "%s\\n" "$WHP_TEST_MACROS" ;;\n'
            '  -v) printf "%s\\n" "$WHP_TEST_VERBOSE" >&2 ;;\n'
            '  --version) printf "%s\\n" "$WHP_TEST_BANNER" ;;\n'
            '  *) exit 2 ;;\n'
            'esac\n',
            encoding="utf-8",
        )
        path.chmod(0o755)
        return path

    def assert_family(self, executable, expected, **kwargs):
        result = self.identify(executable, **kwargs)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), expected)
        self.assertEqual(result.stderr, "")

    def test_clang_wins_even_if_called_gcc_and_gnu_macros_exist(self):
        self.assert_family(
            self.wrapper("gcc"), "clang",
            macros="#define __GNUC__ 4\n#define __clang__ 1",
            verbose="gcc version 99.0",
            banner="GCC 99.0",
        )

    def test_real_gcc_does_not_need_gcc_executable_name(self):
        self.assert_family(
            self.wrapper("my-custom-cc"), "gcc",
            macros="#define __GNUC__ 14\n#define __GNUC_MINOR__ 2",
            verbose="gcc version 14.2.0 (GNU)",
            banner="clang version 21",
        )

    def test_gcc_banner_without_gnu_macro_is_unknown(self):
        self.assert_family(
            self.wrapper("banner-only"), "unknown",
            verbose="gcc version 99.0", banner="GCC 99.0",
        )

    def test_gnu_compatible_alternative_is_not_assumed_gcc(self):
        self.assert_family(
            self.wrapper("vendor-compiler"), "unknown",
            macros="#define __GNUC__ 13\n#define __INTEL_COMPILER 1",
            verbose="Vendor C/C++ compiler 21",
        )

    def test_clang_banner_does_not_override_gnu_compatibility(self):
        self.assert_family(
            self.wrapper("clang-banner"), "unknown",
            macros="#define __GNUC__ 12",
            verbose="clang version 21",
            banner="clang version 21",
        )

    def test_failed_macro_probe_is_unknown(self):
        self.assert_family(
            self.wrapper("preprocess-failure"), "unknown",
            verbose="gcc version 15.0",
            fail_preprocessor=True,
        )

    def test_policy_reuses_only_identical_command_and_probe_kind(self):
        begin = SOURCE.index("compiler_probe_count=0\n")
        end = SOURCE.index("# Apple defaults", begin)
        helper = SOURCE[begin:end]
        log = self.directory / "calls"
        body = r'''
set -eu
compiler_family() {
    printf 'family:%s\n' "$1" >> "$WHP_TEST_LOG"
    printf 'clang\n'
}
require_darwin_target_identity() {
    printf 'target:%s\n' "$2" >> "$WHP_TEST_LOG"
    if [[ "$2" == broken ]]; then
        return 1
    fi
    printf 'arm64-apple-macosx15.0\n'
}
'''
        calls = r'''
compiler_probe_once a family CC clang
compiler_probe_once b family OBJC clang
compiler_probe_once c family CXX clang++
compiler_probe_once d family CC 'clang -arch arm64'
compiler_probe_once t1 target CC clang
compiler_probe_once t2 target OBJC clang
if compiler_probe_once bad target CC broken; then exit 1; fi
if compiler_probe_once bad target CC broken; then exit 1; fi
[[ "$a" == clang && "$b" == clang && "$c" == clang && "$d" == clang ]]
[[ "$t1" == arm64-apple-macosx15.0 && "$t2" == "$t1" ]]
'''
        result = subprocess.run(
            ["bash", "-c", body + helper + calls],
            env=dict(os.environ, WHP_TEST_LOG=str(log)),
            capture_output=True, text=True, timeout=20, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(log.read_text(encoding="utf-8").splitlines(), [
            "family:clang", "family:clang++", "family:clang -arch arm64",
            "target:clang", "target:broken", "target:broken",
        ])

    def test_independent_compiler_pair_admission(self):
        begin = SOURCE.index("require_supported_compiler_pair()\n")
        end = SOURCE.index("# Apple defaults", begin)
        helper = SOURCE[begin:end]
        cases = (
            ("0", "clang", "clang", True),
            ("1", "gcc", "gcc", True),
            ("0", "gcc", "gcc", False),
            ("1", "clang", "gcc", False),
            ("1", "gcc", "clang", False),
            ("1", "unknown", "unknown", False),
        )
        for role in ("QEMU host artifacts", "QEMU build-machine tools"):
            for allow, c_family, cxx_family, accepted in cases:
                with self.subTest(role=role, allow=allow,
                                  c=c_family, cxx=cxx_family):
                    result = subprocess.run(
                        ["bash", "-c",
                         helper + '\nrequire_supported_compiler_pair "$@"\n',
                         "whp-pair-test", role, c_family, cxx_family],
                        env=dict(os.environ, MACOS_ALLOW_NONCLANG=allow),
                        capture_output=True, text=True, timeout=20,
                        check=False,
                    )
                    self.assertEqual(result.returncode == 0, accepted,
                                     result.stderr)
                    if not accepted:
                        self.assertIn(role, result.stderr)

    def test_macos_builder_modules_ignore_cdpath(self):
        builder = (ROOT / "scripts/macos-builder.bash").read_text(encoding="utf-8")
        startup = builder[:builder.index('source "$SCRIPT_DIR/macos-build-hygiene.bash"')]
        checkout = self.directory / "checkout"
        shadow = self.directory / "shadow"
        for root, label in ((checkout, "correct"), (shadow, "shadow")):
            modules = root / "scripts/whp-build"
            modules.mkdir(parents=True)
            (root / "build.sh").touch()
            (modules / "shell-functions.sh").touch()
            for name in ("common", "prepare-mold"):
                (modules / f"{name}.bash").write_text(
                    f'printf "%s\\n" "{label} {name}"\n', encoding="utf-8",
                )
        fixture = checkout / "scripts/macos-builder.bash"
        fixture.write_text(startup, encoding="utf-8")
        env = dict(os.environ, CDPATH=str(shadow),
                   WHP_BUILD_ENTRY_NORMALIZED="1", WHP_BUILD_BASH="bash")
        for key in ("BASH_ENV", "ENV"):
            env.pop(key, None)

        def run(path):
            return subprocess.run(
                ["bash", "--noprofile", "--norc", str(path)], cwd=checkout,
                env=env, capture_output=True, text=True, timeout=20, check=False,
            )

        for path in (Path("scripts/macos-builder.bash"), fixture):
            with self.subTest(path=path):
                result = run(path)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.splitlines(),
                                 ["correct common", "correct prepare-mold"])
        missing = checkout / "scripts/whp-build/prepare-mold.bash"
        missing.unlink()
        result = run(fixture)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("required macOS build module is missing or unreadable",
                      result.stderr)
        self.assertIn(str(missing), result.stderr)

    def test_macos_entry_resolves_checkout_from_outside(self):
        checkout = self.directory / "checkout space"
        scripts = checkout / "scripts"
        (scripts / "whp-build").mkdir(parents=True)
        (checkout / "build.sh").touch()
        (scripts / "whp-build/shell-functions.sh").touch()
        outside = self.directory / "outside"
        outside.mkdir()
        shadow = self.directory / "shadow"
        (shadow / "scripts").mkdir(parents=True)
        env = dict(os.environ, CDPATH=str(shadow))
        for key in ("BASH_ENV", "ENV"):
            env.pop(key, None)

        for suffix, shell in (("sh", "sh"), ("bash", "bash")):
            name = f"macos-builder.{suffix}"
            source = (ROOT / "scripts" / name).read_text(encoding="utf-8")
            end = source.index("\n# build.sh", source.index("unset macos_entry"))
            fixture = scripts / name
            fixture.write_text(
                source[:end] + '\nprintf "%s\\n" "$SCRIPT_DIR" "$SOURCE_DIR"\n',
                encoding="utf-8",
            )
            relative = outside / f"relative.{suffix}"
            relative.symlink_to(os.path.relpath(fixture, outside))
            absolute = outside / f"absolute.{suffix}"
            absolute.symlink_to(fixture)
            chain = outside / f"chain.{suffix}"
            chain.symlink_to(relative.name)
            alias = self.directory / f"alias-{suffix}"
            alias.symlink_to(checkout, target_is_directory=True)
            for path, cwd in (
                (fixture, outside),
                (Path("scripts") / name, checkout),
                (Path(name), scripts),
                (relative, outside),
                (absolute, outside),
                (chain, outside),
                (alias / "scripts" / name, outside),
            ):
                with self.subTest(shell=shell, path=path):
                    result = subprocess.run(
                        [shell, str(path)], cwd=cwd, env=env,
                        capture_output=True, text=True, timeout=20, check=False,
                    )
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.splitlines(),
                                     [str(scripts.resolve()), str(checkout.resolve())])
            misplaced = outside / name
            shutil.copyfile(fixture, misplaced)
            result = subprocess.run(
                [shell, str(misplaced)], cwd=outside, env=env,
                capture_output=True, text=True, timeout=20, check=False,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("does not resolve to a QEMU checkout", result.stderr)

    def test_macos_launcher_rejects_conflicting_shells(self):
        checkout = self.directory / "checkout"
        scripts = checkout / "scripts"
        (scripts / "whp-build").mkdir(parents=True)
        (checkout / "build.sh").touch()
        (scripts / "whp-build/shell-functions.sh").touch()
        fixture = scripts / "macos-builder.sh"
        shutil.copyfile(ROOT / "scripts/macos-builder.sh", fixture)
        env = dict(os.environ, WHP_BUILD_ENTRY_NORMALIZED="1",
                   WHP_BUILD_BASH="/selected/bash", CONFIG_SHELL="/other/bash")
        result = subprocess.run(
            ["sh", str(fixture)], env=env, capture_output=True,
            text=True, timeout=20, check=False,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("CONFIG_SHELL disagrees", result.stderr)

    def test_builder_alias_keeps_canonical_backend(self):
        checkout = self.directory / "checkout"
        helpers = checkout / "scripts/whp-build"
        helpers.mkdir(parents=True)
        (checkout / "build.sh").touch()
        fixture = checkout / "builder.sh"
        shutil.copyfile(ROOT / "builder.sh", fixture)
        (helpers / "shell-functions.sh").write_text(
            'whp_exec_bash() { printf "%s\\n" "$@"; }\n', encoding="utf-8",
        )
        alias = self.directory / "different-name.sh"
        alias.symlink_to(fixture)
        env = dict(os.environ, WHP_BUILD_ENTRY_NORMALIZED="1",
                   COMPILER_CACHE="none")
        env.pop("WHP_COMPILER_CACHE_CMD", None)
        result = subprocess.run(
            ["sh", str(alias), "qemu-system-ppc"], env=env,
            capture_output=True, text=True, timeout=20, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines()[-2:],
                         [str(checkout / "builder.bash"), "qemu-system-ppc"])

    def test_macos_builder_uses_selected_xcrun(self):
        builder = (ROOT / "scripts/macos-builder.bash").read_text(encoding="utf-8")
        begin = builder.index("# Match the SDK resolver")
        end = builder.index("# build.sh normally supplies", begin)
        preflight = builder[begin:end]
        policy_begin = SOURCE.index('for required in "${WHP_XCRUN_SEED:-xcrun}"')
        policy_end = SOURCE.index("set_compiler_command()", policy_begin)
        policy_preflight = SOURCE[policy_begin:policy_end]
        commands = self.directory / "bin"
        commands.mkdir()
        for name in ("xcode-select", "awk", "grep", "sed", "uname", "mktemp",
                     "dirname", "basename", "mv", "ls", "selected-xcrun"):
            executable = commands / name
            executable.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            executable.chmod(0o755)
        bash = shutil.which("bash")
        for name, expected in (("selected-xcrun", 0), ("missing-xcrun", 1)):
            with self.subTest(name=name):
                result = subprocess.run(
                    [bash, "--noprofile", "--norc", "-c", preflight],
                    env={"PATH": str(commands),
                         "WHP_XCRUN_SEED": str(commands / name)},
                    capture_output=True, text=True, timeout=20, check=False,
                )
                self.assertEqual(result.returncode, expected, result.stderr)
                if expected:
                    self.assertIn("required Apple build tool is missing", result.stderr)
                policy = subprocess.run(
                    [bash, "--noprofile", "--norc", "-c", policy_preflight],
                    env={"PATH": str(commands),
                         "WHP_XCRUN_SEED": str(commands / name)},
                    capture_output=True, text=True, timeout=20, check=False,
                )
                self.assertEqual(policy.returncode, expected, policy.stderr)

    def test_macos_policy_respects_selected_cxx_seed(self):
        begin = SOURCE.index('if [[ -z "${CXX_FOR_BUILD:-}" ]]; then')
        end = SOURCE.index("export CXX_FOR_BUILD", begin)
        setup_begin = SOURCE.index('whp_macos_policy_file=')
        setup_end = SOURCE.index('source "$whp_macos_policy_dir/whp-build/macos-target-abi.bash"', setup_begin)
        developer_begin = SOURCE.index('source "$whp_macos_policy_dir/whp-build/macos-developer-tools.sh"')
        developer_end = SOURCE.index('cc_was_set=0', developer_begin)
        fallback = (SOURCE[setup_begin:setup_end] +
                    SOURCE[developer_begin:developer_end] +
                    SOURCE[begin:end])
        scripts = self.directory / "scripts"
        helper = scripts / "whp-build"
        helper.mkdir(parents=True)
        shutil.copyfile(ROOT / "scripts/whp-build/shell-functions.sh",
                        helper / "shell-functions.sh")
        (helper / "macos-developer-tools.sh").write_text(
            'whp_apple_find_tool() { printf "/mock/apple/%s\\n" "$1"; }\n',
            encoding="utf-8")
        policy = scripts / "policy.bash"
        policy.write_text(fallback, encoding="utf-8")
        default = self.directory / "seeds"
        selected = self.directory / "alternate seeds"
        for directory, label in ((default, "default"), (selected, "selected")):
            directory.mkdir()
            seed = directory / "cxx.sh"
            seed.write_text(
                '#!/bin/sh\n[ "$1" = --print-cxx ] || exit 2\n'
                f'printf "%s\\n" /mock/{label}/clang++\n',
                encoding="utf-8",
            )
            seed.chmod(0o755)

        env = dict(os.environ)
        for key in ("BUILD_SEEDS_DIR", "SEEDS_DIR", "WHP_SEED_DIR",
                    "CXX_FOR_BUILD", "BASH_ENV", "ENV"):
            env.pop(key, None)

        def run(**overrides):
            return subprocess.run(
                ["bash", "--noprofile", "--norc", "-c",
                 'set -u; source "$1" || exit 1; '
                 '[[ ! ${whp_macos_policy_dir+x} ]] || exit 3; '
                 'printf "%s\\n" "$CXX_FOR_BUILD"',
                 "whp-cxx-test", str(policy)],
                env={**env, **overrides}, capture_output=True, text=True,
                timeout=20, check=False,
            )

        for overrides, expected in (
            ({}, "/mock/default/clang++"),
            ({"BUILD_SEEDS_DIR": str(selected)}, "/mock/selected/clang++"),
            ({"BUILD_SEEDS_DIR": str(selected), "CXX_FOR_BUILD": "/explicit/c++"},
             "/explicit/c++"),
        ):
            with self.subTest(overrides=overrides):
                result = run(**overrides)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.strip(), expected)

        (selected / "cxx.sh").write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        empty = run(BUILD_SEEDS_DIR=str(selected))
        self.assertNotEqual(empty.returncode, 0)
        self.assertIn("empty compiler", empty.stderr)
        (selected / "cxx.sh").unlink()
        missing = run(BUILD_SEEDS_DIR=str(selected))
        self.assertNotEqual(missing.returncode, 0)

    def test_native_compilers_when_installed(self):
        for name in ("clang", "gcc", "g++"):
            executable = shutil.which(name)
            if not executable:
                continue
            result = subprocess.run(
                ["bash", "-c", FUNCTIONS + '\ncompiler_family "$1"\n',
                 "whp-family-native", executable],
                capture_output=True, text=True, timeout=20, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            if name == "clang":
                self.assertEqual(result.stdout.strip(), "clang")
            else:
                # Apple /usr/bin/gcc and /usr/bin/g++ may invoke Clang.
                self.assertIn(result.stdout.strip(), ("clang", "gcc"))
            self.assertEqual(result.stderr, "")


if __name__ == "__main__":
    unittest.main()
