#!/usr/bin/env python3
"""Source-contract guard for native compiler-rt runtime architecture selection."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
script = (root / "scripts/bootstrap-native-clang.bash").read_text(encoding="utf-8")
assert "LLVM_TARGETS_TO_BUILD='AArch64;X86;PowerPC'" in script
assert "darwin_runtime_native_arch_only=OFF" in script
assert "darwin_runtime_native_arch_only=ON" in script
assert "-DCOMPILER_RT_DARWIN_NATIVE_ARCH_ONLY=ON" in script
runtime_args = next(line.strip() for line in script.splitlines()
                    if line.strip().startswith("darwin_runtimes_cmake_args="))
runtime_prefix = 'darwin_runtimes_cmake_args="$darwin_external_cmake_args'
assert runtime_args.startswith((runtime_prefix + '"', runtime_prefix + ';')), (
    "runtime CMake options must inherit the native Darwin toolchain arguments"
)
assert '"-DBUILTINS_CMAKE_ARGS=$darwin_external_cmake_args;-DCOMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins"' in script
assert '"-DRUNTIMES_CMAKE_ARGS=$darwin_runtimes_cmake_args"' in script
assert "COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY=$darwin_runtime_native_arch_only" in script
assert "scripts/tests/compiler_rt_archive_abi.py" in script
assert '--required-arch "$darwin_cmake_arch"' in script

darwin_utils = root / (
    "toolchains/llvm-project/compiler-rt/cmake/Modules/"
    "CompilerRTDarwinUtils.cmake"
)
if not darwin_utils.is_file():
    darwin_utils = root / (
        "llvm-project/compiler-rt/cmake/Modules/CompilerRTDarwinUtils.cmake"
    )
# Fast policy CI checks out QEMU without submodules. The native LLVM
# workflow checks the pinned CMake file after fetching the LLVM gitlink.
if darwin_utils.is_file():
    cmake = darwin_utils.read_text(encoding="utf-8")
    assert "lipo_flags -arch ${LIB_ARCH}" in cmake
    assert "lipo_flags -arch ${arch} " not in cmake
assert "COMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins" in script
assert "compiler-rt builtins lack required arm64 compatibility slice" in script
assert "BOOTSTRAP_SCHEMA=15" in script
assert "darwin_cmake_arch=arm64e" in script
assert "darwin_cmake_arch=arm64" in script
assert "darwin_cmake_arch=x86_64" in script
assert "--target=i686-w64-windows-gnu" in script, (
    "X86 cross-target support must remain usable independently of the macOS host ABI"
)
print("Native Darwin compiler-rt builtins/runtime ABI isolation: verified")
