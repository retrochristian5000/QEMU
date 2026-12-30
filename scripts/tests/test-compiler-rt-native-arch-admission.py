#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise native Darwin slice admission without a macOS SDK."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
CMAKE_DIR = ROOT / "toolchains/llvm-project/compiler-rt/cmake"

PRELUDE = r"""
cmake_minimum_required(VERSION 3.20)
set(CMAKE_HOST_APPLE TRUE)
set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_CROSSCOMPILING FALSE)
set(COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY TRUE)
set(TEST_COMPILE_ONLY TRUE)
set(CMAKE_FILES_DIRECTORY /CMakeFiles)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}${CMAKE_FILES_DIRECTORY}")
set(CMAKE_OSX_ARCHITECTURES arm64e)
set(DARWIN_osx_SYSROOT "/mock sdk")
set(X86 i386)
set(X86_64 x86_64)
set(ARM64 arm64 arm64e)

function(sdk_has_arch_support sdk os arch output)
  if(COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY AND NOT CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Unexpected SDK metadata gate")
  endif()
  if(arch STREQUAL "arm64")
    set(${output} TRUE PARENT_SCOPE)
  else()
    set(${output} FALSE PARENT_SCOPE)
  endif()
endfunction()

function(try_compile_only output)
  cmake_parse_arguments(PARSE_ARGV 1 P "" "" "FLAGS")
  list(FIND P_FLAGS -arch arch_index)
  math(EXPR arch_index "${arch_index} + 1")
  list(GET P_FLAGS ${arch_index} arch)
  set_property(GLOBAL APPEND PROPERTY PROBES "${arch}")
  if(COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY AND NOT CMAKE_CROSSCOMPILING)
    if(NOT "/mock sdk" IN_LIST P_FLAGS OR
       NOT "-mmacosx-version-min=10.7" IN_LIST P_FLAGS)
      message(FATAL_ERROR "Probe omitted builtin SDK or deployment flags")
    endif()
  endif()
  if(arch STREQUAL "arm64e" AND FAIL_ARM64E)
    set(${output} FALSE PARENT_SCOPE)
  else()
    set(${output} TRUE PARENT_SCOPE)
  endif()
endfunction()
"""


class NativeDarwinAdmission(unittest.TestCase):
    def test_architecture_selection(self):
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("CMake required")
        builtin = (CMAKE_DIR / "builtin-config-ix.cmake").read_text()
        utils = (CMAKE_DIR / "Modules/CompilerRTDarwinUtils.cmake").read_text()
        start = builtin.index("  set(DARWIN_osx_BUILTIN_MIN_VER 10.7)")
        end = builtin.index("\n  if(COMPILER_RT_ENABLE_IOS)", start)
        selection = builtin[start:end]
        start = utils.index("function(darwin_test_archs os valid_archs)")
        end = utils.index("\nendfunction()", start) + len("\nendfunction()")
        probe = utils[start:end]
        cases = [
            ("explicit arm64e", "", "", "arm64e", "arm64e"),
            ("explicit arm64", "set(CMAKE_OSX_ARCHITECTURES arm64)", "",
             "arm64", "arm64"),
            ("partial cache",
             "set(CMAKE_OSX_ARCHITECTURES arm64 arm64e)\n"
             "set(ADMITTED arm64 CACHE STRING \"fixture\")\n"
             "set(ADMITTED_NATIVE_ARCH_SELECTION \"arm64;arm64e\" CACHE INTERNAL \"fixture\")",
             "", "arm64;arm64e", "arm64;arm64e"),
            ("missing candidate", "",
             "set(DARWIN_osx_BUILTIN_ALL_POSSIBLE_ARCHS arm64)",
             None, "absent from candidates"),
            ("failed arm64e", "set(FAIL_ARM64E TRUE)", "",
             None, "cannot build requested native macOS runtime ABI"),
            ("cross build", "set(CMAKE_CROSSCOMPILING TRUE)", "",
             "i386;x86_64;arm64", "i386;x86_64;arm64"),
            ("unrestricted", "set(COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY FALSE)", "",
             "i386;x86_64;arm64", "i386;x86_64;arm64"),
        ]
        for name, setup, override, expected, probes in cases:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as td:
                script = Path(td) / "check.cmake"
                script.write_text(
                    PRELUDE + "\n" + probe + "\n" + setup + "\n" +
                    selection + "\n" + override + "\n" +
                    "darwin_test_archs(osx ADMITTED ${DARWIN_osx_BUILTIN_ALL_POSSIBLE_ARCHS})\n"
                    "get_property(probes GLOBAL PROPERTY PROBES)\n"
                    'message(STATUS "ADMITTED=${ADMITTED}")\n'
                    'message(STATUS "PROBES=${probes}")\n',
                    encoding="utf-8",
                )
                result = subprocess.run(
                    [cmake, "-P", str(script)], cwd=td, text=True,
                    capture_output=True, timeout=20,
                )
                output = result.stdout + result.stderr
                if expected is None:
                    self.assertNotEqual(result.returncode, 0, output)
                    self.assertIn(probes, " ".join(output.split()))
                else:
                    self.assertEqual(result.returncode, 0, output)
                    self.assertIn("ADMITTED=" + expected, output)
                    self.assertIn("PROBES=" + probes, output)


if __name__ == "__main__":
    unittest.main()
