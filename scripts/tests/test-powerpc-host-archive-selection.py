#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Execute the real PowerPC host-tool resolver without source downloads."""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / "scripts/bootstrap-powerpc-toolchain.bash").read_text(
    encoding="utf-8"
)


def source_function(name: str) -> str:
    """Extract a top-level Bash function, not a copy of its selection policy."""
    start = SOURCE.index(f"{name}()\n{{\n")
    end = SOURCE.index("\n}\n", start) + 2
    return SOURCE[start:end]


# Exercise the exact GNU PowerPC build/host admission functions with the
# shared Apple-specific ABI parser. No macOS runner or source download is
# necessary to distinguish aliases from a real Canadian-cross request.
DARWIN_ABI_HELPERS = (ROOT / "scripts/whp-build/macos-target-abi.bash").read_text(
    encoding="utf-8"
)
TRIPLET_HELPERS = (
    "set -euo pipefail\n"
    + DARWIN_ABI_HELPERS + "\n"
    + source_function("toolchain_build_host_triplets_match") + "\n"
    + source_function("toolchain_darwin_build_matches_process") + "\n"
    + source_function("toolchain_darwin_arm64e_gnu_host") + "\n"
    + 'case "$1" in\n'
    + '  roles) toolchain_build_host_triplets_match "$2" "$3" "$4" ;;\n'
    + '  process) toolchain_darwin_build_matches_process "$2" "$3" ;;\n'
    + '  gnu-host) toolchain_darwin_arm64e_gnu_host "$2" "$3" ;;\n'
    + '  *) exit 2 ;;\n'
    + 'esac\n'
)


BASH_HELPERS = (
    "set -euo pipefail\n"
    + source_function("set_command") + "\n"
    + source_function("resolve_host_tool") + "\n"
    + "resolve_host_tool TOOLCHAIN_HOST_AR ar\n"
    + "resolve_host_tool TOOLCHAIN_HOST_RANLIB ranlib\n"
    + 'printf "%s\\n%s\\n" "$TOOLCHAIN_HOST_AR" "$TOOLCHAIN_HOST_RANLIB"\n'
)


