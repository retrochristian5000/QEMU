#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the actual LLVM pre-project macOS SDK resolver without an Apple SDK."""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
LLVM_CMAKE = ROOT / "toolchains/llvm-project/llvm/CMakeLists.txt"


def main() -> int:
    # The fixture uses a POSIX xcrun wrapper and SDK symlinks. Native Windows
    # LLVM configurations are separate and must not require these fixtures.
    if os.name == "nt":
        print("LLVM macOS SDK CMake tests: skipped on Windows")
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--llvm-cmake", type=Path, default=LLVM_CMAKE)
    args = parser.parse_args()
    if not args.llvm_cmake.is_file():
        print("LLVM macOS SDK CMake tests: skipped (LLVM submodule absent)")
        return 0
    if shutil.which("cmake") is None:
        raise SystemExit("error: CMake is required to test SDK resolution")

    source = args.llvm_cmake.read_text(encoding="utf-8")
    start = source.index("# Resolve the native Apple SDK before project()")
    end = source.index("\nproject(LLVM", start)
    selection = source[start:end]
    if "set(CMAKE_OSX_SYSROOT" not in selection:
        raise AssertionError("LLVM CMake no longer pins the selected SDK")

    with tempfile.TemporaryDirectory(prefix="whp-cmake-sdk-") as tmp:
        work = Path(tmp)
        bin_dir = work / "bin"
        bin_dir.mkdir()
        active = work / "MacOSX26.0.sdk"
        custom = work / "MacOSX15.0.sdk"
        iphone = work / "iPhoneOS18.0.sdk"
        simulator = work / "iPhoneSimulator18.0.sdk"
        invalid = work / "MacOSX10.0.sdk"
        for sdk in (active, custom, iphone, simulator, invalid):
            sdk.mkdir()
            if sdk != invalid:
                header = sdk / "usr/include/TargetConditionals.h"
                header.parent.mkdir(parents=True)
                header.write_text("/* synthetic SDK for selection only */\n",
                                  encoding="utf-8")
        alias = work / "selected-macos.sdk"
        alias.symlink_to(custom, target_is_directory=True)
        fake_xcrun = bin_dir / "xcrun"
        fake_xcrun.write_text(
            '#!/bin/sh\n'
            'test "$1" = "--sdk" && test "$2" = "macosx" && '
            'test "$3" = "--show-sdk-path" || exit 23\n'
            'test -z "${SDKROOT:-}" && test "$xcrun_nocache" = 1 || exit 24\n'
            'printf "%s\\n" "$FAKE_MACOSX_SDK"\n',
            encoding="utf-8",
        )
        fake_xcrun.chmod(0o755)
        script = work / "select-sdk.cmake"
        script.write_text(
            'set(CMAKE_HOST_APPLE TRUE)\n'
            'set(CMAKE_SYSTEM_NAME "Darwin")\n'
            + selection +
            '\nmessage(STATUS "WHP_RESULT_SDK=${CMAKE_OSX_SYSROOT}")\n'
            'message(STATUS "WHP_RESULT_ENV=$ENV{SDKROOT}")\n'
            '\nmessage(STATUS "WHP_RESULT_HEADER_SHA=${LLVM_MACOS_HOST_TARGETCONDITIONALS_SHA256}")\n',
            encoding="utf-8",
        )

        def invoke(*, requested=None, environment=None, source_file=script, expected_sha=None):
            env = os.environ.copy()
            env.pop("SDKROOT", None)
            env["PATH"] = str(bin_dir) + os.pathsep + env.get("PATH", "")
            env["FAKE_MACOSX_SDK"] = str(active)
            if environment is not None:
                env["SDKROOT"] = str(environment)
            args = ["cmake", "-DLLVM_MACOS_HOST_SDK_RESOLVE=ON"]
            if requested is not None:
                args.append("-DCMAKE_OSX_SYSROOT=" + str(requested))
            if expected_sha is not None:
                args.append("-DLLVM_MACOS_HOST_EXPECTED_TARGETCONDITIONALS_SHA256=" + expected_sha)
            args.extend(["-P", str(source_file)])
            return subprocess.run(args, env=env, capture_output=True,
                                  text=True, check=False)

        def accept(label, expected, **kwargs):
            result = invoke(**kwargs)
            output = result.stdout + result.stderr
            assert result.returncode == 0, (label, output)
            assert f"WHP_RESULT_SDK={expected}" in output, (label, output)
            assert f"WHP_RESULT_ENV={expected}" in output, (label, output)
            digest = hashlib.sha256((expected / "usr/include/TargetConditionals.h").read_bytes()).hexdigest()
            assert f"WHP_RESULT_HEADER_SHA={digest}" in output, (label, output)

        def reject(label, marker, **kwargs):
            result = invoke(**kwargs)
            output = result.stdout + result.stderr
            assert result.returncode != 0, (label, output)
            assert marker in output, (label, output)

        accept("automatic macOS SDK", active)
        accept("SDKROOT override", custom, environment=custom)
        accept("CMake override beats inherited iOS", custom,
               requested=custom, environment=iphone)
        accept("explicit macosx resolves via xcrun", active,
               requested="macosx", environment=simulator)
        accept("symlinks resolve to actual SDK", custom, requested=alias)
        header = custom / "usr/include/TargetConditionals.h"
        original = hashlib.sha256(header.read_bytes()).hexdigest()
        stat = header.stat()
        accept("expected header fingerprint accepted", custom,
               requested=custom, expected_sha=original)
        header.write_text("/* changed SDK header at the same path */\n", encoding="utf-8")
        os.utime(header, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        reject("changed header with preserved timestamp", "changed since native LLVM",
               requested=custom, expected_sha=original)
        accept("new header fingerprint accepted", custom, requested=custom,
               expected_sha=hashlib.sha256(header.read_bytes()).hexdigest())
        reject("iPhoneOS SDK rejected", "requires MacOSX.sdk",
               environment=iphone)
        reject("simulator SDK rejected", "requires MacOSX.sdk",
               requested=simulator)
        reject("missing SDK include directory rejected", "missing include directory",
               requested=invalid)
        (invalid / "usr/include").mkdir(parents=True)
        reject("missing SDK header rejected", "lacks TargetConditionals.h",
               requested=invalid)
        (invalid / "usr/include/TargetConditionals.h").mkdir()
        reject("directory masquerading as header rejected", "lacks TargetConditionals.h",
               requested=invalid)
        reject("unsupported symbolic name", "absolute path or 'macosx'",
               requested="iphoneos")
        reject("missing SDK directory", "SDK directory is missing",
               requested=work / "missing" / "MacOSX.sdk")
        cross = work / "cross-build.cmake"
        cross.write_text(
            'set(CMAKE_HOST_APPLE TRUE)\n'
            'set(CMAKE_SYSTEM_NAME "iOS")\n'
            + selection, encoding="utf-8"
        )
        reject("Apple cross-target must not select host SDK",
               "native macOS LLVM host tools only", source_file=cross)

        # Exercise compiler-rt's real lookup functions in a reused CMake
        # cache. The SDK fixture contains no actual Apple system files.
        runtime_utils = (args.llvm_cmake.resolve().parents[1] /
                         "compiler-rt/cmake/Modules/CompilerRTDarwinUtils.cmake")
        if runtime_utils.is_file():
            runtime_source = runtime_utils.read_text(encoding="utf-8")
            start = runtime_source.index("function(compiler_rt_native_macos_sdk")
            end = runtime_source.index("# There isn't a clear mapping", start)
            runtime_project = work / "runtime-source"
            runtime_project.mkdir()
            (runtime_project / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.20)\n'
                'project(RuntimeSDK NONE)\n'
                'set(CMAKE_HOST_APPLE TRUE)\n'
                'set(CMAKE_SYSTEM_NAME Darwin)\n'
                'set(CMAKE_CROSSCOMPILING FALSE)\n'
                + runtime_source[start:end] +
                '\nfind_darwin_sdk_dir(selected macosx)\n'
                'message(STATUS "WHP_RUNTIME_SDK=${selected}")\n'
                'if(COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY)\n'
                '  find_darwin_sdk_version(version macosx)\n'
                '  message(STATUS "WHP_RUNTIME_VERSION=${version}")\n'
                'endif()\n', encoding="utf-8")
            fake_xcrun.write_text(
                '#!/bin/sh\n'
                'test "$1" = --sdk && test "$2" = "$FAKE_MACOSX_SDK" && '
                'test "$3" = --show-sdk-version || exit 23\n'
                'test -z "${SDKROOT:-}" && test "$xcrun_nocache" = 1 || exit 24\n'
                'printf "%s\\n" "$FAKE_SDK_VERSION"\n', encoding="utf-8")
            runtime_build = work / "runtime-build"

            def runtime_run(sdk, *extra, native=True, version="27.3"):
                env = dict(os.environ, FAKE_MACOSX_SDK=str(sdk),
                           FAKE_SDK_VERSION=version,
                           PATH=str(bin_dir) + os.pathsep + os.environ.get("PATH", ""))
                return subprocess.run([
                    "cmake", "-S", str(runtime_project), "-B", str(runtime_build),
                    "-DCOMPILER_RT_DARWIN_NATIVE_ARCH_ONLY=" + ("ON" if native else "OFF"),
                    "-DCMAKE_OSX_SYSROOT=" + str(sdk), *extra],
                    env=env, capture_output=True, text=True, check=False)

            result = runtime_run(custom, version="15.0")
            assert result.returncode == 0, result.stdout + result.stderr
            assert f"WHP_RUNTIME_SDK={custom}" in result.stdout
            assert "WHP_RUNTIME_VERSION=15.0" in result.stdout
            shutil.rmtree(custom)
            result = runtime_run(active)
            assert result.returncode == 0, result.stdout + result.stderr
            assert f"WHP_RUNTIME_SDK={active}" in result.stdout
            assert "WHP_RUNTIME_VERSION=27.3" in result.stdout
            cache = (runtime_build / "CMakeCache.txt").read_text()
            assert f"DARWIN_macosx_CACHED_SYSROOT:STRING={active}" in cache
            result = runtime_run(custom)
            assert result.returncode != 0
            assert "existing absolute CMAKE_OSX_SYSROOT" in result.stderr
            result = runtime_run(iphone)
            assert result.returncode != 0
            assert "Invalid native compiler-rt macOS SDK" in result.stderr
            # Other modes retain an existing explicit SDK cache selection.
            result = runtime_run(iphone, "-DDARWIN_macosx_CACHED_SYSROOT=" + str(active),
                                 native=False)
            assert result.returncode == 0, result.stdout + result.stderr
            assert f"WHP_RUNTIME_SDK={active}" in result.stdout

    print("LLVM macOS CMake SDK selection checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
