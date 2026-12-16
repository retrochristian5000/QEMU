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
set(fixture_objects "test object.o")
if(NOT WIN32)
  set(CMAKE_CXX_STANDARD 17)
  string(APPEND CMAKE_C_FLAGS " -DFIXTURE_C_FLAGS")
  string(APPEND CMAKE_CXX_FLAGS " -DFIXTURE_CXX_FLAGS")
  clang_compile("test objc.o" "${CMAKE_CURRENT_SOURCE_DIR}/test.m")
  clang_compile("test objcxx.o" "${CMAKE_CURRENT_SOURCE_DIR}/test.mm")
  list(APPEND fixture_objects "test objc.o" "test objcxx.o")
endif()
add_custom_target(fixture ALL DEPENDS crt-fixture-fixture ${fixture_objects})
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
                if os.name != "nt":
                    (nested / "test.m").write_text(
                        '#include "value.h"\n'
                        '#if !defined(__OBJC__) || defined(__cplusplus) || '
                        '!defined(FIXTURE_C_FLAGS) || defined(FIXTURE_CXX_FLAGS)\n'
                        '#error wrong Objective-C flags\n#endif\n'
                        'int value(void) { return VALUE; }\n')
                    (nested / "test.mm").write_text(
                        '#include "value.h"\n'
                        '#if !defined(__OBJC__) || !defined(__cplusplus) || '
                        '!defined(FIXTURE_CXX_FLAGS) || defined(FIXTURE_C_FLAGS)\n'
                        '#error wrong Objective-C++ flags\n#endif\n'
                        'static_assert(__cplusplus >= 201703L);\n'
                        'int value(void) { return VALUE; }\n')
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
                    if os.name != "nt":
                        objects += [build / "nested/test objc.o",
                                    build / "nested/test objcxx.o"]
                    self.assertEqual(len(objects), 2 if os.name == "nt" else 4)
                    return [(obj.read_bytes(), obj.stat().st_mtime_ns)
                            for obj in objects]

                original = compile_objects()
                self.assertEqual(original, compile_objects())
                header.write_text("#define VALUE 2\n")
                rebuilt = compile_objects()
                for before, after in zip(original, rebuilt):
                    self.assertNotEqual(before[0], after[0])
                self.assertEqual(rebuilt, compile_objects())


    def test_in_tree_library_change_relinks_test(self):
        if not (MODULES / "AddCompilerRT.cmake").is_file():
            self.fail("Initialize the pinned LLVM submodule first")
        if os.name == "nt":
            self.skipTest("POSIX compiler driver fixture")
        cmake = shutil.which("cmake")
        cxx = shutil.which("clang++")
        if not all((cmake, cxx, shutil.which("ninja"))):
            self.skipTest("CMake, Clang++ and Ninja are required")
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            stubs = root / "stubs"
            stubs.mkdir()
            (stubs / "CompilerRTUtils.cmake").touch()
            (stubs / "HandleCompilerRT.cmake").touch()
            (root / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.20)
project(RelinkFixture CXX)
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
include("${RT_MODULES}/AddCompilerRT.cmake")
function(get_target_flags_for_arch arch output)
  set(${output} "" PARENT_SCOPE)
endfunction()
set(COMPILER_RT_STANDALONE_BUILD TRUE)
set(COMPILER_RT_TEST_CXX_COMPILER "${CMAKE_CXX_COMPILER}")
add_library(cxx_static STATIC value.cpp)
set(SANITIZER_TEST_CXX_LIBRARIES "$<TARGET_LINKER_FILE:cxx_static>")
add_custom_target(fixture ALL)
add_compiler_rt_test(fixture relink fixture
  OBJECTS "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"
  DEPS "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"
  LINK_FLAGS ${SANITIZER_TEST_CXX_LIBRARIES})
