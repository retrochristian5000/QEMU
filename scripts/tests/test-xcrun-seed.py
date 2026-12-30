#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Hermetic xcrun admission and dispatch tests on Linux or macOS."""
import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/xcrun.sh"


class XcrunSeedTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.app = self.root / "Xcode Test.app"
        self.dev = self.app / "Contents/Developer"
        self.sdk = self.dev / "SDKs/MacOSX27.3.sdk"
        self.clang = self.dev / "usr/bin/clang"
        self.make_sdk(self.sdk)
        self.clang.parent.mkdir(parents=True)
        self.executable(self.clang, "#!/bin/sh\nexit 0\n")
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.executable(self.bin / "uname",
                        '#!/bin/sh\nprintf "%s\\n" "$TEST_KERNEL"\n')
        self.dispatcher = self.bin / "xcrun"
        self.executable(self.dispatcher, """#!/bin/sh
case "$1" in
    --whp-xcrun-adapter-probe) exit 1 ;;
    --no-cache)
        printf '%s\\n' "$*" >> "$TEST_LOG"
        [ "$DEVELOPER_DIR" = "$TEST_DEVELOPER" ] || exit 2
        [ "$2" = --sdk ] || exit 2
        case "$4" in
            --show-sdk-path) printf '%s\\n' "$TEST_SDK" ;;
            --find) [ "$5" = clang ] || exit 2; printf '%s\\n' "$TEST_CLANG" ;;
            *) exit 2 ;;
        esac ;;
    --sdk)
        case "$3" in
            --show-sdk-version) printf '%s\\n' "${TEST_SDK_VERSION:-27.3 beta 2}" ;;
            --show-sdk-build-version) printf '%s\\n' "${TEST_SDK_BUILD:-28C123b}" ;;
            *) printf '%s\\n' "$@"; exit 37 ;;
        esac ;;
    *) printf '%s\\n' "$@"; exit 37 ;;
esac
""")
        self.log = self.root / "calls"
        self.env = os.environ.copy()
        self.env.pop("SDKROOT", None)
        self.env.update({
            "PATH": str(self.bin) + os.pathsep + os.defpath,
            "WHP_XCRUN_SEED": str(self.dispatcher),
            "DEVELOPER_DIR": str(self.app),
            "TEST_DEVELOPER": str(self.dev),
            "TEST_SDK": str(self.sdk),
            "TEST_CLANG": str(self.clang),
            "TEST_KERNEL": "Darwin",
            "TEST_LOG": str(self.log),
        })

    def executable(self, path, content):
        path.write_text(content, encoding="utf-8")
        path.chmod(0o755)

    def make_sdk(self, sdk):
        for header in ("stdio.h", "stdlib.h", "unistd.h",
                       "sys/types.h", "TargetConditionals.h"):
            path = sdk / "usr/include" / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()

    def run_seed(self, *args, **overrides):
        return subprocess.run(
            ["/bin/sh", str(SEED), *args], env=dict(self.env, **overrides),
            text=True, capture_output=True, timeout=15,
        )

    def test_admission_uses_normalized_root_and_same_sdk(self):
        result = self.run_seed("--print-seed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.dispatcher))
        self.assertEqual(self.log.read_text().splitlines(), [
            "--no-cache --sdk macosx --show-sdk-path",
            f"--no-cache --sdk {self.sdk} --find clang",
        ])

    def test_explicit_sdk_must_be_honored(self):
        older = self.dev / "SDKs/MacOSX27.2.sdk"
        self.make_sdk(older)
        result = self.run_seed("--check", SDKROOT=str(older))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("did not honor selected SDK", result.stderr)
        result = self.run_seed("--check", SDKROOT=str(older), TEST_SDK=str(older))
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_foreign_sdk_and_incomplete_sdk(self):
        foreign = self.root / "CLT/SDKs/MacOSX.sdk"
        self.make_sdk(foreign)
        self.assertNotEqual(self.run_seed("--check", TEST_SDK=str(foreign)).returncode, 0)
        (self.sdk / "usr/include/stdio.h").unlink()
        result = self.run_seed("--check")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing system header stdio.h", result.stderr)

    def test_foreign_clang_and_symlink_escape(self):
        foreign = self.root / "clang"
        self.executable(foreign, "#!/bin/sh\nexit 0\n")
        self.assertNotEqual(self.run_seed("--check", TEST_CLANG=str(foreign)).returncode, 0)
        self.clang.unlink()
        self.clang.symlink_to(foreign)
        self.assertNotEqual(self.run_seed("--check").returncode, 0)

    def test_foreign_platform_and_missing_root(self):
        foreign = self.dev / "Platforms/iPhoneOS.platform/Developer/SDKs/MacOSX.sdk"
        self.make_sdk(foreign)
        self.assertNotEqual(self.run_seed("--check", TEST_SDK=str(foreign)).returncode, 0)
        result = self.run_seed("--check", DEVELOPER_DIR=str(self.root / "missing.app"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("selected Apple developer directory does not exist", result.stderr)

    def test_dispatch_preserves_arguments_and_exit_status(self):
        result = self.run_seed("--sdk", "iphoneos", "clang", "file name.c")
        self.assertEqual(result.returncode, 37, result.stderr)
        self.assertEqual(result.stdout.splitlines(), ["--sdk", "iphoneos", "clang", "file name.c"])
        self.assertFalse(self.log.exists())

    def test_shared_compiler_sdk_identity(self):
        helper = ROOT / "scripts/whp-build/compiler-seed-common.sh"
        env = dict(self.env, SDKROOT=str(self.sdk),
                   WHP_PINNED_MACOS_SDKROOT=str(self.sdk),
                   WHP_PINNED_MACOS_DEVELOPER_DIR=str(self.dev),
                   WHP_PINNED_MACOS_SDK_VERSION="27.3",
                   WHP_PINNED_MACOS_SDK_VERSION_RAW="27.3 beta 2",
                   WHP_PINNED_MACOS_SDK_BUILD_VERSION="28C123b")
        command = ["/bin/sh", "-c",
                   'seed_root=$1; . "$2"; whp_native_sdkroot',
                   "sh", str(ROOT), str(helper)]
        good = subprocess.run(command, env=env, text=True, capture_output=True,
                              timeout=15)
        self.assertEqual(good.returncode, 0, good.stderr)
        self.assertEqual(good.stdout.strip(), str(self.sdk))
        for change in ({"TEST_SDK_VERSION": "27.3 rc 1"},
                       {"TEST_SDK_BUILD": "28C124c"}):
            bad = subprocess.run(command, env=dict(env, **change),
                                 text=True, capture_output=True, timeout=15)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("SDK identity changed", bad.stderr)

    def test_native_bash_and_jack_use_pinned_sdk(self):
        # Exercise real shared shell validation through both Python consumers.
        env = dict(self.env, SDKROOT=str(self.sdk),
                   WHP_MACOS_ARCH="arm64e", MACOSX_DEPLOYMENT_TARGET="27.2",
                   WHP_PINNED_MACOS_SDKROOT=str(self.sdk),
                   WHP_PINNED_MACOS_DEVELOPER_DIR=str(self.dev),
                   WHP_PINNED_MACOS_SDK_VERSION="27.3",
                   WHP_PINNED_MACOS_SDK_VERSION_RAW="27.3 beta 2",
                   WHP_PINNED_MACOS_SDK_BUILD_VERSION="28C123b")
        foreign = self.dev / "Platforms/iPhoneOS.platform/Developer/SDKs/MacOSX.sdk"
        self.make_sdk(foreign)
        for name in ("bash", "jack"):
            spec = importlib.util.spec_from_file_location(
                "whp_test_sdk_" + name, ROOT / "scripts" / ("ensure-" + name + ".py"))
            self.assertIsNotNone(spec)
            self.assertIsNotNone(spec.loader)
            helper = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(helper)
            with self.subTest(tool=name), mock.patch.object(
                    helper.platform, "system", return_value="Darwin"):
                with mock.patch.dict(os.environ, env, clear=True):
                    self.assertEqual(helper.macos_settings(),
                                     (str(self.sdk), "arm64e", "27.2"))
                    os.environ["TEST_SDK_BUILD"] = "28C124c"
                    with self.assertRaisesRegex(RuntimeError, "SDK identity changed"):
                        helper.macos_settings()
                with mock.patch.dict(os.environ, dict(env, SDKROOT=str(foreign)), clear=True):
                    with self.assertRaisesRegex(RuntimeError, "non-macOS Apple platform"):
                        helper.macos_settings()
                header = self.sdk / "usr/include/unistd.h"
                header.unlink()
                try:
                    with mock.patch.dict(os.environ, env, clear=True):
                        with self.assertRaisesRegex(RuntimeError, "missing system header unistd.h"):
                            helper.macos_settings()
                finally:
                    header.touch()
            with mock.patch.object(helper.platform, "system", return_value="Linux"):
                self.assertEqual(helper.macos_settings(), ("", "", ""))

    def test_native_sysroot_arguments_cannot_override_sdk(self):
        helper = ROOT / "scripts/whp-build/compiler-seed-common.sh"
        command = ["/bin/sh", "-c",
                   '. "$1"; shift; whp_native_check_sysroot_args "$@"',
                   "sh", str(helper), str(self.sdk)]
        removed = self.dev / "SDKs/MacOSX26.sdk"
        self.make_sdk(removed)
        alias = self.dev / "SDKs/MacOSX.sdk"
        alias.symlink_to(self.sdk, target_is_directory=True)
        for args in ((), ("-isysroot", str(self.sdk)),
                     ("-isysroot" + str(alias),),
                     ("--sysroot=" + str(alias),),
                     ("--sysroot", str(alias)), ("--", "-isysroot")):
            result = subprocess.run(command + list(args), env=self.env,
                                    text=True, capture_output=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
        for args in (("-isysroot", str(removed)),
                     ("-isysroot" + str(removed),),
                     ("--sysroot=" + str(removed),),
                     ("--sysroot", str(removed)),
                     ("-isysroot", str(self.sdk), "-isysroot", str(removed)),
                     ("-isysroot",), ("--sysroot=",)):
            result = subprocess.run(command + list(args), env=self.env,
                                    text=True, capture_output=True, timeout=15)
            self.assertNotEqual(result.returncode, 0, args)
            self.assertIn("error:", result.stderr)
        removed.rename(self.root / "removed-sdk")
        result = subprocess.run(command + ["-isysroot", str(removed)], env=self.env,
                                text=True, capture_output=True, timeout=15)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("sysroot conflicts", result.stderr)
        for name in ("cc", "cxx", "clang", "g++", "cpp", "clang-cpp"):
            source = (ROOT / "seeds" / (name + ".sh")).read_text()
            self.assertIn("whp_native_check_sysroot_args", source)

    def test_non_darwin_and_self_reference(self):
        result = self.run_seed("--check", TEST_KERNEL="Linux")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("not applicable", result.stdout)
        self.assertNotEqual(self.run_seed("--print-seed", TEST_KERNEL="Linux").returncode, 0)
        self.assertNotEqual(self.run_seed("--check", WHP_XCRUN_SEED=str(SEED)).returncode, 0)


if __name__ == "__main__":
    unittest.main()
