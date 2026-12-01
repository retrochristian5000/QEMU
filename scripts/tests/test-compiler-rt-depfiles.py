#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise compiler-rt custom depfile rules without building LLVM."""

from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
MODULES = ROOT / "toolchains/llvm-project/compiler-rt/cmake/Modules"

PROJECT = """
cmake_minimum_required(VERSION 3.20)
project(DepfileFixture C CXX)
add_subdirectory(nested)
"""

NESTED = """
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
include("${RT_MODULES}/AddCompilerRT.cmake")
include("${RT_MODULES}/CompilerRTCompile.cmake")

# Exercise the portable CRT OBJECT rule independently of the host platform.
set(APPLE FALSE)
set(CAN_TARGET_fixture TRUE)
set(LLVM_ENABLE_PER_TARGET_RUNTIME_DIR TRUE)
set(COMPILER_RT_STANDALONE_BUILD TRUE)
set(COMPILER_RT_TEST_COMPILER "${CMAKE_C_COMPILER}")
set(COMPILER_RT_TEST_CXX_COMPILER "${CMAKE_CXX_COMPILER}")
add_custom_target(compiler-rt-headers)
add_compiler_rt_runtime(crt-fixture OBJECT
  ARCHS fixture SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/crt.c")
clang_compile("test object.o" "${CMAKE_CURRENT_SOURCE_DIR}/test.cpp")
add_custom_target(fixture ALL DEPENDS crt-fixture-fixture "test object.o")
"""

UTILS = """
macro(compiler_rt_process_sources)
endmacro()
function(get_compiler_rt_output_dir arch output)
  set(${output} "${CMAKE_CURRENT_BINARY_DIR}" PARENT_SCOPE)
endfunction()
function(get_compiler_rt_install_dir arch output)
  set(${output} lib PARENT_SCOPE)
endfunction()
function(add_compiler_rt_install_targets)
endfunction()
"""


class CompilerRTDepfiles(unittest.TestCase):
    def test_header_change_rebuilds_custom_objects(self):
        if not (MODULES / "AddCompilerRT.cmake").is_file():
            self.fail("Initialize the pinned LLVM submodule first")
        cmake = shutil.which("cmake")
        cc = shutil.which("clang")
        cxx = shutil.which("clang++")
        if not all((cmake, cc, cxx)):
            self.skipTest("CMake and GNU-mode Clang are required")
        generators = []
        if shutil.which("ninja"):
            generators.append("Ninja")
        if shutil.which("make") and os.name != "nt":
            generators.append("Unix Makefiles")
        if not generators:
            self.skipTest("Ninja or Unix Makefiles is required")
        for generator in generators:
            with self.subTest(generator=generator), tempfile.TemporaryDirectory() as td:
                root = Path(td)
                source = root / "source dir"
                nested = source / "nested"
                stubs = nested / "stubs"
                stubs.mkdir(parents=True)
                (source / "CMakeLists.txt").write_text(PROJECT)
                (nested / "CMakeLists.txt").write_text(NESTED)
                (stubs / "CompilerRTUtils.cmake").write_text(UTILS)
                (stubs / "HandleCompilerRT.cmake").touch()
                header = nested / "value.h"
                header.write_text("#define VALUE 1\n")
                for name in ("crt.c", "test.cpp"):
                    (nested / name).write_text(
                        '#include "value.h"\nint value(void) { return VALUE; }\n')
                build = root / "build dir"
                subprocess.run([
                    cmake, "-S", str(source), "-B", str(build), "-G", generator,
                    f"-DRT_MODULES={MODULES.as_posix()}",
                    f"-DCMAKE_C_COMPILER={cc}", f"-DCMAKE_CXX_COMPILER={cxx}",
                ], check=True)

                def compile_objects():
                    subprocess.run([cmake, "--build", str(build)], check=True)
                    objects = [* (build / "nested").glob("crt-fixture.*"),
                               build / "nested/test object.o"]
                    objects = [obj for obj in objects if obj.suffix in (".o", ".obj")]
                    self.assertEqual(len(objects), 2)
                    return [(obj.read_bytes(), obj.stat().st_mtime_ns)
                            for obj in objects]

                original = compile_objects()
                self.assertEqual(original, compile_objects())
                header.write_text("#define VALUE 2\n")
                rebuilt = compile_objects()
                for before, after in zip(original, rebuilt):
                    self.assertNotEqual(before[0], after[0])
                self.assertEqual(rebuilt, compile_objects())


if __name__ == "__main__":
    unittest.main()
