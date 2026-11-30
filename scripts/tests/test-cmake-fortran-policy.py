#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test the pinned CMake Fortran discovery policy without rebuilding CMake."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
modules = Path(os.environ.get("WHP_CMAKE_FORTRAN_MODULES",
                              root / "toolchains/cmake/Modules"))
fortran = (modules / "CMakeDetermineFortranCompiler.cmake").read_text()
compiler_id = (modules / "CMakeDetermineCompilerId.cmake").read_text()
prefix = re.search(
    r'    if \(COMPILER_BASENAME MATCHES "[^\n]+"\)\n'
    r'      set\(_CMAKE_TOOLCHAIN_PREFIX [^\n]+\)\n    endif ?\(\)',
    fortran,
).group()
arg_start = compiler_id.index('  if(lang STREQUAL "Fortran")')
arg_end = compiler_id.index('  # Make sure user-specified compiler flags', arg_start)
args = compiler_id[arg_start:arg_end]
assert fortran.count('COMMAND "${CMAKE_Fortran_COMPILER}" ${_Fortran_ID_ARG1} ${_Fortran_ID_FLAGS} -E') == 2
assert '"${CMAKE_Fortran_COMPILER}" ${_LLVMFlang_ARG1} "-###"' in fortran

with tempfile.TemporaryDirectory(prefix="whp-fortran-policy-") as temp:
    script = Path(temp) / "policy.cmake"
    script.write_text(
        'cmake_minimum_required(VERSION 3.20)\n'
        'function(check COMPILER_BASENAME expected)\n'
        '  unset(_CMAKE_TOOLCHAIN_PREFIX)\n' + prefix + '\n'
        '  if(NOT "${_CMAKE_TOOLCHAIN_PREFIX}" STREQUAL "${expected}")\n'
        '    message(FATAL_ERROR "Wrong prefix for ${COMPILER_BASENAME}")\n'
        '  endif()\nendfunction()\n'
        'check(x86_64-linux-gnu-gfortran-14 x86_64-linux-gnu-)\n'
        'check(aarch64-linux-gnu-gfortran-14.2 aarch64-linux-gnu-)\n'
        'check(powerpc-linux-gfortran-14.2.0 powerpc-linux-)\n'
        'check(i686-w64-mingw32-gfortran-14.exe i686-w64-mingw32-)\n'
        'check(arm-none-eabi-gfortran arm-none-eabi-)\n'
        'check(gfortran-14 "")\ncheck(gfortran "")\n'
        'check(gfortran-14.2.0 "")\ncheck(flang-20 "")\n'
        'check(arm-none-eabi-gfortran-beta "")\n'
        'set(lang Fortran)\n'
        'set(CMAKE_Fortran_COMPILER_ARG1 [=[--wrapper-option "SDK path/with spaces" -v]=])\n'
        + args +
        'list(LENGTH CMAKE_Fortran_COMPILER_ID_ARG1 count)\n'
        'list(GET CMAKE_Fortran_COMPILER_ID_ARG1 1 arg)\n'
        'if(NOT count EQUAL 3 OR NOT arg STREQUAL "SDK path/with spaces")\n'
        '  message(FATAL_ERROR "Lost quoted compiler argument")\n'
        'endif()\n'
    )
    subprocess.run(["cmake", "-P", str(script)], check=True)

print("Fortran compiler detection: 11 policy checks passed")