""")
            source = root / "value.cpp"
            source.write_text("int value() { return 1; }\n")
            (root / "main.cpp").write_text(
                "int value(); int main() { return value(); }\n")
            build = root / "build"
            subprocess.run([
                cmake, "-S", str(root), "-B", str(build), "-G", "Ninja",
                f"-DRT_MODULES={MODULES.as_posix()}",
                f"-DCMAKE_CXX_COMPILER={cxx}",
            ], check=True)
            binary = build / "relink"

            def compile_and_check(expected):
                subprocess.run([cmake, "--build", str(build)], check=True)
                self.assertEqual(subprocess.run([str(binary)]).returncode,
                                 expected)
                return binary.stat().st_mtime_ns

            initial = compile_and_check(1)
            self.assertEqual(initial, compile_and_check(1))
            source.write_text("int value() { return 2; }\n")
            updated = compile_and_check(2)
            self.assertEqual(updated, compile_and_check(2))

    def test_generated_cxx_headers_before_test_compile(self):
        if not (MODULES / "CompilerRTCompile.cmake").is_file():
            self.fail("Initialize the pinned LLVM submodule first")
        if os.name == "nt":
            self.skipTest("POSIX compiler driver fixture")
        cmake = shutil.which("cmake")
        cxx = shutil.which("clang++")
        if not all((cmake, cxx, shutil.which("ninja"))):
            self.skipTest("CMake, Clang++ and Ninja are required")
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.20)
project(HeaderFixture CXX)
include("${RT_MODULES}/CompilerRTCompile.cmake")
set(APPLE FALSE)
set(COMPILER_RT_STANDALONE_BUILD TRUE)
set(COMPILER_RT_TEST_CXX_COMPILER "${CMAKE_CXX_COMPILER}")
add_custom_target(compiler-rt-headers)
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_command(OUTPUT "${generated}/fixture_value.h"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${generated}"
  COMMAND "${CMAKE_COMMAND}" -E copy
    "${CMAKE_CURRENT_SOURCE_DIR}/value.in" "${generated}/fixture_value.h"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/value.in"
  VERBATIM)
add_custom_target(generate-cxx-headers DEPENDS "${generated}/fixture_value.h")
add_library(cxx-headers INTERFACE)
add_dependencies(cxx-headers generate-cxx-headers)
target_include_directories(cxx-headers INTERFACE "${generated}")
set(SANITIZER_TEST_CXX_INTREE TRUE)
set(SANITIZER_TEST_CXX_CFLAGS "$<$<TARGET_EXISTS:cxx-headers>:-isystem$<JOIN:$<TARGET_PROPERTY:cxx-headers,INTERFACE_INCLUDE_DIRECTORIES>,$<SEMICOLON>-isystem>>")
clang_compile("test.o" "${CMAKE_CURRENT_SOURCE_DIR}/test.cpp"
  CFLAGS -nostdinc++ ${SANITIZER_TEST_CXX_CFLAGS})
add_custom_target(fixture DEPENDS test.o)
""")
            header_input = root / "value.in"
            header_input.write_text("#define VALUE 1\n")
            (root / "test.cpp").write_text(
                "#include <fixture_value.h>\nint value() { return VALUE; }\n")
            build = root / "build"
            subprocess.run([
                cmake, "-S", str(root), "-B", str(build), "-G", "Ninja",
                f"-DRT_MODULES={MODULES.as_posix()}",
                f"-DCMAKE_CXX_COMPILER={cxx}",
            ], check=True)

            def compile_object():
                subprocess.run([cmake, "--build", str(build),
                                "--target", "fixture", "--parallel", "4"],
                               check=True)
                obj = build / "test.o"
                return obj.read_bytes(), obj.stat().st_mtime_ns

            original = compile_object()
            self.assertEqual(original, compile_object())
            header_input.write_text("#define VALUE 2\n")
            rebuilt = compile_object()
            self.assertNotEqual(original[0], rebuilt[0])
            self.assertEqual(rebuilt, compile_object())


if __name__ == "__main__":
    unittest.main()
