#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the CMake fork seed contract without compiling CMake."""

import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
SOURCE = ROOT / "scripts/ensure-cmake.py"
SEED = ROOT / "seeds/cmake.sh"
spec = importlib.util.spec_from_file_location("whp_cmake_bootstrap", SOURCE)
assert spec is not None and spec.loader is not None
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class CMakeBootstrapTests(unittest.TestCase):
    def test_submodule_and_bootstrap_contract(self):
        gitmodules = (ROOT / ".gitmodules").read_text(encoding="utf-8")
        self.assertIn('[submodule "toolchains/cmake"]', gitmodules)
        self.assertIn('https://github.com/retrochristian5000/CMake.git', gitmodules)
        self.assertIn('branch = master', gitmodules)
        code = SOURCE.read_text(encoding="utf-8")
        self.assertIn("reconcile_submodule(ROOT, SUBMODULE, git=git)", code)
        self.assertIn('"-DCMAKE_USE_OPENSSL=OFF"', code)
        self.assertNotIn('"seeds/cmake.sh"', code)
        self.assertIn('config_shell = select_cmake_config_shell()', code)
        self.assertIn('config_shell = select_cmake_config_shell()\n    key = identity', code)
        self.assertIn('bind_host_config_shell(environment, config_shell)', code)
        self.assertIn('[config_shell, str(source / "bootstrap"),', code)
        subprocess.run(["/bin/sh", "-n", str(SEED)], check=True)

    def test_selected_shell_and_cache_change(self):
        with tempfile.TemporaryDirectory(prefix="whp-cmake-shell-") as tmp:
            shell = Path(tmp) / "selected bash"
            shutil.copy(shutil.which("bash"), shell)
            bad = Path(tmp) / "not-shell"
            bad.write_text("#!/bin/sh\nexit 0\n")
            bad.chmod(0o755)
            with mock.patch.dict(os.environ, {"WHP_BUILD_BASH": str(shell),
                                             "PATH": os.defpath}, clear=True):
                self.assertEqual(module.select_cmake_config_shell(), str(shell))
            for setting in ("WHP_BUILD_BASH", "CONFIG_SHELL"):
                with mock.patch.dict(os.environ, {setting: str(bad), "PATH": os.defpath}, clear=True):
                    with self.assertRaises(RuntimeError):
                        module.select_cmake_config_shell()
            with mock.patch.object(module, "version", return_value="fixture"):
                args = ("a" * 40, "/cc", "/cxx", "/make", "", "")
                first = module.identity(*args, config_shell=str(shell))
                with shell.open("ab") as stream:
                    stream.write(b"changed")
                self.assertNotEqual(first, module.identity(*args, config_shell=str(shell)))

    def test_managed_git_precedes_root_seed(self):
        for env, expected in (
            ({"GIT": "/managed/git", "WHP_GIT_SEED": "/seed/git"}, "/managed/git"),
            ({"WHP_GIT_SEED": "/seed/git"}, "/seed/git"),
            ({}, "git"),
        ):
            with mock.patch.dict(os.environ, env, clear=True), \
                    mock.patch.object(module, "reconcile_submodule",
                                      side_effect=RuntimeError("stop after selection")) as reconcile:
                with self.assertRaisesRegex(RuntimeError, "stop after selection"):
                    module.build(Path("/unused"))
                reconcile.assert_called_once_with(module.ROOT, module.SUBMODULE, git=expected)

    def test_optional_cpack_and_curses_policy(self):
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_CPACK": "0"}):
            lean = module.bootstrap_features()
            self.assertIn("-DCMake_BUILD_CPACK=OFF", lean)
            self.assertIn("-DBUILD_CursesDialog=OFF", lean)
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_CPACK": "1"}):
            full = module.bootstrap_features()
            self.assertIn("-DCMake_BUILD_CPACK=ON", full)
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_CPACK": "bad"}):
            with self.assertRaisesRegex(RuntimeError, "must be 0 or 1"):
                module.bootstrap_features()
        with mock.patch.object(module, "version", return_value="fixture"):
            args = ("a" * 40, "/cc", "/cxx", "/make", "", "")
            self.assertNotEqual(module.identity(*args, lean),
                                module.identity(*args, full))

    def test_optional_debugger_policy_and_cache_identity(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            lean = module.bootstrap_features()
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_DEBUGGER": "1"},
                             clear=True):
            enabled = module.bootstrap_features()
        self.assertIn("-DCMake_BUILD_PROFILE=Minimal", lean)
        self.assertIn("-DCMake_ENABLE_DEBUGGER=OFF", lean)
        self.assertIn("-DCMake_ENABLE_DEBUGGER=ON", enabled)
        self.assertEqual(set(lean) - set(enabled),
                         {"-DCMake_ENABLE_DEBUGGER=OFF"})
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_DEBUGGER": "auto"},
                             clear=True):
            with self.assertRaisesRegex(RuntimeError, "must be 0 or 1"):
                module.bootstrap_features()
        with mock.patch.object(module, "version", return_value="fixture"):
            args = ("a" * 40, "/cc", "/cxx", "/make", "", "")
            self.assertNotEqual(module.identity(*args, lean),
                                module.identity(*args, enabled))

    def test_optional_pch_policy_and_cache_identity(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            baseline = module.bootstrap_features()
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_PCH": "1"},
                             clear=True):
            accelerated = module.bootstrap_features()
        self.assertIn("-DCMake_BUILD_PCH=OFF", baseline)
        self.assertIn("-DCMake_BUILD_PCH=ON", accelerated)
        self.assertEqual(
            set(baseline) - set(accelerated), {"-DCMake_BUILD_PCH=OFF"},
        )
        self.assertEqual(
            set(accelerated) - set(baseline), {"-DCMake_BUILD_PCH=ON"},
        )
        with mock.patch.dict(os.environ, {"WHP_CMAKE_BUILD_PCH": "auto"},
                             clear=True):
            with self.assertRaisesRegex(RuntimeError,
                                        "WHP_CMAKE_BUILD_PCH must be 0 or 1"):
                module.bootstrap_features()
        with mock.patch.object(module, "version", return_value="fixture"):
            args = ("a" * 40, "/cc", "/cxx", "/make", "", "")
            self.assertNotEqual(module.identity(*args, baseline),
                                module.identity(*args, accelerated))

    def test_cross_target_environment_does_not_escape(self):
        with mock.patch.dict(os.environ, {
            "CMAKE_TOOLCHAIN_FILE": "/foreign.cmake",
            "CMAKE_C_COMPILER_TARGET": "powerpc-apple-darwin9",
            "CXXFLAGS": "-target powerpc-apple-darwin9",
            "LDFLAGS": "-Wl,-platform_version,macos,99,99",
            "build_alias": "powerpc-apple-darwin9",
            "CCC_OVERRIDE_OPTIONS": "^--target=powerpc-apple-darwin9",
            "TARGET_TRIPLE": "powerpc-apple-darwin9",
            "CC_FOR_TARGET": "/cross/cc",
            "CMAKE_OSX_ARCHITECTURES": "ppc",
            "ARCHFLAGS": "-arch x86_64",
            "ASFLAGS": "-arch x86_64",
            "ASMFLAGS": "-march=powerpc",
            "CROSS_COMPILE": "powerpc-elf-",
            "IPHONEOS_DEPLOYMENT_TARGET": "14.0",
        }):
            env = module.host_environment(
                "/usr/bin/cc", "/usr/bin/c++", "/usr/bin/make",
                "/macOS/SDK/MacOSX.sdk", "26.0",
            )
        for key in ("CMAKE_TOOLCHAIN_FILE", "CMAKE_C_COMPILER_TARGET",
                    "build_alias", "CCC_OVERRIDE_OPTIONS", "TARGET_TRIPLE",
                    "CC_FOR_TARGET", "CMAKE_OSX_ARCHITECTURES",
                    "ARCHFLAGS", "ASFLAGS", "ASMFLAGS", "CROSS_COMPILE",
                    "IPHONEOS_DEPLOYMENT_TARGET"):
            self.assertNotIn(key, env)
        self.assertEqual(env["CC"], "/usr/bin/cc")
        self.assertEqual(env["CXX"], "/usr/bin/c++")
        self.assertEqual(env["CXXFLAGS"], "")
        self.assertEqual(env["LDFLAGS"], "")
        if sys.platform != "darwin":
            self.assertNotIn("SDKROOT", env)

    def test_nonexecutable_native_seed_uses_posix_shell(self):
        # A Git 100644 seed is readable but cannot be executed directly.
        # CMake's bootstrap must not require a checkout chmod.
        with tempfile.TemporaryDirectory(prefix="whp-cmake-seed-mode-") as td:
            base = Path(td)
            (base / "seeds").mkdir()
            selected = base / "native-make"
            selected.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            selected.chmod(0o700)
            adapter = base / "seeds" / "make.sh"
            adapter.write_text(
                "#!/bin/sh\n"
                'test "$1" = --print-make || exit 2\n'
                f"printf '%s\\n' '{selected}'\n",
                encoding="utf-8",
            )
            adapter.chmod(0o600)
            self.assertFalse(os.access(adapter, os.X_OK))
            with mock.patch.object(module, "ROOT", base):
                self.assertEqual(
                    module.admitted_tool("make.sh", "--print-make"),
                    str(selected),
                )
                with self.assertRaisesRegex(RuntimeError, "missing"):
                    module.admitted_tool("missing.sh", "--print-make")

    def test_explicit_cmake_and_source_mode_are_exclusive(self):
        with tempfile.TemporaryDirectory(prefix="whp-cmake-seed-") as td:
            good = Path(td) / "cmake"
            old = Path(td) / "old-cmake"
            for binary, banner in ((good, "cmake version 4.1.1"),
                                   (old, "cmake version 3.19.9")):
                binary.write_text(
                    '#!/bin/sh\n'
                    'if [ "$1" = --version ]; then\n'
                    f"  printf '%s\\n' '{banner}'\n"
                    "fi\n", encoding="utf-8",
                )
                binary.chmod(0o700)
            def check(mode, executable):
                env = os.environ.copy()
                for name in ("BOOTSTRAP_CMAKE", "WHP_CMAKE_SEED", "CMAKE_CMD", "CMAKE"):
                    env.pop(name, None)
                env.update({"BOOTSTRAP_CMAKE": mode,
                            "WHP_CMAKE_SEED": str(executable)})
                return subprocess.run(
                    ["/bin/sh", str(SEED), "--print-cmake"],
                    env=env, capture_output=True, text=True, check=False,
                )
            selected = check("auto", good)
            self.assertEqual(selected.returncode, 0, selected.stderr)
            self.assertEqual(selected.stdout.strip(), str(good))
            rejected = check("0", old)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn("WHP_CMAKE_SEED", rejected.stderr)
            conflict = check("1", good)
            self.assertNotEqual(conflict.returncode, 0)
            self.assertIn("conflicts with an explicit", conflict.stderr)

    def test_explicit_cmake_under_prefix_with_spaces(self):
        # The native prefix may be inside a checkout or build path with spaces.
        # Its absolute executable is one argument, not a shell command line.
        with tempfile.TemporaryDirectory(prefix="whp-cmake-prefix-") as td:
            bin_dir = Path(td) / "native tools" / "bin"
            bin_dir.mkdir(parents=True)
            cmake = bin_dir / "cmake"
            cmake.write_text(
                "#!/bin/sh\n"
                'if [ "$1" = --version ]; then\n'
                "    printf '%s\\n' 'cmake version 4.5.20261118'\n"
                "    exit 0\n"
                "fi\n"
                "exit 2\n",
                encoding="utf-8",
            )
            cmake.chmod(0o700)
            env = os.environ.copy()
            for name in ("BOOTSTRAP_CMAKE", "WHP_CMAKE_SEED", "CMAKE_CMD",
                         "CMAKE"):
                env.pop(name, None)
            env.update({"BOOTSTRAP_CMAKE": "auto",
                        "WHP_CMAKE_SEED": str(cmake)})
            result = subprocess.run(
                ["/bin/sh", str(SEED), "--print-cmake"],
                env=env, capture_output=True, text=True, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), str(cmake))

            # A multiword command without an executable pathname must remain
            # invalid. Shell tokenization would otherwise mis-select a tool.
            env["WHP_CMAKE_SEED"] = "cmake --version"
            rejected = subprocess.run(
                ["/bin/sh", str(SEED), "--print-cmake"],
                env=env, capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn("WHP_CMAKE_SEED", rejected.stderr)

            # Invalid absolute paths must still fail closed.
            env["WHP_CMAKE_SEED"] = str(bin_dir / "missing cmake")
            missing = subprocess.run(
                ["/bin/sh", str(SEED), "--print-cmake"],
                env=env, capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(missing.returncode, 0)

    def test_actual_cmake_in_space_prefix_configures_project(self):
        installed = shutil.which("cmake")
        if installed is None or not module.usable(Path(installed)):
            self.skipTest("usable host CMake >= 3.20 is required")
        with tempfile.TemporaryDirectory(prefix="whp-cmake-downstream-") as td:
            work = Path(td)
            tool_dir = work / "native tools" / "bin"
            tool_dir.mkdir(parents=True)
            candidate = tool_dir / "cmake"
            candidate.symlink_to(Path(installed).resolve())
            env = os.environ.copy()
            for name in ("BOOTSTRAP_CMAKE", "WHP_CMAKE_SEED", "CMAKE_CMD",
                         "CMAKE"):
                env.pop(name, None)
            env.update({"BOOTSTRAP_CMAKE": "0",
                        "WHP_CMAKE_SEED": str(candidate)})
            selected = subprocess.run(
                ["/bin/sh", str(SEED), "--print-cmake"],
                env=env, capture_output=True, text=True, check=False,
            )
            self.assertEqual(selected.returncode, 0, selected.stderr)
            self.assertEqual(selected.stdout.strip(), str(candidate))

            source = work / "downstream project"
            source.mkdir()
            (source / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.20)\n"
                "project(WHP_CMake_Downstream LANGUAGES NONE)\n"
                'file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/configured.txt" "ok")\n',
                encoding="utf-8",
            )
            output = work / "generated graph"
            result = subprocess.run(
                [str(candidate), "-S", str(source), "-B", str(output),
                 "-G", "Unix Makefiles"],
                env=env, capture_output=True, text=True, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(
                (output / "configured.txt").read_text(encoding="utf-8"), "ok",
            )

    def test_native_cmake_pair_links_and_runs_with_clean_host_environment(self):
        cc = shutil.which("cc")
        cxx = shutil.which("c++")
        if not cc or not cxx:
            self.skipTest("native C and C++ compilers are unavailable")
        cc = str(Path(cc).resolve())
        cxx = str(Path(cxx).resolve())
        sdk = (module.select_native_sdk(ROOT)
               if module.platform.system() == "Darwin" else "")
        with mock.patch.dict(os.environ, {
            "CC": "/target/cc", "CXX": "/target/c++",
            "TARGET_TRIPLE": "powerpc-unknown-unknown-elf",
            "CMAKE_CXX_COMPILER_TARGET": "powerpc-unknown-unknown-elf",
            "CCC_OVERRIDE_OPTIONS": "^--target=powerpc-unknown-unknown-elf",
            "CFLAGS": "-target powerpc-unknown-unknown-elf",
            "CXXFLAGS": "-target powerpc-unknown-unknown-elf",
        }):
            env = module.host_environment(
                cc, cxx, str(Path(shutil.which("make") or "/usr/bin/make")),
                sdk, "",
            )
        self.assertNotIn("TARGET_TRIPLE", env)
        self.assertNotIn("CMAKE_CXX_COMPILER_TARGET", env)
        self.assertNotIn("CCC_OVERRIDE_OPTIONS", env)
        self.assertEqual(env["CFLAGS"], "")
        self.assertEqual(env["CXXFLAGS"], "")
        module.verify_native_compiler_pair(cc, cxx, env, sdk)

    def test_native_cmake_pair_rejects_mixed_link_and_reports_triples(self):
        def outcome(command, code=0, stdout="", stderr=""):
            return subprocess.CompletedProcess(
                args=command, returncode=code, stdout=stdout, stderr=stderr,
            )

        # Both frontend compilations succeed; only the mixed-ABI link fails.
        # Record the reported triples as context, not a string-equality gate.
        results = [
            outcome("compile C"), outcome("compile C++"),
            outcome("link", code=1, stderr="incompatible Mach-O object ABI"),
            outcome("C triple", stdout="aarch64-apple-darwin26.0.0\n"),
            outcome("C++ triple", stdout="aarch64-apple-macosx15.0.0\n"),
        ]
        with mock.patch.object(module.subprocess, "run",
                               side_effect=results) as execute:
            with self.assertRaisesRegex(
                RuntimeError, "failed mixed C/C\\+\\+ link",
            ) as failure:
                module.verify_native_compiler_pair(
                    "/native/cc", "/native/cxx", {"PATH": "/bin"}, "",
                )
        self.assertIn("incompatible Mach-O object ABI", str(failure.exception))
        self.assertIn("aarch64-apple-darwin26.0.0", str(failure.exception))
        self.assertIn("aarch64-apple-macosx15.0.0", str(failure.exception))
        self.assertEqual(execute.call_count, 5)

    def test_native_cmake_pair_rejects_failed_execution(self):
        results = [
            subprocess.CompletedProcess(args=None, returncode=0,
                                        stdout="", stderr=""),
            subprocess.CompletedProcess(args=None, returncode=0,
                                        stdout="", stderr=""),
            subprocess.CompletedProcess(args=None, returncode=0,
                                        stdout="", stderr=""),
            subprocess.CompletedProcess(args=None, returncode=1,
                                        stdout="", stderr="wrong host ABI"),
            subprocess.CompletedProcess(args=None, returncode=0,
                                        stdout="unknown\n", stderr=""),
            subprocess.CompletedProcess(args=None, returncode=0,
                                        stdout="unknown\n", stderr=""),
        ]
        with mock.patch.object(module.subprocess, "run", side_effect=results):
            with self.assertRaisesRegex(RuntimeError, "failed native execution"):
                module.verify_native_compiler_pair(
                    "/native/cc", "/native/cxx", {"PATH": "/bin"}, "",
                )

    def test_native_pair_preflight_follows_installed_cmake_cache_check(self):
        source = SOURCE.read_text(encoding="utf-8")
        cache_check = source.index("if marker.is_file()")
        pair_probe = source.index(
            "verify_native_compiler_pair(cc, cxx, environment, sdk)"
        )
        source_bootstrap = source.index(
            '[config_shell, str(source / "bootstrap"),'
        )
        self.assertLess(cache_check, pair_probe)
        self.assertLess(pair_probe, source_bootstrap)

    def test_source_bootstrap_uses_admitted_shell_before_parsing(self):
        with tempfile.TemporaryDirectory(prefix="whp-cmake-shell-") as td:
            base = Path(td)
            source = base / module.SUBMODULE
            source.mkdir(parents=True)
            trace = base / "trace"
            selected = base / "selected-shell"
            selected.write_text('#!/bin/sh\nprintf "%s\\n" "$1" >> "$TRACE"\n'
                                'exec /bin/sh "$@"\n')
            selected.chmod(0o755)
            mock_tool = base / "native-tool"
            mock_tool.write_text('#!/bin/sh\nexit 0\n')
            mock_tool.chmod(0o755)
            (source / "bootstrap").write_text(
                '#!/bin/sh\n'
                '[ "$CONFIG_SHELL" = "$SHELL" ] || exit 81\n'
                'prefix=${1#--prefix=}\nmkdir -p "$prefix/bin"\n'
                'printf "#!/bin/sh\\nexit 0\\n" > "$prefix/bin/cmake"\n'
                'chmod +x "$prefix/bin/cmake"\n')
            env = dict(os.environ, WHP_BUILD_BASH="",
                       CONFIG_SHELL=str(selected), SHELL="/broken/sh",
                       TRACE=str(trace), GIT=str(mock_tool))
            with (
                mock.patch.dict(os.environ, env, clear=True),
                mock.patch.object(module, "ROOT", base),
                mock.patch.object(module.platform, "system", return_value="Linux"),
                mock.patch.object(module, "reconcile_submodule", return_value="a" * 40),
                mock.patch.object(module, "admitted_tool", return_value=str(mock_tool)),
                mock.patch.object(module, "version", return_value="fixture"),
                mock.patch.object(module, "verify_native_compiler_pair"),
                mock.patch.object(module, "usable", side_effect=lambda p: p.is_file()),
            ):
                installed = module.build(base / "build")
            self.assertTrue(installed.is_file())
            self.assertEqual(trace.read_text().splitlines(),
                             ["-c", str(source / "bootstrap")])

    def test_identity_changes_with_sdk_build_at_same_path(self):
        with mock.patch.object(module, "version", return_value="fixture"):
            with mock.patch.dict(os.environ, {
                "DEVELOPER_DIR": "/fixture/Developer",
                "MACOS_SDK_VERSION": "27.3",
                "MACOS_SDK_VERSION_RAW": "27.3 beta 1",
                "MACOS_SDK_BUILD_VERSION": "26C100",
            }, clear=True):
                args = ("a" * 40, "/cc", "/cxx", "/make",
                        "/fixture/MacOSX.sdk", "27.2")
                first = module.identity(*args)
                self.assertEqual(first, module.identity(*args))
                for key, value in (
                    ("MACOS_SDK_BUILD_VERSION", "26C101"),
                    ("MACOS_SDK_VERSION_RAW", "27.3 beta 2"),
                    ("DEVELOPER_DIR", "/other/Developer"),
                ):
                    with mock.patch.dict(os.environ, {key: value}):
                        self.assertNotEqual(first, module.identity(*args))

    def test_identity_changes_with_sdk_or_source(self):
        with mock.patch.object(module, "version", return_value="fixture"):
            first = module.identity("a" * 40, "/cc", "/cxx", "/make", "", "")
            same = module.identity("a" * 40, "/cc", "/cxx", "/make", "", "")
            different = module.identity("b" * 40, "/cc", "/cxx", "/make", "", "")
            sdk = module.identity("a" * 40, "/cc", "/cxx", "/make",
                                  "/macos/MacOSX.sdk", "26.0")
        self.assertEqual(first, same)
        self.assertNotEqual(first, different)
        self.assertNotEqual(first, sdk)


if __name__ == "__main__":
    unittest.main()
