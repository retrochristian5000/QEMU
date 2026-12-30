#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check compiler-rt's exact section probe without building LLVM."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

MODULE = (Path(__file__).resolve().parents[2] /
          "toolchains/llvm-project/compiler-rt/cmake/Modules/CheckSectionExists.cmake")

PROJECT = r"""
cmake_minimum_required(VERSION 3.20)
project(SectionProbe C)
# Use a header-free ELF object even when the host is not ELF.
set(CMAKE_C_COMPILER_TARGET x86_64-unknown-linux-gnu)
function(append_list_if condition value listname)
  if(${condition})
    set(${listname} ${${listname}} "${value}" PARENT_SCOPE)
  endif()
endfunction()
include("${PROBE_MODULE}")
check_section_exists(".init_array" found SOURCE
  "volatile int x;\n__attribute__((constructor)) void f(void) { x = 0; }\n")
if(NOT found)
  message(FATAL_ERROR "Real section not detected")
endif()
check_section_exists(".init_array" found SOURCE
  "__attribute__((section(\".init_array.extra\"))) int x = 1;")
if(found)
  message(FATAL_ERROR "Substring incorrectly detected as section")
endif()
"""


class SectionProbeTests(unittest.TestCase):
    def test_section_admission(self):
        if not MODULE.is_file():
            self.fail("Initialize the pinned LLVM submodule first")
        cmake = shutil.which("cmake")
        clang = shutil.which("clang")
        inspectors = [p for name in ("objdump", "llvm-objdump")
                      if (p := shutil.which(name))]
        if not cmake or not clang or not inspectors or os.name == "nt":
            self.skipTest("CMake, GNU-mode Clang and objdump required")
        with tempfile.TemporaryDirectory(prefix="whp-section-") as td:
            root = Path(td)
            src = root / "source with spaces"
            src.mkdir()
            (src / "CMakeLists.txt").write_text(PROJECT)
            failure = root / "failed inspector"
            failure.write_text(
                '#!/bin/sh\nprintf " 1 .init_array 00000008 00000000\\n"\nexit 7\n')
            noop = root / "empty inspector"
            noop.write_text("#!/bin/sh\nexit 0\n")
            for tool in (failure, noop):
                tool.chmod(0o700)
            # On a non-ELF host, an installed platform objdump may not read ELF.
            # Prefer LLVM's multi-format inspector in that case.
            if os.uname().sysname != "Linux":
                inspectors = [p for p in inspectors if Path(p).name == "llvm-objdump"]
                if not inspectors:
                    self.skipTest("llvm-objdump required for the cross-format fixture")
            cases = [(p, None) for p in inspectors] + [
                (str(failure), "Section probe object inspection failed"),
                (str(noop), "Section probe object inspector returned no section rows"),
            ]
            for index, (inspector, diagnostic) in enumerate(cases):
                with self.subTest(inspector=inspector):
                    result = subprocess.run([
                        cmake, "-S", str(src), "-B", str(root / f"build {index}"),
                        f"-DCMAKE_C_COMPILER={clang}",
                        f"-DCMAKE_OBJDUMP={inspector}",
                        f"-DPROBE_MODULE={MODULE}",
                    ], text=True, capture_output=True, timeout=60)
                    output = result.stdout + result.stderr
                    if diagnostic is None:
                        self.assertEqual(result.returncode, 0, output)
                    else:
                        self.assertNotEqual(result.returncode, 0, output)
                        self.assertIn(diagnostic, output)


if __name__ == "__main__":
    unittest.main()
