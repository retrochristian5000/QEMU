#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the pinned compiler-rt CMake helper without building LLVM."""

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

with tempfile.TemporaryDirectory(prefix="whp builtin probe ") as td:
    root = Path(td)
    compiler = shutil.which("clang") or shutil.which("cc")
    assert compiler, "native C compiler required"
    wrapped = root / "native compiler"
    wrapped.symlink_to(compiler)
    inc = root / "SDK include"
    inc.mkdir()
    (inc / "whp.h").write_text("#define WHP_VALUE 7\n")
    script = root / "probe.cmake"
    script.write_text(r'''
cmake_minimum_required(VERSION 3.20)
set(CMAKE_BINARY_DIR "@{ROOT}")
set(CMAKE_FILES_DIRECTORY "/CMake Files")
set(CMAKE_C_COMPILER "@{COMPILER}")
set(CMAKE_C_COMPILE_OBJECT "<CMAKE_C_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
set(CMAKE_C_FLAGS "-I\"@{ROOT}/SDK include\"")
include("@{HELPER}")
try_compile_only(ok SOURCE [[
#include "whp.h"
int foo(void) { int x = WHP_VALUE; return x; }
]])
if(NOT ok)
  message(FATAL_ERROR "quoted native compile failed")
endif()
builtin_check_c_compiler_source(source_ok [[
int foo(void) { int x = 1; return x; }
]])
if(NOT source_ok)
  message(FATAL_ERROR "source wrapper lost semicolons")
endif()
set(CMAKE_REQUIRED_FLAGS "-DREQ=1")
builtin_check_c_compiler_flag("-Werror -Wall" flag_ok)
if(NOT flag_ok)
  message(FATAL_ERROR "multi-flag probe failed")
endif()
try_compile_only(bad SOURCE "#error deliberate failure")
if(bad)
  message(FATAL_ERROR "invalid source was admitted")
endif()
try_compile_only(ok_again)
if(NOT ok_again)
  message(FATAL_ERROR "default probe failed")
endif()
set(CMAKE_C_COMPILER "@{NO_OBJECT}")
try_compile_only(no_object)
if(no_object)
  message(FATAL_ERROR "zero status without fresh object was admitted")
endif()
set(CMAKE_C_COMPILER "@{ROOT}/missing compiler")
try_compile_only(missing)
if(missing)
  message(FATAL_ERROR "missing compiler was admitted")
endif()
'''.replace("@{", "$"+"{"), encoding="utf-8")
    impostor = root / "no object"
    impostor.write_text("#!/bin/sh\nexit 0\n")
    impostor.chmod(0o755)
    result = subprocess.run(
        ["cmake", f"-DROOT={root}", f"-DCOMPILER={wrapped}",
         f"-DHELPER={helper}", f"-DNO_OBJECT={impostor}", "-P", str(script)],
        text=True, capture_output=True,
    )
    assert result.returncode == 0, result.stdout + result.stderr

print("compiler-rt compile-only probe argument boundaries: verified")
