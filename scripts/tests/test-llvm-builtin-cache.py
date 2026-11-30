#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify persistent compiler-rt capability cache invalidation."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
helper = Path(os.environ.get(
    "WHP_LLVM_BUILTIN_TESTS_CMAKE",
    ROOT / "toolchains/llvm-project/compiler-rt/cmake/Modules/BuiltinTests.cmake",
)).resolve()
assert helper.is_file(), helper

with tempfile.TemporaryDirectory(prefix="whp builtin cache ") as td:
    root = Path(td)
    source = root / "source"
    source.mkdir()
    build = root / "build"
    sdk = root / "SDK"
    sdk.mkdir()
    metadata = sdk / "SDKSettings.json"
    metadata.write_text('{"Version":"1"}')
    clang = shutil.which("clang")
    assert clang, "Clang is required"
    compiler = root / "native compiler"
    compiler.write_text(f'#!/bin/sh\nexec "{clang}" "$@"\n')
    compiler.chmod(0o755)
    (source / "CMakeLists.txt").write_text(r'''
cmake_minimum_required(VERSION 3.20)
project(BuiltinCache NONE)
set(CMAKE_C_COMPILER "${TEST_COMPILER}")
set(CMAKE_C_COMPILER_ID Clang)
set(CMAKE_C_COMPILER_TARGET "${TEST_TARGET}")
set(CMAKE_C_COMPILE_OBJECT "<CMAKE_C_COMPILER> <FLAGS> -o <OBJECT> -c <SOURCE>")
set(CMAKE_C_FLAGS "${TEST_FLAGS}")
set(CMAKE_OSX_SYSROOT "${TEST_SDK}")
set(CMAKE_OSX_ARCHITECTURES "${TEST_ARCH}")
set(CMAKE_OSX_DEPLOYMENT_TARGET "${TEST_DEPLOYMENT}")
include("${TEST_HELPER}")
if(TEST_BAD_SOURCE)
  set(probe "#error deliberate failure")
else()
  set(probe "int foo(void) { int x = 1; return x; }")
endif()
builtin_check_c_compiler_source(SOURCE_OK "${probe}")
builtin_check_c_compiler_flag("-Wall" FLAG_OK)
''')
    settings = {
        "TEST_COMPILER": str(compiler), "TEST_TARGET": "x86_64-unknown-linux-gnu",
        "TEST_FLAGS": "", "TEST_SDK": str(sdk), "TEST_ARCH": "arm64",
        "TEST_DEPLOYMENT": "11.0", "TEST_HELPER": str(helper),
        "TEST_BAD_SOURCE": "OFF",
    }
    def configure(expected, **overrides):
        settings.update(overrides)
        result = subprocess.run(
            ["cmake", "-S", str(source), "-B", str(build),
             *[f"-D{k}={v}" for k, v in settings.items()]],
            text=True, capture_output=True,
        )
        assert result.returncode == 0, result.stdout + result.stderr
        actual = {line.removeprefix("-- Performing Test ")
                  for line in result.stdout.splitlines()
                  if line.startswith("-- Performing Test ") and " - " not in line}
        assert actual == set(expected), (actual, expected, result.stdout)
        return (build / "CMakeCache.txt").read_text()

    both = {"SOURCE_OK", "FLAG_OK"}
    cache = configure(both)
    assert "SOURCE_OK:INTERNAL=True" in cache
    configure(set())
    cache = configure({"SOURCE_OK"}, TEST_BAD_SOURCE="ON")
    assert "SOURCE_OK:INTERNAL=False" in cache
    configure(set())
    cache = configure({"SOURCE_OK"}, TEST_BAD_SOURCE="OFF")
    assert "SOURCE_OK:INTERNAL=True" in cache
    configure(both, TEST_FLAGS="-DTEST=1")
    configure(both, TEST_TARGET="aarch64-unknown-linux-gnu")
    configure(both, TEST_ARCH="arm64e")
    configure(both, TEST_DEPLOYMENT="12.0")
    metadata.write_text('{"Version":"2"}')
    configure(both)
    with compiler.open("a") as stream:
        stream.write("# changed wrapper\n")
    configure(both)
    # An old internal entry without a fingerprint is refreshed once.
    cache_file = build / "CMakeCache.txt"
    cache_file.write_text("\n".join(line for line in cache_file.read_text().splitlines()
                                    if not line.startswith("FLAG_OK_BUILTIN_PROBE_SIGNATURE:")) + "\n")
    configure({"FLAG_OK"})
    cache = configure({"FLAG_OK"}, **{"SOURCE_OK:BOOL": "OFF", "TEST_FLAGS": "-DTEST=2"})
    assert "SOURCE_OK:BOOL=OFF" in cache
    configure(set())

print("compiler-rt persistent capability cache: 14 configure checks passed")