class HostArchiveSelection(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="whp-powerpc-ar-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.ar_build = self.executable("build-ar")
        self.ar_seed = self.executable("seed-ar")
        self.ar_explicit = self.executable("explicit-ar")
        self.ranlib_build = self.executable("build-ranlib")
        self.ranlib_seed = self.executable("seed-ranlib")
        self.ranlib_explicit = self.executable("explicit-ranlib")
        self.executable("ar")
        self.executable("ranlib")

    def executable(self, name):
        path = self.bin / name
        path.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        path.chmod(0o755)
        return str(path)

    def run_selection(self, **values):
        env = os.environ.copy()
        for name in (
            "AR", "RANLIB", "AR_FOR_BUILD", "RANLIB_FOR_BUILD",
            "WHP_AR_SEED", "WHP_RANLIB_SEED", "TOOLCHAIN_HOST_AR",
            "TOOLCHAIN_HOST_RANLIB", "AR_FOR_TARGET", "RANLIB_FOR_TARGET",
        ):
            env.pop(name, None)
        env["PATH"] = str(self.bin) + os.pathsep + env.get("PATH", "/usr/bin:/bin")
        env.update(values)
        return subprocess.run(
            ["/bin/bash", "-c", BASH_HELPERS],
            env=env, capture_output=True, text=True, timeout=10, check=False,
        )

    def assert_selected(self, expected_ar, expected_ranlib, **overrides):
        result = self.run_selection(**overrides)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, expected_ar + "\n" + expected_ranlib + "\n")

    def test_inherits_existing_build_machine_pair(self):
        self.assert_selected(
            self.ar_build, self.ranlib_build,
            AR_FOR_BUILD=self.ar_build, RANLIB_FOR_BUILD=self.ranlib_build,
            AR=self.ar_explicit, RANLIB=self.ranlib_explicit,
            AR_FOR_TARGET=self.ar_explicit, RANLIB_FOR_TARGET=self.ranlib_explicit,
        )

    def test_seed_overrides_fallback_build_tools(self):
        self.assert_selected(
            self.ar_seed, self.ranlib_seed,
            WHP_AR_SEED=self.ar_seed, WHP_RANLIB_SEED=self.ranlib_seed,
            AR_FOR_BUILD=self.ar_build, RANLIB_FOR_BUILD=self.ranlib_build,
        )

    def test_explicit_toolchain_hosts_take_priority(self):
        self.assert_selected(
            self.ar_explicit, self.ranlib_explicit,
            TOOLCHAIN_HOST_AR=self.ar_explicit,
            TOOLCHAIN_HOST_RANLIB=self.ranlib_explicit,
            WHP_AR_SEED=self.ar_seed, WHP_RANLIB_SEED=self.ranlib_seed,
            AR_FOR_BUILD=self.ar_build, RANLIB_FOR_BUILD=self.ranlib_build,
        )

    def test_generic_discovery_only_if_no_host_role_is_defined(self):
        # Darwin intentionally discovers the active Xcode/CLT archive tools
        # through xcrun. Other hosts use generic PATH discovery instead.
        if sys.platform == "darwin":
            result = self.run_selection(
                AR=self.ar_explicit, RANLIB=self.ranlib_explicit,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            selected = result.stdout.splitlines()
            self.assertEqual(len(selected), 2)
            for program, path in zip(("ar", "ranlib"), selected):
                self.assertEqual(Path(path).name, program)
                self.assertTrue(Path(path).is_file())
                self.assertTrue(os.access(path, os.X_OK))
                self.assertNotEqual(path, str(self.bin / program))
        else:
            self.assert_selected(str(self.bin / "ar"), str(self.bin / "ranlib"),
                                 AR=self.ar_explicit, RANLIB=self.ranlib_explicit)

    def test_relative_tool_names_are_locked_to_absolute_paths(self):
        self.assert_selected(str(self.bin / "ar"), str(self.bin / "ranlib"),
                             AR_FOR_BUILD="ar", RANLIB_FOR_BUILD="ranlib")

    def test_invalid_explicit_selection_does_not_fall_back(self):
        result = self.run_selection(AR_FOR_BUILD=str(self.root / "missing-ar"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("command is not executable", result.stderr)
        result = self.run_selection(AR_FOR_BUILD=f"{self.ar_build} --bogus")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must name one executable", result.stderr)

    def test_libtool_environment_isolation(self):
        foreign = dict.fromkeys((
            "LTCC", "LTCFLAGS", "LIBTOOL", "LIBTOOLIZE",
            "LIBTOOLIZE_OPTIONS", "LT_SYS_LIBRARY_PATH", "LT_MULTI_MODULE",
            "_lt_pkgdatadir", "lt_cv_apple_cc_single_mod",
            "MAKEFLAGS", "MFLAGS", "GNUMAKEFLAGS", "MAKEOVERRIDES", "MAKEFILES",
        ), "foreign")
        selected = {
            "WHP_LIBTOOL_SEED": "/native/libtool",
            "WHP_LIBTOOLIZE_SEED": "/native/libtoolize",
            "WHP_APPLE_LIBTOOL_SEED": "/native/apple-libtool",
            "LIBTOOLISH": "unrelated",
            "SDKROOT": "/native/SDK",
            "TOOLCHAIN_HOST_AR": self.ar_explicit,
            "TOOLCHAIN_HOST_RANLIB": self.ranlib_explicit,
        }
        script = (
            "set -euo pipefail\n"
            # Exercise the managed profile even on a full system Bash.
            "if type -t compgen >/dev/null; then enable -n compgen; fi\n"
            + source_function("clear_inherited_libtool_environment")
            + "\nclear_inherited_libtool_environment\nenv\n"
        )
        for overrides in ({}, foreign):
            with self.subTest(overrides=overrides):
                env = {"PATH": os.defpath, **overrides, **selected}
                result = subprocess.run(
                    ["/bin/bash", "-c", script], env=env,
                    capture_output=True, text=True, timeout=10, check=True,
                )
                actual = dict(line.split("=", 1)
                              for line in result.stdout.splitlines())
                self.assertTrue(foreign.keys().isdisjoint(actual))
                for name, value in selected.items():
                    self.assertEqual(actual[name], value)
        self.assertIn("\nclear_inherited_libtool_environment\n", SOURCE)
        self.assertLess(SOURCE.index("\nclear_inherited_libtool_environment\n"),
                        SOURCE.index('common_host_env=('))

    def test_configure_inherits_selected_identity(self):
        self.assertIn('"AR=$TOOLCHAIN_HOST_AR"', SOURCE)
        self.assertIn('"AR_FOR_BUILD=$TOOLCHAIN_HOST_AR"', SOURCE)
        self.assertIn('"RANLIB=$TOOLCHAIN_HOST_RANLIB"', SOURCE)
        self.assertIn('"RANLIB_FOR_BUILD=$TOOLCHAIN_HOST_RANLIB"', SOURCE)
        self.assertIn("-u AR_FOR_TARGET", SOURCE)
        self.assertIn("-u RANLIB_FOR_TARGET", SOURCE)


class HostTripletAdmission(unittest.TestCase):
    def probe(self, *args):
        return subprocess.run(
            ["/bin/bash", "-c", TRIPLET_HELPERS, "--", *args],
            capture_output=True, text=True, timeout=10, check=False,
        )

    def test_equivalent_apple_darwin_and_macosx_native_hosts(self):
        # The original build/host strings remain different: only the
        # comparison key is normalized, so configure and cache retain intent.
        for build, host in (
            ("aarch64-apple-darwin24.6", "aarch64-apple-macosx15.6"),
            ("arm64-apple-darwin25.2.0", "aarch64-apple-macosx26.2"),
            ("arm64-apple-macosx27.2", "aarch64-apple-darwin27.2.0"),
            ("x86_64-apple-darwin22", "x86_64-apple-macosx13.0"),
            ("arm64e-apple-darwin27.2.0", "arm64e-apple-macosx27.2"),
        ):
            with self.subTest(build=build, host=host):
                result = self.probe("roles", build, host, "Darwin")
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_genuine_canadian_cross_and_nonapple_darwin_rejected(self):
        for build, host, platform in (
            ("aarch64-apple-darwin24.6", "aarch64-apple-macosx15.7", "Darwin"),
            ("aarch64-apple-darwin24.6", "arm64e-apple-macosx15.6", "Darwin"),
            ("aarch64-apple-darwin24.6", "x86_64-apple-macosx15.6", "Darwin"),
            ("aarch64-unknown-darwin24.6", "aarch64-apple-macosx15.6", "Darwin"),
            ("aarch64-apple-darwin24.6", "aarch64-unknown-darwin24.6", "Darwin"),
            ("aarch64-apple-ios17.0", "aarch64-apple-macosx15.6", "Darwin"),
            ("aarch64-apple-darwin24.6-simulator", "aarch64-apple-macosx15.6", "Darwin"),
            ("aarch64-apple-darwin24.6", "aarch64-apple-macosx15.6", "Linux"),
            ("aarch64-unknown-linux-gnu", "x86_64-unknown-linux-gnu", "Linux"),
        ):
            with self.subTest(build=build, host=host, platform=platform):
                result = self.probe("roles", build, host, platform)
                self.assertNotEqual(result.returncode, 0)

        # Exact GNU/Linux build/host matches remain admitted as before.
        same = self.probe(
            "roles", "x86_64-unknown-linux-gnu",
            "x86_64-unknown-linux-gnu", "Linux",
        )
        self.assertEqual(same.returncode, 0, same.stderr)

    def test_darwin_process_matches_product_or_kernel_target(self):
        for triple, process, accepted in (
            ("aarch64-apple-darwin24.6", "arm64", True),
            ("aarch64-apple-macosx15.6", "arm64", True),
            ("arm64-apple-macosx15.6", "aarch64", True),
            ("x86_64-apple-darwin22", "x86_64", True),
            ("x86_64-apple-macosx13.0", "x86_64", True),
            ("aarch64-unknown-darwin24.6", "arm64", False),
            ("aarch64-apple-ios17.0", "arm64", False),
            ("arm64e-apple-macosx27.2", "arm64", True),
            ("arm64e-apple-darwin27.2", "arm64e", True),
            ("aarch64-apple-darwin27.2", "arm64e", True),
            ("arm64e-apple-macosx27.2", "x86_64", False),
            ("x86_64-apple-macosx15.6", "arm64", False),
            ("aarch64-apple-macosx15.6", "x86_64", False),
            ("aarch64-apple-macosx15.6-simulator", "arm64", False),
        ):
            with self.subTest(triple=triple, process=process):
                result = self.probe("process", triple, process)
                self.assertEqual(result.returncode == 0, accepted, result.stderr)

    def test_arm64e_gnu_label_uses_kernel_release_and_keeps_abi_distinct(self):
        for triple in ("arm64e-apple-macosx27.2", "arm64e-apple-darwin27.2"):
            result = self.probe("gnu-host", triple, "27.3.0")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), "aarch64-apple-darwin27.3.0")
        for triple, kernel in (
            ("aarch64-apple-darwin27.2", "27.3.0"),
            ("arm64e-unknown-darwin27.2", "27.3.0"),
            ("arm64e-apple-ios27.2", "27.3.0"),
            ("arm64e-apple-darwin27.2", "not-darwin"),
        ):
            self.assertNotEqual(self.probe("gnu-host", triple, kernel).returncode, 0)

    def test_arm64e_probe_requires_the_exact_slice_and_execution(self):
        script = (
            "set -euo pipefail\n"
            + source_function("validate_darwin_host_executable") + "\n"
            + 'xcrun() { printf "%s\\n" "$MOCK_ARCHES"; }\n'
            + 'validate_darwin_host_executable "$1" "$2"\n'
        )
        with tempfile.TemporaryDirectory() as tmp:
            probe = Path(tmp) / "host-tool"
            probe.write_text('#!/bin/sh\nexit "$MOCK_RUN_STATUS"\n')
            probe.chmod(0o700)
            for expected, arches, status, accepted in (
                ("arm64e", "arm64e", "0", True),
                ("arm64e", "arm64", "0", False),
                ("arm64e", "arm64 arm64e", "0", False),
                ("arm64e", "arm64e", "1", False),
                ("arm64", "arm64 x86_64", "1", True),
            ):
                with self.subTest(arches=arches, status=status):
                    result = subprocess.run(
                        ["bash", "-c", script, "--", str(probe), expected],
                        env=dict(os.environ, MOCK_ARCHES=arches, MOCK_RUN_STATUS=status),
                        capture_output=True, text=True, timeout=10, check=False,
                    )
                    self.assertEqual(result.returncode == 0, accepted, result.stderr)

    def test_gnu_config_sub_keeps_equivalent_macos_hosts_native(self):
        # The real validator must accept an Apple arm64 -> aarch64
        # canonicalization, but never treat a foreign Darwin vendor as native.
        with tempfile.TemporaryDirectory(prefix="whp-gnu-triplet-") as temp:
            root = Path(temp)
            (root / "config.sub").write_text(
                '#!/bin/sh\n'
                'case "$1" in\n'
                '  arm64-apple-macosx15.6)\n'
                '    printf "aarch64-apple-macosx15.6\\n" ;;\n'
                '  arm64-unknown-darwin24.6)\n'
                '    printf "aarch64-unknown-darwin24.6\\n" ;;\n'
                '  powerpc-elf) printf "powerpc-unknown-elf\\n" ;;\n'
                '  *) printf "%s\\n" "$1" ;;\n'
                'esac\n',
                encoding="utf-8",
            )
            (root / "config.sub").chmod(0o700)
            fake_bin = root / "bin"
            fake_bin.mkdir()
            (fake_bin / "uname").write_text(
                '#!/bin/sh\n'
                'if [ "$1" = -s ]; then printf "Darwin\\n"; exit 0; fi\n'
                'exec /usr/bin/uname "$@"\n',
                encoding="utf-8",
            )
            (fake_bin / "uname").chmod(0o700)
            script = (
                "set -euo pipefail\n"
                + DARWIN_ABI_HELPERS + "\n"
                + source_function("toolchain_build_host_triplets_match") + "\n"
                + source_function("validate_source_triplets") + "\n"
                + 'TOOLCHAIN_TARGET=powerpc-elf\n'
                + 'TOOLCHAIN_BUILD_TRIPLET="$1"\n'
                + 'TOOLCHAIN_HOST_TRIPLET="$1"\n'
                + 'TOOLCHAIN_CONFIGURE_BUILD_TRIPLET="$1"\n'
                + 'TOOLCHAIN_CONFIGURE_HOST_TRIPLET="$1"\n'
                + 'validate_source_triplets "$2" regression\n'
            )
            for value, accepted in (
                ("arm64-apple-macosx15.6", True),
                ("arm64-unknown-darwin24.6", False),
            ):
                with self.subTest(triple=value):
                    env = dict(os.environ)
                    env["PATH"] = str(fake_bin) + os.pathsep + env.get(
                        "PATH", "/usr/bin:/bin",
                    )
                    result = subprocess.run(
                        ["/bin/bash", "-c", script, "--", value, str(root)],
                        env=env, capture_output=True, text=True,
                        timeout=10, check=False,
                    )
                    self.assertEqual(
                        result.returncode == 0, accepted,
                        (result.stdout, result.stderr),
                    )

    def test_gnu_config_sub_inserts_only_the_missing_native_linux_vendor(self):
        script = (
            "set -euo pipefail\n"
            + source_function("validate_source_triplets") + "\n"
            + 'uname() { printf "%s\\n" Linux; }\n'
            + 'TOOLCHAIN_TARGET="$1"\n'
            + 'TOOLCHAIN_BUILD_TRIPLET="$2"\n'
            + 'TOOLCHAIN_HOST_TRIPLET="$3"\n'
            + 'TOOLCHAIN_CONFIGURE_BUILD_TRIPLET="$2"\n'
            + 'TOOLCHAIN_CONFIGURE_HOST_TRIPLET="$3"\n'
            + 'validate_source_triplets "$4" regression\n'
        )
        with tempfile.TemporaryDirectory(prefix="whp-gnu-linux-triplet-") as temp:
            config_sub = Path(temp) / "config.sub"
            config_sub.write_text(
                '#!/bin/sh\n'
                'case "$1" in\n'
                '  x86_64-linux-gnu) echo x86_64-pc-linux-gnu ;;\n'
                '  aarch64-linux-gnu) echo aarch64-unknown-linux-gnu ;;\n'
                '  arm-linux-gnueabihf) echo arm-unknown-linux-gnueabi ;;\n'
                '  i686-linux-gnu) echo i586-pc-linux-gnu ;;\n'
                '  x86_64-custom-linux-gnu) echo x86_64-pc-linux-gnu ;;\n'
                '  *) printf "%s\\n" "$1" ;;\n'
                'esac\n',
                encoding="utf-8",
            )
            config_sub.chmod(0o700)
            for build, host, target, accepted in (
                ("x86_64-linux-gnu", "x86_64-linux-gnu", "powerpc-none-elf", True),
                ("aarch64-linux-gnu", "aarch64-linux-gnu", "i386-none-elf", True),
                ("x86_64-pc-linux-gnu", "x86_64-pc-linux-gnu",
                 "powerpcle-none-elf", True),
                ("arm-linux-gnueabihf", "arm-linux-gnueabihf",
                 "powerpc-none-elf", False),
                ("i686-linux-gnu", "i686-linux-gnu", "i386-none-elf", False),
                ("x86_64-custom-linux-gnu", "x86_64-custom-linux-gnu",
                 "powerpc-none-elf", False),
                ("x86_64-linux-gnu", "aarch64-linux-gnu", "powerpc-none-elf", False),
            ):
                with self.subTest(build=build, host=host, target=target):
                    result = subprocess.run(
                        ["/bin/bash", "-c", script, "--", target, build, host, temp],
                        capture_output=True, text=True, timeout=10, check=False,
                    )
                    self.assertEqual(result.returncode == 0, accepted,
                                     (result.stdout, result.stderr))
                    if accepted:
                        self.assertIn(f"target: {target} (canonical {target})",
                                      result.stdout)

    def test_host_compilers_do_not_inherit_cross_artifact_compilers(self):
        assignments = [
            line for line in SOURCE.splitlines()
            if line.startswith(("TOOLCHAIN_HOST_CC=", "TOOLCHAIN_HOST_CXX="))
        ]
        self.assertEqual(len(assignments), 2)
        selection = (
            "set -euo pipefail\n" + "\n".join(assignments)
            + '\nprintf "%s|%s\\n" "$TOOLCHAIN_HOST_CC" "$TOOLCHAIN_HOST_CXX"\n'
        )
        cases = (
            ({}, "cc|c++"),
            (
                {"CC_FOR_BUILD": "/build/native-cc",
                 "CXX_FOR_BUILD": "/build/native-cxx"},
                "/build/native-cc|/build/native-cxx",
            ),
            (
                {"CC_FOR_BUILD": "/build/native-cc",
                 "CXX_FOR_BUILD": "/build/native-cxx",
                 "TOOLCHAIN_HOST_CC": "/explicit/toolchain-cc",
                 "TOOLCHAIN_HOST_CXX": "/explicit/toolchain-cxx"},
                "/explicit/toolchain-cc|/explicit/toolchain-cxx",
            ),
        )
        for overrides, expected in cases:
            with self.subTest(overrides=overrides):
                env = os.environ.copy()
                for key in (
                    "CC", "CXX", "CC_FOR_BUILD", "CXX_FOR_BUILD",
                    "TOOLCHAIN_HOST_CC", "TOOLCHAIN_HOST_CXX",
                ):
                    env.pop(key, None)
                env.update({
                    "CC": "powerpc-elf-gcc",
                    "CXX": "powerpc-elf-g++",
                    **overrides,
                })
                result = subprocess.run(
                    ["/bin/bash", "-c", selection],
                    env=env, capture_output=True, text=True,
                    timeout=10, check=False,
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.strip(), expected)

    def test_guard_preserves_configure_triplets_and_target(self):
        self.assertIn(
            'source "$SOURCE_DIR/scripts/whp-build/macos-target-abi.bash"',
            SOURCE,
        )
        self.assertIn(
            '"$TOOLCHAIN_BUILD_TRIPLET" "$TOOLCHAIN_HOST_TRIPLET" "$(uname -s)"',
            SOURCE,
        )
        self.assertIn(
            '"$TOOLCHAIN_BUILD_TRIPLET" "$(uname -m)"', SOURCE,
        )
        self.assertIn("BUILD_TRIPLET=$TOOLCHAIN_BUILD_TRIPLET", SOURCE)
        self.assertIn("HOST_TRIPLET=$TOOLCHAIN_HOST_TRIPLET", SOURCE)
        self.assertIn("GNU_CONFIGURE_BUILD_TRIPLET=$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET", SOURCE)
        self.assertIn("GNU_CONFIGURE_HOST_TRIPLET=$TOOLCHAIN_CONFIGURE_HOST_TRIPLET", SOURCE)
        self.assertIn("TOOLCHAIN_CONFIGURE_HOST_TRIPLET=", SOURCE)
        self.assertIn(
            'TOOLCHAIN_CONFIGURE_HOST_TRIPLET="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"',
            SOURCE,
        )
        self.assertEqual(
            SOURCE.count('--build="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"'), 2,
        )
        self.assertEqual(
            SOURCE.count('--host="$TOOLCHAIN_CONFIGURE_HOST_TRIPLET"'), 2,
        )
        self.assertIn("BOOTSTRAP_SCHEMA=20", SOURCE)
        self.assertIn("TOOLCHAIN_TARGET=", SOURCE)
        self.assertIn("powerpc-elf", SOURCE)


class BootstrapSDKPaths(unittest.TestCase):
    def test_relative_launch_ignores_cdpath(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            (root / "scripts").mkdir()
            (root / "shadow" / "scripts").mkdir(parents=True)
            checkout = root / "checkout"
            checkout.symlink_to(root, target_is_directory=True)
            for name, stop in (
                ("bootstrap-powerpc-toolchain.bash", "\nclear_inherited_libtool_environment()"),
                ("bootstrap-native-clang.bash", '\nsource "$SOURCE_DIR/scripts'),
            ):
                with self.subTest(script=name):
                    original = (ROOT / "scripts" / name).read_text(encoding="utf-8")
                    prefix = original[:original.index(stop)]
                    entry = root / "scripts" / name
                    entry.write_text(prefix + '\nprintf "%s\\n%s\\n" "$SCRIPT_DIR" "$SOURCE_DIR" >&2\n',
                                     encoding="utf-8")
                    result = subprocess.run(
                        ["/bin/bash", f"scripts/{name}"], cwd=checkout,
                        env=dict(os.environ, CDPATH=str(root / "shadow")),
                        text=True, capture_output=True, timeout=10,
                    )
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stderr.splitlines(), [str(root / "scripts"), str(root)])

    def test_sdk_cache_tracks_json_and_plist_independently(self):
        start = SOURCE.index("\nsdk_settings_identity=")
        end = SOURCE.index("\nmarker=", start)
        script = "set -euo pipefail\n" + SOURCE[start:end] + '\nprintf "%s\\n" "$sdk_settings_identity"\n'
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "SDK with spaces"
            sdk.mkdir()
            json = sdk / "SDKSettings.json"
            plist = sdk / "SDKSettings.plist"
            json.write_text('{"Version":"13.3"}\n', encoding="utf-8")
            plist.write_text("<plist><string>13.0</string></plist>\n", encoding="utf-8")

            def identity():
                return subprocess.check_output(
                    ["/bin/bash", "-c", script], text=True, timeout=10,
                    env=dict(os.environ, SDKROOT=str(sdk)),
                )

            first = identity()
            self.assertEqual(first, identity())
            plist.write_text("<plist><string>13.1</string></plist>\n", encoding="utf-8")
            second = identity()
            self.assertNotEqual(first, second)
            json.write_text('{"Version":"13.4"}\n', encoding="utf-8")
            third = identity()
            self.assertNotEqual(second, third)
            json.unlink()
            fallback = identity()
            self.assertNotEqual(third, fallback)
            plist.write_text("<plist><string>13.2</string></plist>\n", encoding="utf-8")
            self.assertNotEqual(fallback, identity())


class SourceCacheIdentity(unittest.TestCase):
    def test_binutils_configure_incremental(self):
        if not shutil.which("make") or not shutil.which("cc"):
            self.skipTest("Make and a host C compiler are required")
        script = (
            "set -euo pipefail\n"
            + source_function("configure_gnu_incremental")
            + '\nconfigure_gnu_incremental Binutils .whp-binutils-config "$@"\n'
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "source"
            source.mkdir()
            build = root / "build"
            count = root / "count"
            (source / "source.c").write_text("int fixture(void) {return 1;}\n")
            configure = source / "configure"
            configure.write_text(
                '#!/bin/sh\nset -eu\n'
                'echo configure >> "$1"\n'
                'printf "configured\\n" > config.status\n'
                'printf "all: fixture.o\\nfixture.o: %s/source.c\\n\\tcc -c \\$< -o \\$@\\n" '
                '"$(dirname "$0")" > Makefile\n'
            )
            configure.chmod(0o755)

            def invoke(identity, force="0", program=configure):
                return subprocess.run(
                    ["/bin/bash", "-c", script, "--", str(build),
                     identity, force, str(program), str(count)],
                    capture_output=True, text=True, timeout=10,
                )

            def compile_object():
                subprocess.run(["make", "-C", str(build)], check=True)
                return (build / "fixture.o").stat().st_mtime_ns

            self.assertEqual(invoke("A").returncode, 0)
            original = compile_object()
            self.assertEqual(invoke("A").returncode, 0)
            self.assertEqual(original, compile_object())
            self.assertEqual(count.read_text().count("configure"), 1)
            self.assertEqual(invoke("B").returncode, 0)
            self.assertFalse((build / "fixture.o").exists())
            compile_object()
            self.assertEqual(invoke("B", "1").returncode, 0)
            self.assertFalse((build / "fixture.o").exists())
            compile_object()
            (build / "config.status").unlink()
            self.assertEqual(invoke("B").returncode, 0)
            self.assertNotEqual(invoke("C", program="/bin/false").returncode, 0)
            self.assertFalse((build / ".whp-binutils-config").exists())
            self.assertEqual(invoke("C").returncode, 0)
            self.assertEqual(count.read_text().count("configure"), 5)

    def test_firmware_gcc_omits_header_fixer_coverage_and_plugins(self):
        start = SOURCE.index("gcc_configure_args=(\n")
        end = SOURCE.index("\n)\n", start)
        options = SOURCE[start:end].splitlines()
        self.assertIn("    --enable-languages=c", options)
        self.assertIn("    --without-headers", options)
        self.assertIn("    --disable-fixincludes", options)
        self.assertIn("    --disable-gcov", options)
        self.assertIn("    --disable-plugin", options)
        self.assertIn("GCC_FIRMWARE_PROFILE=c-only-no-fixincludes-no-gcov-no-plugins", SOURCE)
        self.assertIn("sed '/^GCC_/d'", SOURCE)

    def test_gcc_retry_keeps_objects_only_with_matching_inputs(self):
        if not all(shutil.which(tool) for tool in ("make", "cc", "cksum")):
            self.skipTest("Make, a host C compiler, and cksum are required")
        start = SOURCE.index('\nbinutils_config_identity="$(\n')
        end = SOURCE.index("\nconfigure_gnu_incremental Binutils", start)
        binutils_identity = SOURCE[start:end]
        script = (
            "set -euo pipefail\n"
            + source_function("clear_inherited_libtool_environment") + "\n"
            + source_function("clear_inherited_terminal_environment") + "\n"
            + source_function("configure_gnu_incremental") + "\n"
            + source_function("gcc_incremental_identity") + "\n"
            + r'''
root="$1"
gcc_build="$root/build"
gcc_src="$root/src"
TOOLCHAIN_DIR="$root/prefix"
TOOLCHAIN_TARGET=powerpc-none-elf
staged_toolchain="$root/install-root"
binutils_tools=(as)
hash_cmd=(cksum)
expected_marker="$2"
binutils_build="$root/binutils-build"
binutils_src="$gcc_src"
binutils_configure_args=("$binutils_src/configure")
MAKE_CMD=make
gcc_configure_args=("$gcc_src/configure" "$root/count" "$3")
gcc_make_args=(MAKEINFO=true)
common_host_env=(CC=cc)
target_tool_env=("PATH=$staged_toolchain/bin:$PATH")
clear_inherited_libtool_environment
clear_inherited_terminal_environment
''' + binutils_identity + r'''
identity="$(gcc_incremental_identity)"
configure_gnu_incremental GCC .whp-gcc-config "$gcc_build" "$identity" "$4" \
    env "${common_host_env[@]}" "${target_tool_env[@]}" "${gcc_configure_args[@]}"
make -s -C "$gcc_build" "FAIL=$5"
'''
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "src"
            source.mkdir()
            (source / "config.sub").write_text("fixture\n")
            (source / "source.c").write_text("int fixture(void) { return 1; }\n")
            cfg = source / "configure"
            cfg.write_text(
                '#!/bin/sh\nset -eu\n'
                'echo configure >> "$1"\n'
                'test "$2" != broken || exit 6\n'
                'printf "configured\\n" > config.status\n'
                'printf "all: fixture.o\\n\\t@test x\\$(FAIL) != x1\\n'
                'fixture.o: %s/source.c\\n\\tcc -c \\$< -o \\$@\\n" '
                '"$(dirname "$0")" > Makefile\n'
            )
            cfg.chmod(0o755)
            obj = root / "build" / "fixture.o"
            stamp = obj.with_name(".whp-gcc-config")
            tool_dir = root / "install-root" / "bin"
            tool_dir.mkdir(parents=True)
            assembler = tool_dir / "powerpc-none-elf-as"
            assembler.write_text("assembler one\n")
            site = root / "site"
            site.write_text("# configure site one\n")
            env = dict(os.environ, CONFIG_SITE=str(site), MAKELEVEL="1",
                       TERM_SESSION_ID="first", TERM_PROGRAM="Terminal",
                       TERM_PROGRAM_VERSION="1", ITERM_SESSION_ID="first",
                       ITERM_PROFILE="first", WINDOWID="1")

            def invoke(source_pin="gcc-a", flags="default", force="0", fail="0"):
                return subprocess.run(
                    ["bash", "-c", script, "--", tmp, source_pin, flags, force, fail],
                    env=env, capture_output=True, text=True, timeout=15,
                )

            result = invoke(fail="1")
            self.assertNotEqual(result.returncode, 0)
            self.assertTrue(stamp.is_file(), result.stderr)
            original = obj.stat().st_mtime_ns
            assembler.unlink()
            assembler.write_text("assembler one\n")
            env.update(MAKELEVEL="2", TERM_SESSION_ID="second",
                       TERM_PROGRAM="iTerm.app", TERM_PROGRAM_VERSION="2",
                       ITERM_SESSION_ID="second", ITERM_PROFILE="second",
                       WINDOWID="2")
            result = invoke()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("GCC configuration unchanged", result.stdout)
            self.assertEqual(obj.stat().st_mtime_ns, original)
            self.assertEqual((root / "count").read_text().count("configure"), 1)

            for change, kwargs in (
                (lambda: env.update(SOURCE_DATE_EPOCH="12345"), {}),
                (lambda: assembler.write_text("assembler two\n"), {}),
                (lambda: site.write_text("# configure site two\n"), {}),
                (lambda: None, {"source_pin": "gcc-b"}),
                (lambda: None, {"source_pin": "gcc-b", "flags": "new"}),
                (lambda: None, {"source_pin": "gcc-b", "flags": "new", "force": "1"}),
            ):
                change()
                result = invoke(**kwargs)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertNotIn("configuration unchanged", result.stdout)

            self.assertNotEqual(invoke(flags="broken").returncode, 0)
            self.assertFalse(stamp.exists())
            self.assertFalse(obj.exists())
            result = invoke()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(obj.is_file())
            self.assertEqual((root / "count").read_text().count("configure"), 9)

    def test_gcc_reconfigure_retains_only_compatible_host_math(self):
        if not all(shutil.which(tool) for tool in ("cksum", "find")):
            self.skipTest("cksum and find are required")
        script = (
            "set -euo pipefail\n"
            + source_function("configure_gnu_incremental") + "\n"
            + source_function("gcc_host_math_cache_matches") + "\n"
            + source_function("gcc_clean_except_host_math") + "\n"
            + source_function("gcc_host_math_build_identity") + "\n"
            + r'''
source "$1"
root="$2"
gcc_build="$root/build"
gcc_src="$root/src"
TOOLCHAIN_DIR="$root/prefix"
gcc_math_kind=fork
gcc_math_identity=math-sources-v1
# Model the production marker, including a changing GCC source pin.
# The host math identity deliberately excludes that pin, not the host ABI.
expected_marker="$(printf 'HOST_ABI=fixture-host\nGCC_SOURCE_PIN=%s\nBINUTILS_SOURCE_PIN=fixture-binutils\n' "$3")"
binutils_config_identity=host-tools-v1
MAKE_CMD=make
hash_cmd=(cksum)
gcc_configure_args=("$gcc_src/configure")
common_host_env=("CFLAGS=$4")
target_tool_env=("PATH=$PATH")
gcc_host_math_identity="$(gcc_host_math_build_identity)"
configure_gnu_incremental GCC .whp-gcc-config "$gcc_build" \
    "$3:$gcc_host_math_identity" "$5" "$gcc_src/configure"
'''
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, build = root / "src", root / "build"
            source.mkdir()
            (source / "config.sub").write_text("canonicalizer\n")
            (source / "Makefile.in").write_text("parent makefile\n")
            cfg = source / "configure"
            cfg.write_text(
                '#!/bin/sh\nset -eu\n'
                'if [ "${1-}" != --no-recursion ]; then\n'
                '  rm -f gmp/Makefile mpfr/Makefile mpc/Makefile\n'
                'fi\n'
                'printf "HOST_SUBDIR = .\\n" > Makefile\n'
                'printf "configured\\n" > config.status\n'
            )
            cfg.chmod(0o755)
            for library in ("gmp", "mpfr", "mpc"):
                leaf = source / library
                leaf.mkdir()
                (leaf / "configure").write_text("#!/bin/sh\nexit 0\n")
                (leaf / "configure").chmod(0o755)

            def configure(pin, flags="-O2", force="0"):
                env = os.environ.copy()
                env.pop("CONFIG_SITE", None)
                result = subprocess.run(
                    ["bash", "-c", script, "--",
                     str(ROOT / "scripts/whp-build/gcc-host-math.bash"),
                     tmp, pin, flags, force],
                    capture_output=True, text=True, timeout=15, env=env,
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                return result.stdout

            def populate():
                for library in ("gmp", "mpfr", "mpc"):
                    leaf = build / library
                    leaf.mkdir(exist_ok=True)
                    (leaf / "Makefile").write_text("configured\n")
                    (leaf / "config.status").write_text("configured\n")
                    (leaf / "built.o").write_text(library)
                (build / "gcc").mkdir(exist_ok=True)
                (build / "gcc" / "driver.o").write_text("old GCC")

            configure("gcc-a")
            populate()
            old = (build / "mpfr" / "built.o").stat().st_mtime_ns
            self.assertIn("retaining host math:", configure("gcc-b"))
            self.assertEqual((build / "mpfr" / "built.o").stat().st_mtime_ns, old)
            self.assertFalse((build / "gcc" / "driver.o").exists())
            self.assertTrue((build / "mpc" / "built.o").exists())
            self.assertTrue((build / "mpfr" / "Makefile").exists())

            (build / "mpfr" / "config.status").unlink()
            configure("gcc-c")
            self.assertTrue((build / "gmp" / "built.o").exists())
            self.assertFalse((build / "mpfr").exists())
            self.assertFalse((build / "mpc").exists())

            populate()
            (source / "mpfr" / "src.c").write_text("new MPFR source\n")
            self.assertNotIn("retaining host math:", configure("gcc-c"))
            self.assertFalse((build / "mpfr").exists())

            populate()
            self.assertNotIn("retaining host math:", configure("gcc-c", flags="-O0"))
            self.assertFalse((build / "mpfr").exists())

            populate()
            self.assertNotIn("retaining host math:", configure("gcc-c", flags="-O0", force="1"))
            self.assertFalse((build / "mpfr").exists())

    def test_compiler_identity(self):
        script = (
            "set -euo pipefail\n" + source_function("set_command") + "\n"
            + source_function("compiler_cache_identity")
            + '\ncompiler_cache_identity cc\n'
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bins = [root / "one", root / "two"]
            for directory in bins:
                directory.mkdir()

            def write_compiler(directory, version):
                path = directory / "cc"
                path.write_text(
                    '#!/bin/sh\ncase "$1" in\n'
                    f' --version) echo compiler-{version};;\n'
                    ' -dumpmachine) echo x86_64-test-linux;;\n'
                    ' *) exit 1;;\nesac\n'
                )
                path.chmod(0o755)

            def probe(directory):
                env = dict(os.environ, PATH=str(directory) + os.pathsep + os.defpath)
                return subprocess.run(["/bin/bash", "-c", script], env=env,
                                      capture_output=True, text=True, check=False)

            write_compiler(bins[0], 1)
            write_compiler(bins[1], 1)
            first = probe(bins[0])
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(first.stdout, probe(bins[0]).stdout)
            self.assertNotEqual(first.stdout, probe(bins[1]).stdout)
            write_compiler(bins[0], 2)
            self.assertNotEqual(first.stdout, probe(bins[0]).stdout)
            (bins[0] / "cc").write_text("#!/bin/sh\nexit 1\n")
            self.assertNotEqual(probe(bins[0]).returncode, 0)

    def test_archive_stamp(self):
        import tarfile

        script = (
            "set -euo pipefail\n" + source_function("extract_archive")
            + '\nTOOLCHAIN_WORK_DIR="$1"\nextract_archive "$2" "$1/src" "$3"\n'
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            work = root / "work"
            source = root / "input" / "src"
            source.mkdir(parents=True)
            work.mkdir()
            for name in ("one", "two"):
                (source / "data").write_text(name)
                with tarfile.open(root / (name + ".tar"), "w") as archive:
                    archive.add(source, arcname="src")

            def extract(name):
                return subprocess.run(
                    ["/bin/bash", "-c", script, "--", str(work),
                     str(root / (name + ".tar")), "digest-" + name],
                    capture_output=True, text=True, check=False,
                )

            dest = work / "src"
            dest.mkdir()
            (dest / ".whp-extracted").touch()
            (dest / "data").write_text("stale")
            self.assertEqual(extract("one").returncode, 0)
            self.assertEqual((dest / "data").read_text(), "one")
            (dest / "reuse").touch()
            self.assertEqual(extract("one").returncode, 0)
            self.assertTrue((dest / "reuse").exists())
            self.assertEqual(extract("two").returncode, 0)
            self.assertEqual((dest / "data").read_text(), "two")
            self.assertFalse((dest / "reuse").exists())
            self.assertNotEqual(extract("missing").returncode, 0)
            self.assertFalse((dest / ".whp-extracted").exists())


class FirmwareToolchainReuse(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="whp-firmware-reuse-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.scratch = self.root / "scratch"
        self.scratch.mkdir()
        self.prefix = self.root / "toolchain with spaces"
        self.target = "i386-none-elf"
        self.bin = self.prefix / "bin"
        self.bin.mkdir(parents=True)
        self.target_bin = self.prefix / self.target / "bin"
        self.target_bin.mkdir(parents=True)
        self.sysroot = self.prefix / self.target / "sys-root"
        self.sysroot.mkdir()
        self.tools = "as ar ld nm objcopy objdump readelf strip ranlib".split()
        for tool in self.tools + ["cpp"]:
            path = self.tool(tool, "exit 0")
            if tool in self.tools:
                (self.target_bin / tool).symlink_to(path)
        self.tool("readelf", 'cat "$2"')
        self.marker = self.prefix / ".marker"
        self.marker.write_text("test-firmware-marker")
        self.set_compiler()

    def tool(self, name, commands):
        path = self.bin / f"{self.target}-{name}"
        if not path.exists():
            path.touch(mode=0o755)
        path.write_text(f"#!/bin/sh\nset -eu\n{commands}\n")
        return path

    def set_compiler(self, compile_body=None, sysroot='$WHP_TEST_SYSROOT'):
        if compile_body is None:
            compile_body = """while [ "$#" -gt 1 ] && [ "$1" != -o ]; do shift; done
[ "$1" = -o ]
printf '%s\\n' 'Class: ELF32' 'Machine: Intel 80386' 'Data: little endian' > "$2"
"""
        self.tool("gcc", f"""case "${{1:-}}" in
-dumpmachine) printf '%s\\n' {self.target}; exit 0 ;;
-print-sysroot) printf '%s\\n' "{sysroot}"; exit 0 ;;
esac
{compile_body}""")

    def check_cache(self, expected):
        helpers = (
            "binutils_is_usable", "toolchain_is_usable", "validate_target_elf",
            "validate_firmware_compiler_output", "validate_cached_toolchain",
        )
        # Use the real gate, with a sentinel in place of the downstream build.
        start = SOURCE.index(
            'if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 ]] &&\n   [[ -f "$marker" ]]'
        )
        end = SOURCE.index("\nfi\n", start) + 4
        script = (
            "set -euo pipefail\n"
            + "\n".join(source_function(name) for name in helpers)
            + '\nTOOLCHAIN_DIR=$1; TOOLCHAIN_TARGET=$2; marker=$3\n'
              'expected_marker=test-firmware-marker; TOOLCHAIN_FORCE_REBUILD=0\n'
              'toolchain_darwin_arch=; target_label=GNU; target_family=x86\n'
              'target_machine="Intel 80386"; target_endian=little\n'
              'target_byte_order=__ORDER_LITTLE_ENDIAN__\n'
              'binutils_tools=(as ar ld nm objcopy objdump readelf strip ranlib)\n'
              'firmware_tools=(gcc cpp "${binutils_tools[@]}")\n'
            + SOURCE[start:end]
            + '\nprintf "refresh\\n"\n'
        )
        result = subprocess.run(
            ["/bin/bash", "-c", script, "--", str(self.prefix), self.target,
             str(self.marker)],
            env={"PATH": os.defpath, "TMPDIR": str(self.scratch),
                 "WHP_TEST_SYSROOT": str(self.sysroot)},
            capture_output=True, text=True, timeout=10, check=True,
        )
        self.assertFalse(list(self.scratch.iterdir()))
        if expected == "reuse":
            self.assertIn("toolchain is current", result.stdout)
            self.assertEqual(result.stderr, "")
        else:
            self.assertEqual(result.stdout, "refresh\n")
            self.assertIn("cached toolchain failed validation", result.stderr)

    def test_matching_installation_does_not_rebuild(self):
        self.check_cache("reuse")

    def test_marker_cannot_hide_a_missing_frontend(self):
        self.set_compiler(compile_body="exit 1")
        self.check_cache("refresh")

    def test_marker_cannot_hide_a_missing_or_foreign_linker(self):
        (self.target_bin / "ld").unlink()
        self.check_cache("refresh")
        (self.target_bin / "ld").symlink_to(self.bin / f"{self.target}-as")
        self.check_cache("refresh")

    def test_marker_cannot_hide_wrong_sysroot_or_missing_directory(self):
        self.set_compiler(sysroot="/foreign/sys-root")
        self.check_cache("refresh")
        self.set_compiler()
        self.sysroot.rmdir()
        self.check_cache("refresh")

    def test_marker_cannot_hide_an_incorrect_object_format(self):
        self.tool("readelf", "printf '%s\\n' 'Class: ELF64' 'Machine: X86-64'")
        self.check_cache("refresh")


if __name__ == "__main__":
    unittest.main()
