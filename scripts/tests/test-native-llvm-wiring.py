#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from pathlib import Path
import ctypes
import os
import shutil
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
config = (ROOT / 'scripts/whp-config/config.py').read_text(encoding='utf-8')
build = (ROOT / 'build.sh').read_text(encoding='utf-8')
builder = (ROOT / 'builder.bash').read_text(encoding='utf-8')
bootstrap = (ROOT / 'scripts/bootstrap-native-clang.bash').read_text(encoding='utf-8')
i386_bootstrap = (ROOT / 'scripts/bootstrap-i386-clang.bash').read_text(encoding='utf-8')
powerpc_bootstrap = (ROOT / 'scripts/bootstrap-powerpc-clang-base.bash').read_text(encoding='utf-8')
inventory = (ROOT / 'scripts/whp-build/shell-inventory.bash').read_text(encoding='utf-8')
macos_builder = (ROOT / 'scripts/macos-builder.bash').read_text(encoding='utf-8')
macos_workflow = (ROOT / '.github/workflows/native-llvm-macos.yml').read_text(encoding='utf-8')
disas_objdump = (ROOT / 'scripts/disas-objdump.pl').read_text(encoding='utf-8')

# Syntax is the first guard. Keep the public POSIX entry parseable by /bin/sh,
# and require every Bash implementation touched by this lane to parse before
# semantic/string-contract assertions are evaluated.
subprocess.run(['sh', '-n', str(ROOT / 'build.sh')], check=True)
for bash_path in (
    ROOT / 'builder.bash',
    ROOT / 'scripts/bootstrap-native-clang.bash',
    ROOT / 'scripts/bootstrap-i386-clang.bash',
    ROOT / 'scripts/bootstrap-powerpc-clang-base.bash',
):
    subprocess.run(['bash', '-n', str(bash_path)], check=True)

assert "Option('BOOTSTRAP_NATIVE_LLVM', 'Host features'" in config
assert "Option('NATIVE_LLVM_CXX_STANDARD', 'Host features'" in config
assert "Option('NATIVE_LLVM_PCH', 'Host features', 'Native LLVM precompiled headers'," in config
assert "'auto', ('auto', 'y', 'n'), 'Native LLVM bootstrap')" in config
assert 'scripts/bootstrap-native-clang.sh' in build
wrapper = (ROOT / 'scripts/bootstrap-native-clang.sh').read_text(encoding='utf-8')
assert 'llvm-nm llvm-objcopy' in wrapper
assert 'llvm-objdump llvm-readelf llvm-strip' in wrapper
assert 'native LLVM bootstrap did not provide llvm-lipo' in wrapper
assert 'CC="$NATIVE_LLVM_DIR/bin/clang"' in build
assert 'CXX="$NATIVE_LLVM_DIR/bin/clang++"' in build
assert 'AR="${AR:-$NATIVE_LLVM_DIR/bin/llvm-ar}"' in build
assert 'RANLIB="${RANLIB:-$NATIVE_LLVM_DIR/bin/llvm-ranlib}"' in build
configure = (ROOT / 'configure').read_text(encoding='utf-8')
assert 'ranlib="${RANLIB-${cross_prefix}ranlib}"' in configure
assert 'echo "ranlib = [$(meson_quote $ranlib)]" >> $cross' in configure
assert 'preserve_env RANLIB' in configure
assert 'native LLVM toolchain drifted before QEMU configure' not in build
assert '"RANLIB:$NATIVE_LLVM_DIR/bin/llvm-ranlib"' not in build
assert '"AR:$NATIVE_LLVM_DIR/bin/llvm-ar"' not in build
assert 'whp_archive_toolchain_smoke "$CC" "$AR" "$RANLIB" "$BUILD_DIR" "$NM"' in build
assert 'WHP_ARCHIVE_TOOL_SIGNATURE="$AR|$RANLIB|$NM"' in build
assert 'whp_archive_tool_signature_now="$AR|$RANLIB|$NM"' in build
capability_index = build.index('whp_archive_tool_signature_now="$AR|$RANLIB|$NM"')
portable_index = build.index('portable_core()')
libisofs_index = build.index('BOOTSTRAP_LIBISOFS=${BOOTSTRAP_LIBISOFS:-auto}')
shell_probe_index = build.index('WHP orchestration shell: %s')
assert portable_index < capability_index < libisofs_index < shell_probe_index
assert 'NM="${NM:-$NATIVE_LLVM_DIR/bin/llvm-nm}"' in build
assert 'OBJCOPY="$NATIVE_LLVM_DIR/bin/llvm-objcopy"' in build
assert 'OBJDUMP="$NATIVE_LLVM_DIR/bin/llvm-objdump"' in build
assert 'READELF="$NATIVE_LLVM_DIR/bin/llvm-readelf"' in build
assert 'STRIP="$NATIVE_LLVM_DIR/bin/llvm-strip"' in build
assert 'LIPO="$NATIVE_LLVM_DIR/bin/llvm-lipo"' in build
assert 'OBJC="$NATIVE_LLVM_DIR/bin/clang"' in build
assert 'OBJCOPY OBJDUMP READELF STRIP OBJC PATH' in build
assert 'export LD LIPO NATIVE_LLVM_LDFLAG LDFLAGS' in build
assert '$ENV{"OBJDUMP"} || "objdump"' in disas_objdump
assert 'LD="$NATIVE_LLVM_DIR/bin/ld64.lld"' in build
assert 'NATIVE_LLVM_LDFLAG=-fuse-ld=lld' in build
assert 'LDFLAGS="${LDFLAGS:+$LDFLAGS }--ld-path=$LD"' in build
assert '-DCLANG_DEFAULT_LINKER=' in bootstrap
assert 'CLANG_DEFAULT_LINKER=' in bootstrap
assert '"--ld-path=$LD"' in macos_builder
assert 'toolchains/llvm-project' in bootstrap
# Firmware LLVM variants must not accept cached cross-linker ABI choices.
for source in (i386_bootstrap, powerpc_bootstrap):
    for kind in ('EXE', 'SHARED', 'MODULE', 'STATIC'):
        assert f'-DCMAKE_{kind}_LINKER_FLAGS_RELEASE=' in source
        assert f'-DCMAKE_{kind}_LINKER_FLAGS=' in source
    for lang in ('C', 'CXX', 'ASM'):
        assert f'-UCMAKE_{lang}_COMPILER_TARGET' in source
    assert 'unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD' in source
    assert 'unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES' in source
assert 'case "${WHP_MACOS_ARCH:-auto}" in' in i386_bootstrap
assert 'arm64|arm64e|x86_64) i386_host_arch="$WHP_MACOS_ARCH"' in i386_bootstrap
assert '"-DCMAKE_OSX_ARCHITECTURES=$i386_host_arch"' in i386_bootstrap
assert 'git clone' not in bootstrap
assert "llvm_enable_projects='clang;lld'" in bootstrap
assert "llvm_distribution_components='clang;clang-resource-headers;lld;llvm-ar;llvm-ranlib;llvm-lib;llvm-dlltool;llvm-rc;llvm-windres;llvm-nm;llvm-objcopy;llvm-objdump;llvm-strip;llvm-readobj;llvm-readelf;llvm-config;llvm-tblgen;llvm-headers;llvm-libraries;cmake-exports'" in bootstrap
assert 'llvm_distribution_components="${llvm_distribution_components};llvm-otool;llvm-lipo;llvm-libtool-darwin;LTO;builtins;runtimes"' in bootstrap
assert 'for required_tool in llvm-otool llvm-lipo llvm-libtool-darwin ld64.lld; do' in bootstrap
assert '"$prefix/bin/llvm-otool" --version >/dev/null 2>&1 || {' in bootstrap
# Keep llvm-objdump primary; the otool-style interface comes from its symlink.
assert 'llvm-objdump;llvm-strip' in bootstrap
assert '"-DLLVM_ENABLE_PROJECTS=$llvm_enable_projects"' in bootstrap
assert 'for required_tool in clang clang++ ld.lld lld-link llvm-ar llvm-ranlib' in bootstrap
assert 'llvm-nm llvm-objcopy llvm-objdump llvm-strip' in bootstrap
assert 'llvm-readobj llvm-readelf llvm-config llvm-tblgen' in bootstrap
assert 'llvm-lib llvm-dlltool llvm-rc llvm-windres' in bootstrap
assert 'windows_cross_target_usable()' in bootstrap
assert '--target=i686-w64-windows-gnu' in bootstrap
assert '--target=x86_64-w64-windows-gnu' in bootstrap
assert '"$prefix/bin/lld-link" /machine:x64' in bootstrap
assert '"$prefix/bin/ld.lld" -m i386pep' in bootstrap
assert 'native_llvm_validation_error tool "missing required tool: $required_tool"' in bootstrap
assert 'clang;clang-resource-headers' in bootstrap
assert "LLVM_TARGETS_TO_BUILD='AArch64;X86;PowerPC'" in bootstrap
assert "LLD_ENABLE_BACKENDS='ELF;COFF;MinGW;MachO'" in bootstrap
assert '"-DLLVM_TARGETS_TO_BUILD=$LLVM_TARGETS_TO_BUILD"' in bootstrap
# Native LLVM must ignore a stale CMakeCache LLVM_TARGET_ARCH from a previous host.
assert '-DLLVM_TARGET_ARCH=host' in bootstrap
assert 'LLVM_TARGET_ARCH=host' in bootstrap
assert '"-DLLVM_HOST_TRIPLE=$llvm_host_triple"' in bootstrap
assert '"-DLLD_ENABLE_BACKENDS=$LLD_ENABLE_BACKENDS"' in bootstrap
assert 'for target in aarch64 x86 ppc32; do' in bootstrap
assert 'missing required LLVM target backend: $target' in bootstrap
assert 'WHP_SHARED_LLVM_DIR="$NATIVE_LLVM_DIR"' in build
assert 'bootstrap-native-clang.sh' in inventory

# Native LLVM promotes only QEMU artifact CC/CXX. The public POSIX wrapper
# and the host-tool preparation stage give *_FOR_BUILD independent native
# defaults, preserving explicit overrides without a late fix-up in builder.
wrapper_stage = (ROOT / 'builder.sh').read_text(encoding='utf-8')
prepare_stage = (ROOT / 'scripts/whp-build/prepare-build.bash').read_text(
    encoding='utf-8')
assert 'CC_FOR_BUILD=${CC_FOR_BUILD:-cc}' in wrapper_stage
assert 'CXX_FOR_BUILD=${CXX_FOR_BUILD:-c++}' in wrapper_stage
assert 'export CC_FOR_BUILD="${CC_FOR_BUILD:-cc}"' in prepare_stage
assert 'export CXX_FOR_BUILD="${CXX_FOR_BUILD:-c++}"' in prepare_stage
assert 'export OBJC_FOR_BUILD="${OBJC_FOR_BUILD:-$CC_FOR_BUILD}"' in prepare_stage
assert 'native_llvm_build_compiler_reset' not in builder
assert 'cc_for_build_was_set' not in builder
assert builder.index('whp_prepare_build "$@"') < \
    builder.index('whp_prepare_seabios_grub_sources')

# The public build entry selects one Ninja for the whole host build. Native LLVM
# must consume that same executable instead of independently searching PATH,
# because CMake's generator is part of the bootstrap producer/consumer boundary.
assert 'ninja_cmd="${NINJA_CMD:-${NINJA:-ninja}}"' in bootstrap
assert '"-DCMAKE_MAKE_PROGRAM=$ninja_cmd"' in bootstrap
assert 'WHP native LLVM Ninja:' in bootstrap

# The LLVM bootstrap language level is user-selectable but must be explicit and
# cache-identifying. C++26 probes both the final spelling and Clang's c++2c
# spelling so the bootstrap can work across compiler transition releases.
assert 'LLVM_CXX_STANDARD="${NATIVE_LLVM_CXX_STANDARD:-23}"' in bootstrap
assert 'compiler_supports_cxx_standard()' in bootstrap
assert 'minimum_cplusplus=202302' in bootstrap
assert '#include <vector>' in bootstrap
assert '#include <memory>' in bootstrap
assert 'std::is_same_v<std::vector<int>::value_type, int>' in bootstrap
# LLVM's standalone entry must not trust an inherited CXX_FOR_BUILD as
# already validated: rerun the native seed admission probe before CMake.
assert 'bootstrap_cxx="$(WHP_CXX_SEED="$CXX_FOR_BUILD"' in bootstrap
assert 'standards=(c++26 c++2c)' in bootstrap
assert '"-DCMAKE_CXX_STANDARD=$LLVM_CXX_STANDARD"' in bootstrap
assert '    -DCMAKE_C_FLAGS=\n' in bootstrap
assert '    -DCMAKE_CXX_FLAGS=\n' in bootstrap
assert 'CMAKE_C_FLAGS=\nCMAKE_CXX_FLAGS=\n' in bootstrap
assert '-DCMAKE_CXX_STANDARD_REQUIRED=ON' in bootstrap
assert 'CMAKE_CXX_STANDARD=$LLVM_CXX_STANDARD' in bootstrap
assert 'CMAKE_CXX_STANDARD_REQUIRED=ON' in bootstrap
assert 'LLVM_PCH="${NATIVE_LLVM_PCH:-auto}"' in bootstrap
assert 'cmake_disable_precompile_headers=ON' in bootstrap
assert 'cmake_disable_precompile_headers=OFF' in bootstrap
assert '"-DCMAKE_DISABLE_PRECOMPILE_HEADERS=$cmake_disable_precompile_headers"' in bootstrap
assert 'CMAKE_DISABLE_PRECOMPILE_HEADERS=$cmake_disable_precompile_headers' in bootstrap
assert 'WHP native LLVM precompiled headers:' in bootstrap

# The public build exports menu choices as shell integers. 'auto' must remain
# unset so the native LLVM bootstrap can resolve the host compiler and cache
# itself; saved y/n must continue to mean explicit on/off.
assert "    'NATIVE_LLVM_PCH',\n" in config
assert 'NATIVE_LLVM_PCH|Host features|Native LLVM precompiled headers|choice|auto|auto,y,n|Native LLVM bootstrap' in (
    ROOT / 'scripts/whp-config/menu-options.def'
).read_text(encoding='utf-8')
with tempfile.TemporaryDirectory() as temporary:
    pch_config = Path(temporary) / '.whpconfig'
    for selected, expected in (('auto', None), ('y', "NATIVE_LLVM_PCH='1'"),
                               ('n', "NATIVE_LLVM_PCH='0'")):
        pch_config.write_text(
            'WHP_CONFIG_VERSION=3\nNATIVE_LLVM_PCH=' + selected + '\n',
            encoding='utf-8',
        )
        env = os.environ.copy()
        env.pop('NATIVE_LLVM_PCH', None)
        result = subprocess.run(
            ['python3', str(ROOT / 'scripts/whp-config/config.py'),
             '--shell', str(pch_config)],
            env=env, text=True, capture_output=True, check=True,
        )
        if expected is None:
            assert 'NATIVE_LLVM_PCH=' not in result.stdout
        else:
            assert expected in result.stdout, (selected, result.stdout)
assert "NATIVE_LLVM_CXX_STANDARD: '26'" in macos_workflow
assert "WHP native LLVM C++ standard: C++26" in macos_workflow
assert "grep -Fxq 'CMAKE_CXX_STANDARD=26' \"$marker\"" in macos_workflow
assert "grep -Fxq 'CMAKE_CXX_STANDARD_REQUIRED=ON' \"$marker\"" in macos_workflow
assert "grep -Fxq 'BOOTSTRAP_SCHEMA=15' \"$marker\"" in macos_workflow

# Darwin Clang passes -lto_library <InstalledDir>/../lib/libLTO.dylib to ld64
# when LTO is active. A Clang-only distribution therefore creates a producer /
# consumer mismatch: WHP Clang emits current LLVM bitcode but the linker cannot
# load a matching reader. The same Darwin distribution also owns compiler-rt,
# so keep LTO and both runtime umbrella components in one exact platform policy.
assert 'llvm_distribution_components="${llvm_distribution_components};llvm-otool;llvm-lipo;llvm-libtool-darwin;LTO;builtins;runtimes"' in bootstrap
assert 'LLVM_DISTRIBUTION_COMPONENTS=$llvm_distribution_components' in bootstrap
assert '[[ -f "$prefix/lib/libLTO.dylib" ]] || {' in bootstrap

# A Darwin Clang driver accepts -fsanitize=undefined even when its matching
# compiler-rt runtime was never built or installed. Native macOS toolchains must
# therefore build compiler-rt with the just-built Clang, generate the runtimes
# graph, distribute both builtins and runtimes, and prove the installed driver
# can link an actual UBSan executable. Linux keeps its existing no-runtimes
# profile unless it is deliberately opted in later.
assert 'llvm_enable_runtimes=compiler-rt' in bootstrap
assert 'llvm_include_runtimes=ON' in bootstrap
assert '"-DLLVM_ENABLE_RUNTIMES=$llvm_enable_runtimes"' in bootstrap
assert '"-DLLVM_INCLUDE_RUNTIMES=$llvm_include_runtimes"' in bootstrap
assert 'LLVM_ENABLE_RUNTIMES=$llvm_enable_runtimes' in bootstrap
assert '-fsanitize=undefined' in bootstrap
assert '-fsanitize=undefined' in macos_workflow
assert 'BOOTSTRAP_SCHEMA=15' in bootstrap
assert 'darwin_arm64e_compat_builtins=ON' in bootstrap
assert 'compiler-rt builtins lack required arm64 compatibility slice' in bootstrap
assert 'installed Clang failed ARM64 compatibility builtins link' in bootstrap

# LLVM configures builtins and runtimes as separate ExternalProjects on Darwin.
# The parent CMAKE_OSX_SYSROOT is not a strong enough contract for every lane:
# Objective-C runtime links must carry the same SDK, architecture, and minimum
# OS version into both sub-builds. The installed toolchain must then prove that
# the selected Darwin linker can resolve libobjc and Cocoa before it is cached
# or published.
assert 'darwin_external_cmake_args=' in bootstrap
assert 'darwin_runtimes_cmake_args=' in bootstrap
assert '-DCMAKE_OSX_SYSROOT=$sdkroot' in bootstrap
assert '-DCMAKE_OSX_ARCHITECTURES=$darwin_cmake_arch' in bootstrap
assert '-DCMAKE_OSX_DEPLOYMENT_TARGET=$deployment_target' in bootstrap
assert '"-DRUNTIMES_CMAKE_ARGS=$darwin_runtimes_cmake_args"' in bootstrap
assert '"-DBUILTINS_CMAKE_ARGS=$darwin_external_cmake_args;-DCOMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins"' in bootstrap
assert '"${cmake_darwin_runtime_args[@]}"' in bootstrap
assert '-fobjc-link-runtime' in bootstrap
assert '-x objective-c' in bootstrap
assert '-framework Cocoa' in bootstrap
assert 'cannot link Objective-C against SDK' in bootstrap

# Clang can emit ld64-1250 class-message stubs such as
# _objc_msgSendClass$new$_OBJC_CLASS_$_NSTextField. The pinned WHP ld64.lld
# currently synthesizes only the older _objc_msgSend$selector family. Disable
# only the unsupported class-selector optimization when this exact native LLD
# pairing is active; Apple ld and non-native compiler paths must stay unchanged.
assert '${NATIVE_LLVM_LDFLAG:-}' in macos_builder
assert '"${LD:-}" == "$NATIVE_LLVM_DIR/bin/ld64.lld"' in macos_builder
assert 'whp_append_flag OBJCFLAGS "-fno-objc-msgsend-class-selector-stubs"' in macos_builder

# Input-prefetch worker flags cannot be global configure LDFLAGS.
# Even a successful standalone ld64.lld link does not establish compatibility
# with CMake, compiler-rt and QEMU's other probe links.
assert 'whp_native_lld_accepts_read_workers' not in macos_builder
assert 'whp_append_flag LDFLAGS "-Wl,--read-workers=' not in macos_builder
assert 'global LDFLAGS during QEMU configure' in macos_builder
assert 'NATIVE_LLVM_READ_WORKERS is ignored' in macos_builder
assert 'if [[ "$native_macho_lld" == 0 ]]; then' in macos_builder
assert 'whp_append_flag LDFLAGS "-Wl,-dead_strip"' in macos_builder

# Retain the proven Mach-O LLD selection and native executable probe without
# inserting optional flag values into any CMake linker-flag cache category.
assert 'bootstrap_lld_link_probe()' in bootstrap
assert 'if bootstrap_lld_link_probe;' in bootstrap
assert '--read-workers' not in bootstrap
assert '[[ ! -s "$probe_output" || ! -x "$probe_output" ]]' in bootstrap
assert 'bootstrap_linker_args=()' in bootstrap
assert 'whp_bootstrap_arm64e_lld_auth_probe()' in bootstrap
assert '"$bootstrap_lld_arch_ok" == 1' in bootstrap
assert '-x "$TOOLCHAIN_DIR/bin/ld64.lld"' in bootstrap
assert 'PATH="$TOOLCHAIN_DIR/bin:$PATH"' in bootstrap
assert '"$bootstrap_cxx" -arch "$darwin_cmake_arch" -fuse-ld=lld' in bootstrap
assert '-DLLVM_USE_LINKER=lld' in bootstrap
assert 'bootstrap_lld_link_flags' not in bootstrap
for kind in ('EXE', 'SHARED', 'MODULE', 'STATIC'):
    assert f'-DCMAKE_{kind}_LINKER_FLAGS=' in bootstrap
    assert f'-DCMAKE_{kind}_LINKER_FLAGS_RELEASE=' in bootstrap
assert '"${bootstrap_linker_args[@]}"' in bootstrap
assert 'WHP native LLVM bootstrap linker:' in bootstrap
assert 'local clang_link_driver=("$prefix/bin/clang")' in bootstrap
# A native macOS toolchain can use the Apple linker even if Mach-O LLD
# cannot yet link a new SDK's UBSan / Objective-C framework relocations.
# LLD is still installed and independently probed for explicit use.
usable_section = bootstrap.split('\nusable()\n{', 1)[1].split(
    '\n}\n\nverify_asan_when_requested()', 1)[0]
assert 'clang_link_driver+=(-fuse-ld=lld)' not in usable_section
assert 'local clang_link_driver=("$prefix/bin/clang")' in usable_section
assert 'native_llvm_validation_error tool "missing required tool: $required_tool"' in usable_section
assert 'bootstrap_linker_name="$TOOLCHAIN_DIR/bin/ld64.lld"' in bootstrap
assert '"${clang_link_driver[@]}" -arch "$darwin_cmake_arch"' in bootstrap
assert 'linker_driver_args' not in bootstrap

# The public build entry owns platform detection. Native LLVM consumes the same
# normalized OS/kernel/architecture identity instead of making an independent
# platform decision that can drift from QEMU's wrapper selection.
for host_os in ('macos', 'linux', 'windows'):
    assert f'WHP_HOST_OS={host_os}' in build
assert 'export WHP_HOST_OS WHP_HOST_KERNEL WHP_HOST_ARCH' in build
assert 'host_os="${WHP_HOST_OS:-}"' in bootstrap
assert 'HOST_OS=$host_os' in bootstrap
assert 'HOST_KERNEL=$host_kernel' in bootstrap
assert 'HOST_ARCH=$host_arch' in bootstrap

# Standalone LLVM validates the public build host snapshot against a trusted
# uname, not against whichever executable a cross-tool PATH happens to expose.
identity_block = bootstrap.split(
    '# WHP_NATIVE_LLVM_HOST_IDENTITY_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_HOST_IDENTITY_END\n', 1)[0]
reference = next(
    (p for p in ('/usr/bin/uname', '/bin/uname')
     if os.path.isfile(p) and os.access(p, os.X_OK)), None,
)
assert reference, 'native LLVM requires a system uname'
kernel = subprocess.check_output([reference, '-s'], text=True).strip()
machine = subprocess.check_output([reference, '-m'], text=True).strip()
native_os = {
    'Darwin': 'macos', 'Linux': 'linux', 'FreeBSD': 'freebsd',
    'NetBSD': 'netbsd', 'OpenBSD': 'openbsd', 'DragonFly': 'dragonfly',
    'SunOS': 'solaris', 'Haiku': 'haiku',
}.get(kernel, 'other')
with tempfile.TemporaryDirectory(prefix='whp-llvm-host-identity-') as scratch:
    fake_uname = Path(scratch) / 'uname'
    fake_uname.write_text(
        '#!/bin/sh\nprintf "PoisonedKernel\\n"\n', encoding='utf-8',
    )
    fake_uname.chmod(0o700)
    for snapshot, accepted in (
        ({}, True),
        ({'WHP_HOST_OS': native_os, 'WHP_HOST_KERNEL': kernel,
          'WHP_HOST_ARCH': machine}, True),
        ({'WHP_HOST_OS': 'poisoned'}, False),
        ({'WHP_HOST_KERNEL': 'PoisonedKernel'}, False),
        ({'WHP_HOST_ARCH': 'PoisonedMachine'}, False),
        ({'WHP_HOST_OS': native_os, 'WHP_HOST_KERNEL': 'PoisonedKernel'}, False),
        ({'WHP_UNAME_SEED': str(fake_uname)}, False),
    ):
        env = os.environ.copy()
        for key in ('WHP_HOST_OS', 'WHP_HOST_KERNEL', 'WHP_HOST_ARCH',
                    'WHP_UNAME_SEED'):
            env.pop(key, None)
        env['PATH'] = scratch + os.pathsep + env.get('PATH', '')
        env['SOURCE_DIR'] = str(ROOT)
        env.update(snapshot)
        outcome = subprocess.run(
            ['bash', '-c', 'set -euo pipefail\n' + identity_block +
             'printf "%s|%s|%s\\n" "$host_os" "$host_kernel" "$host_arch"\n'],
            env=env, capture_output=True, text=True,
        )
        if accepted:
            assert outcome.returncode == 0, (snapshot, outcome.stderr)
            assert outcome.stdout.strip() == f'{native_os}|{kernel}|{machine}'
        else:
            assert outcome.returncode != 0, snapshot
            assert ('error: stale native LLVM host' in outcome.stderr or
                    'error: selected uname disagrees' in outcome.stderr), (
                snapshot, outcome.stderr)

# Apple Silicon uses aarch64 as the backend architecture; arm64e is a
# Mach-O ABI choice. The host triple may contain the Darwin kernel version,
# while Clang's default target must be versioned macOS, not iOS/iPadOS.
assert 'host_tag=aarch64' in bootstrap
assert 'darwin_cmake_arch=arm64' in bootstrap
assert "arm64|aarch64) printf 'aarch64\\n'" in bootstrap
assert 'canonical_native_target_triple()' in bootstrap
assert 'llvm_host_triple="$bootstrap_cc_target_canonical"' in bootstrap
assert 'macos_native_triple' in bootstrap
assert 'host_product_version="$(macos_system_product_version)"' in bootstrap
assert 'llvm_default_target_triple="$llvm_host_triple"' in bootstrap
assert '-DLLVM_MACOS_EXPLICIT_DEFAULT_TRIPLE=ON' in bootstrap
assert '"-DCMAKE_OSX_ARCHITECTURES=$darwin_cmake_arch"' in bootstrap
assert '"-DLLVM_HOST_TRIPLE=$llvm_host_triple"' in bootstrap
assert '"-DLLVM_DEFAULT_TARGET_TRIPLE=$llvm_default_target_triple"' in bootstrap
assert 'LLVM_HOST_TRIPLE=$llvm_host_triple' in bootstrap
assert 'LLVM_DEFAULT_TARGET_TRIPLE=$llvm_default_target_triple' in bootstrap
assert 'BOOTSTRAP_CC_TARGET_TRIPLE_CANONICAL=$bootstrap_cc_target_canonical' in bootstrap
assert 'BOOTSTRAP_CXX_TARGET_TRIPLE_CANONICAL=$bootstrap_cxx_target_canonical' in bootstrap
assert 'expected_target_abi="$(native_target_abi_key "$llvm_default_target_triple")"' in bootstrap
assert bootstrap.count('target_abi="$(native_target_abi_key "$target" 2>/dev/null || true)"') >= 2
assert bootstrap.count('"$target_abi" == "$expected_target_abi"') >= 2

# A cached compiler must exercise the frontend, resource headers, IR verifier,
# and backend before reuse. --version alone cannot detect mixed LLVM objects
# such as a verifier that rejects an attribute emitted by matching Clang.
assert '"$prefix/bin/clang" -x c -c - -o /dev/null' in bootstrap
assert '#include <stddef.h>' in bootstrap
assert '#include <stdarg.h>' in bootstrap
assert '-fno-omit-frame-pointer -momit-leaf-frame-pointer' in bootstrap
assert '"$prefix/bin/clang++" -x c++ -c - -o /dev/null' in bootstrap

# Native ABI identity is more than the CPU name. On macOS, follow LLVM's
# ARCH-VENDOR-OS[-ENV] boundary: `apple` must be the vendor field and the OS
# field must be Darwin/macOS. A loose `*-apple-darwin*` substring would accept
# malformed triples such as arm64-unknown-apple-darwin.
assert 'native_installed_target_matches_host "$target"' in bootstrap
assert "IFS='-' read -r arch target_vendor target_os _ <<< \"$target\"" in bootstrap
assert '[[ "$target_vendor" == apple ]] || return 1' in bootstrap
assert '[[ "$target" == "$arch-$target_vendor-$target_os" ]] || return 1' in bootstrap
assert '[[ "$target_os" =~ ^(darwin|macosx|macos)' in bootstrap
assert 'native_target_abi_key()' in bootstrap
assert 'source "$SCRIPT_DIR/whp-build/macos-target-abi.bash"' in bootstrap
assert 'bootstrap_cc_abi="$(native_target_abi_key "$bootstrap_cc_target_canonical")"' in bootstrap
assert 'bootstrap_cxx_abi="$(native_target_abi_key "$bootstrap_cxx_target_canonical")"' in bootstrap
# Darwin seed default versions are not system identity; both C and C++
# must still pass native SDK, LP64 and link probes.
assert 'if [[ "$bootstrap_cc_abi" == "$bootstrap_cxx_abi" ]]; then' in bootstrap
assert 'bootstrap_seed_abis_match=1' in bootstrap
assert 'if [[ "$bootstrap_seed_abis_match" != 1 ]]; then' in bootstrap
assert 'elif [[ "$host_os" == macos ]]; then\n    bootstrap_seed_abis_match=1' in bootstrap
assert 'native LLVM bootstrap C and C++ compiler target triples differ' in bootstrap
assert bootstrap.index('native LLVM bootstrap C and C++ compiler target triples differ') < bootstrap.index('llvm_host_triple="$bootstrap_cc_target_canonical"')
assert bootstrap.index('macos_native_triple') < bootstrap.index('whp_git_submodule_prepare "$SOURCE_DIR" "$LLVM_SUBMODULE_PATH"')

for loose_match in ('*-apple-darwin*', '*-apple-macos*', '*-apple-macosx*'):
    assert loose_match not in bootstrap
assert 'linux_target_abi_key "$target"' in bootstrap
assert '*x32|*ilp32*' in bootstrap

# Evaluate the actual shell matcher so a broad prefix check cannot silently
# re-admit simulator, Catalyst, or malformed Darwin targets.
def extract_bootstrap_function(name):
    start = bootstrap.index(f'{name}()\n{{')
    end = bootstrap.index('\n}\n', start) + len('\n}\n')
    return bootstrap[start:end]

target_probe = '\n'.join([
    'set -euo pipefail',
    'host_os=macos',
    'host_tag=aarch64',
    extract_bootstrap_function('canonical_native_arch'),
    extract_bootstrap_function('native_target_matches_host'),
    'if native_target_matches_host "$1"; then echo accept; else echo reject; fi',
])
for target in (
    'arm64-apple-darwin25.0.0',
    'aarch64-apple-macos26.0',
    'aarch64-apple-macosx15.6',
    'aarch64-apple-darwin',
):
    result = subprocess.run(['bash', '-c', target_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'accept', (target, result.stderr)
for target in (
    'aarch64-apple-ios19.0',
    'aarch64-apple-tvos26.0',
    'aarch64-apple-watchos11',
    'aarch64-apple-xros2',
    'aarch64-apple-driverkit25',
    'aarch64-apple-darwin25-simulator',
    'aarch64-apple-darwin25-macabi',
    'aarch64-apple-darwin25-unknown',
    'aarch64-unknown-apple-darwin25',
    'aarch64-apple-macosgarbage',
    'arm64-apple-darwinX',
):
    result = subprocess.run(['bash', '-c', target_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'reject', (target, result.stderr)

# The Linux guard must accept vendor aliases without accidentally allowing
# x32/ILP32 compilers to emit the wrong native pointer-width ABI.
linux_probe = '\n'.join([
    'set -euo pipefail',
    'host_os=linux',
    'host_tag=x86_64',
    extract_bootstrap_function('canonical_native_arch'),
    extract_bootstrap_function('linux_target_abi_key'),
    extract_bootstrap_function('native_target_matches_host'),
    'if native_target_matches_host "$1"; then echo accept; else echo reject; fi',
])
for target in ('x86_64-pc-linux-gnu', 'amd64-linux-gnu',
               'x86_64-unknown-linux-musl'):
    result = subprocess.run(['bash', '-c', linux_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'accept', (target, result.stderr)
for target in ('x86_64-unknown-linux-gnux32', 'x86_64-linux-muslx32',
               'x86_64-unknown-linux-gnu_ilp32',
               'x86_64-unknown-linux-gnu-extra', 'i686-linux-gnu'):
    result = subprocess.run(['bash', '-c', linux_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'reject', (target, result.stderr)

arm_linux_probe = linux_probe.replace('host_tag=x86_64', 'host_tag=aarch64')
for target in ('aarch64-unknown-linux-gnu', 'arm64-linux-musl'):
    result = subprocess.run(['bash', '-c', arm_linux_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'accept', (target, result.stderr)
for target in ('aarch64-unknown-linux-gnu_ilp32', 'aarch64-linux-gnuilp32'):
    result = subprocess.run(['bash', '-c', arm_linux_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'reject', (target, result.stderr)

# Triple metadata is insufficient if a compiler wrapper silently injects
# -mx32 or an ILP32 ABI flag. Exercise the actual C/C++ LP64 compile probe
# using a host compiler when one is available, without producing binaries.
lp64_probe = extract_bootstrap_function('native_bootstrap_lp64_probe')
assert 'sizeof(void *) == 8 && sizeof(long) == 8' in lp64_probe
assert 'native_bootstrap_lp64_probe "$bootstrap_cc" c' in bootstrap
assert 'native_bootstrap_lp64_probe "$bootstrap_cxx" c++' in bootstrap
if ctypes.sizeof(ctypes.c_void_p) == 8:
    for compiler, language in (('gcc', 'c'), ('g++', 'c++')):
        if shutil.which(compiler):
            result = subprocess.run(
                ['bash', '-c', lp64_probe + '\nnative_bootstrap_lp64_probe "$1" "$2"',
                 '--', compiler, language],
                capture_output=True, text=True)
            assert result.returncode == 0, (compiler, result.stderr)
    if shutil.which('gcc'):
        source = ('typedef char check[(sizeof(void *) == 8 && '
                  'sizeof(long) == 8) ? 1 : -1];\n')
        x32 = subprocess.run(['gcc', '-mx32', '-x', 'c', '-fsyntax-only', '-'],
                             input=source, capture_output=True, text=True)
        if x32.returncode != 0 and 'size of array' in x32.stderr:
            wrapped = lp64_probe + ('\nwhp_x32() { gcc -mx32 "$@"; }\n'
                                    'native_bootstrap_lp64_probe whp_x32 c')
            result = subprocess.run(['bash', '-c', wrapped],
                                    capture_output=True, text=True)
            assert result.returncode != 0, result.stderr

# Do not pass CMake cache variables that the pinned LLVM revision no longer
# defines. CMake reports these as manually-specified variables that were not
# used by the project, which hides meaningful bootstrap warnings in noise.
assert 'CLANG_ENABLE_ARCMT' not in bootstrap
for llvm_bootstrap in (bootstrap, i386_bootstrap, powerpc_bootstrap):
    assert 'LLVM_ENABLE_TERMINFO' not in llvm_bootstrap

# CMake's Ninja generator already tracks CMakeLists.txt and re-runs CMake
# when those inputs change. Repeating explicit CMake configuration before
# every incremental retry is unnecessary if the generator and inputs match.
# Exercise the actual extracted shell block with a fake CMake executable.
assert '# Reuse the generated Ninja graph when the invocation is unchanged.' in bootstrap
configure_guard = bootstrap.split(
    '# Reuse the generated Ninja graph when the invocation is unchanged.\n', 1
)[1].split('\nif [[ "$TOOLCHAIN_FORCE_REBUILD" == 1 ]]; then', 1)[0]
assert 'WHP_CMAKE_CONFIG_SCHEMA=2' in configure_guard
assert 'for env_name in PATH AR RANLIB PKG_CONFIG' in configure_guard
assert 'CMAKE_FIND_ROOT_PATH' in configure_guard
assert 'CMakeCache.txt' in configure_guard and 'build.ninja' in configure_guard
assert '"$cmake_cmd" "${cmake_args[@]}"' in configure_guard
assert 'rm -f "$cmake_config_marker"' in configure_guard
assert 'LLVM_GIT_COMMIT=' in configure_guard
assert '"$cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution' in bootstrap

with tempfile.TemporaryDirectory(prefix='whp-llvm-cmake-reuse-') as scratch:
    fixture = Path(scratch)
    fake_bin = fixture / 'bin'
    fake_bin.mkdir()
    fake_cmake = fake_bin / 'cmake'
    fake_cmake.write_text(
        '#!/bin/sh\n'
        'if [ "$1" = "--version" ]; then echo "cmake version fixture"; exit 0; fi\n'
        'printf "configure\\n" >> "$WHP_CMAKE_TEST_LOG"\n'
        'mkdir -p "$LLVM_BUILD_DIR"\n'
        'printf "CMAKE_GENERATOR:INTERNAL=Ninja\\n" > "$LLVM_BUILD_DIR/CMakeCache.txt"\n'
        'for arg in "$@"; do\n'
        '    case "$arg" in\n'
        '        -DLLVM_HOST_TRIPLE=*)\n'
        '            requested="${arg#-DLLVM_HOST_TRIPLE=}"\n'
        '            if [ "${WHP_CMAKE_TEST_POISON:-0}" = 1 ]; then\n'
        '                requested=aarch64-apple-darwin27.2\n'
        '            fi\n'
        '            printf "LLVM_HOST_TRIPLE:STRING=%s\\n" "$requested" >> "$LLVM_BUILD_DIR/CMakeCache.txt"\n'
        '            ;;\n'
        '    esac\n'
        'done\n'
        'touch "$LLVM_BUILD_DIR/build.ninja"\n'
        '[ "${WHP_CMAKE_TEST_FAIL:-0}" != 1 ]\n', encoding='utf-8'
    )
    fake_cmake.chmod(0o755)
    build_root = fixture / 'build'
    calls = fixture / 'calls'
    def check_reconfigure(args='-DTEST=1', *, force=False, fail=False,
                          poison=False, prefix='', expected_calls=1,
                          expected_ok=True):
        env = os.environ.copy()
        env['PATH'] = str(fake_bin) + os.pathsep + env.get('PATH', '')
        env['LLVM_BUILD_DIR'] = str(build_root)
        env['WHP_CMAKE_TEST_LOG'] = str(calls)
        env['PKG_CONFIG_PATH'] = prefix
        env['TOOLCHAIN_FORCE_REBUILD'] = '1' if force else '0'
        env['WHP_CMAKE_TEST_FAIL'] = '1' if fail else '0'
        env['WHP_CMAKE_TEST_POISON'] = '1' if poison else '0'
        probe = (
            'set -euo pipefail\n'
            'cmake_cmd=cmake\n'
            'cmake_args=(-S test -B "$LLVM_BUILD_DIR" ' + args + ')\n'
            'bootstrap_cc_version="clang test"\n'
            'bootstrap_cxx_version="clang++ test"\n'
            'llvm_revision="fixture-revision"\n'
            'LLVM_SOURCE_DIR="/fixture/llvm"\n'
            + '# Reuse the generated Ninja graph when the invocation is unchanged.\n'
            + configure_guard
        )
        outcome = subprocess.run(
            ['bash', '-c', probe], env=env, capture_output=True, text=True
        )
        assert (outcome.returncode == 0) == expected_ok, outcome.stderr
        assert calls.read_text().count('configure\n') == expected_calls, (
            f'calls={calls.read_text()!r}, expected={expected_calls}, '
            f'stderr={outcome.stderr!r}'
        )
    check_reconfigure(expected_calls=1)
    check_reconfigure(expected_calls=1)
    check_reconfigure('-DTEST=2', expected_calls=2)
    check_reconfigure('-DTEST=2', prefix='/changed/prefix', expected_calls=3)
    (build_root / 'build.ninja').unlink()
    check_reconfigure('-DTEST=2', prefix='/changed/prefix', expected_calls=4)
    check_reconfigure('-DTEST=2', prefix='/changed/prefix', force=True,
                      expected_calls=5)
    # A failing configure requires changed inputs; identical inputs must
    # correctly reuse the previous graph instead of invoking CMake.
    check_reconfigure('-DTEST=3', prefix='/changed/prefix', fail=True,
                      expected_calls=6, expected_ok=False)
    assert not (build_root / '.whp-native-llvm-cmake-config').exists()
    check_reconfigure('-DTEST=3', prefix='/changed/prefix',
                      expected_calls=7)
    # Even if marker text matches, an injected cross toolchain forces
    # another in-place configure rather than preserving a poisoned cache.
    (build_root / 'CMakeCache.txt').write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_TOOLCHAIN_FILE:FILEPATH=/cross/toolchain.cmake\n',
        encoding='utf-8',
    )
    check_reconfigure('-DTEST=3', prefix='/changed/prefix',
                      expected_calls=8)
    # Even the first post-configure build must reject a successful CMake
    # process that retained an unexpected Darwin target.
    macos_args = '-DLLVM_HOST_TRIPLE=aarch64-apple-macosx27.2'
    check_reconfigure(macos_args, prefix='/changed/prefix',
                      expected_calls=9)
    check_reconfigure(macos_args, prefix='/changed/prefix', force=True,
                      poison=True, expected_calls=10, expected_ok=False)
    assert not (build_root / '.whp-native-llvm-cmake-config').exists()
    check_reconfigure(macos_args, prefix='/changed/prefix',
                      expected_calls=11)

# WHP Ninja reuses recorded compile/link durations to prioritize the critical
# path on subsequent LLVM builds. It is a scheduling-only switch, not an ABI
# or installed-compiler cache input. Preserve Ninja's job and link pools.
assert 'LLVM_NINJA_CRITICAL_PATH_TIMES="${NATIVE_LLVM_CRITICAL_PATH_TIMES:-auto}"' in bootstrap
assert 'NATIVE_LLVM_CRITICAL_PATH_TIMES must be auto, 0, or 1' in bootstrap
assert 'NINJA_CRITICAL_PATH_TIMES="$LLVM_NINJA_CRITICAL_PATH_TIMES" \\' in bootstrap
assert '"$cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution ' in bootstrap
marker_block = bootstrap.split('expected_marker="$(cat <<EOF', 1)[1].split('\nEOF\n)', 1)[0]
assert 'CRITICAL_PATH_TIMES' not in marker_block

# An installed native LLVM may retain its actual seed provenance, but
# compiler switches must not erase other semantic configuration inputs.
installed_identity_policy = bootstrap.split(
    '# WHP_NATIVE_LLVM_INSTALLED_IDENTITY_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_INSTALLED_IDENTITY_END', 1)[0]
subprocess.run(['bash', '-c', installed_identity_policy + r'''
set -eu
old= Native macOS
# also limits compilation and TableGen work independently to reduce paging.
# Native LLVM pool overrides must stay independent of the ABI cache marker.
assert 'LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"' in bootstrap
assert 'LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"' in bootstrap
assert '[[ -n "${NATIVE_LLVM_COMPILE_JOBS:-}" ]] || LLVM_COMPILE_JOBS=2' in bootstrap
assert '[[ -n "${NATIVE_LLVM_TABLEGEN_JOBS:-}" ]] || LLVM_TABLEGEN_JOBS=1' in bootstrap
assert '"-DLLVM_PARALLEL_COMPILE_JOBS=$LLVM_COMPILE_JOBS"' in bootstrap
assert '"-DLLVM_PARALLEL_TABLEGEN_JOBS=$LLVM_TABLEGEN_JOBS"' in bootstrap
assert 'if [[ "$pool_jobs" == 0 ]]; then' in bootstrap

# Exercise the extracted pool policy without launching a native LLVM build.
# This checks macOS defaults, non-macOS behavior, explicit unlimits, and errors.
pool_policy = bootstrap.split(
    '# Cap expensive LLVM compile and TableGen work independently of -j and links.\n', 1
)[1].split('host_id="$host_tag-$host_platform"', 1)[0]
pool_probe = (
    'set -euo pipefail\n'
    'host_os="${WHP_HOST_OS}"\n'
    'LLVM_LINK_JOBS=2\n'
    'LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"\n'
    'LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"\n'
    + pool_policy
    + 'printf "%s|%s\\n" "${LLVM_COMPILE_JOBS:-unlimited}" '
      '"${LLVM_TABLEGEN_JOBS:-unlimited}"\n'
)
def check_native_pool(host, overrides, expected_output=None):
    env = os.environ.copy()
    for name in ('NATIVE_LLVM_COMPILE_JOBS', 'NATIVE_LLVM_TABLEGEN_JOBS'):
        env.pop(name, None)
    env['WHP_HOST_OS'] = host
    env.update(overrides)
    outcome = subprocess.run(
        ['bash', '-c', pool_probe], env=env, capture_output=True, text=True
    )
    if expected_output is None:
        assert outcome.returncode != 0 and 'must be 0 or a positive integer' in outcome.stderr
    else:
        assert outcome.returncode == 0, outcome.stderr
        assert outcome.stdout.strip() == expected_output

check_native_pool('macos', {}, '2|1')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '', 'NATIVE_LLVM_TABLEGEN_JOBS': ''}, '2|1')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': 'auto', 'NATIVE_LLVM_TABLEGEN_JOBS': 'auto'}, '2|1')
check_native_pool('linux', {}, 'unlimited|unlimited')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '0', 'NATIVE_LLVM_TABLEGEN_JOBS': '0'}, 'unlimited|unlimited')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '4', 'NATIVE_LLVM_TABLEGEN_JOBS': '2'}, '4|2')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': 'invalid'})
# Standalone macOS must use the shared budget without changing other hosts.
standalone_policy = bootstrap.split(
    '# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-budget-') as tmp:
    scripts = Path(tmp) / 'scripts'
    scripts.mkdir()
    budget = scripts / 'job-budget.py'
    budget.write_text('print(2)\n', encoding='utf-8')
    for host, jobs, expected in (
        ('macos', '', '--parallel 2'),
        ('macos', '3', '--parallel 3'),
        ('linux', '', '--parallel'),
    ):
        env = dict(os.environ, host_os=host, JOBS=jobs, SOURCE_DIR=tmp,
                   PYTHON=shutil.which('python3') or 'python3')
        probe = ('set -euo pipefail\ncmake_parallel_args=(--parallel)\n'
                 'if [[ -n "$JOBS" ]]; then cmake_parallel_args+=("$JOBS"); fi\n'
                 + standalone_policy + 'printf "%s\\n" "${cmake_parallel_args[*]}"\n')
        result = subprocess.run(['bash', '-c', probe], env=env,
                                capture_output=True, text=True, check=True)
        assert result.stdout.strip() == expected, result.stderr
    budget.write_text('print(0)\n', encoding='utf-8')
    env.update(host_os='macos', JOBS='')
    result = subprocess.run(['bash', '-c', probe], env=env,
                            capture_output=True, text=True)
    assert result.returncode != 0 and 'invalid count' in result.stderr

link_job_policies = (
    (bootstrap, 'NATIVE_LLVM_LINK_JOBS'),
    (i386_bootstrap, 'I386_LLVM_LINK_JOBS'),
    (powerpc_bootstrap, 'POWERPC_LLVM_LINK_JOBS'),
)
for llvm_bootstrap, override in link_job_policies:
    assert f'LLVM_LINK_JOBS="${{{override}:-2}}"' in llvm_bootstrap
    assert 'LLVM_PARALLEL_LINK_JOBS=$LLVM_LINK_JOBS' in llvm_bootstrap
    assert f'{override} must be a positive integer' in llvm_bootstrap

# A C++26 failure should not throw away buildable work that can be reused by
# the next incremental invocation. All LLVM bootstrap lanes use Ninja, so ask
# it to exhaust independent build edges before returning a non-zero status.
# This is not continue-on-success: the failed distribution still stops before
# install-distribution.
for llvm_bootstrap, executable in (
    (bootstrap, '"$cmake_cmd"'),
    (i386_bootstrap, '"$whp_llvm_cmake_cmd"'),
    (powerpc_bootstrap, '"$whp_llvm_cmake_cmd"'),
):
    assert (
        executable + ' --build "$LLVM_BUILD_DIR" --target distribution '
        '"${cmake_parallel_args[@]}" -- -k 0'
    ) in llvm_bootstrap
# The separate GNU Binutils/GCC PowerPC source-toolchain bootstrap does not
# have an LLVM CMake distribution target and retains its own validation.

# Windows manifest merging is an opt-in native-host utility, independent of
# QEMU's Meson version.rc resource compiler and Apple's arm64e Mach-O ABI.
# No libxml2 or llvm-mt edge is allowed into the default LLVM distribution.
assert 'LLVM_WINDOWS_MANIFEST="${NATIVE_LLVM_WINDOWS_MANIFEST:-0}"' in bootstrap
assert 'NATIVE_LLVM_WINDOWS_MANIFEST must be 0 or 1' in bootstrap
assert 'llvm_enable_libxml2=OFF' in bootstrap
assert 'llvm_enable_libxml2=FORCE_ON' in bootstrap
assert 'llvm_distribution_components="${llvm_distribution_components};llvm-mt"' in bootstrap
assert '"-DLLVM_ENABLE_LIBXML2=$llvm_enable_libxml2"' in bootstrap
assert 'windows_manifest_tool_usable()' in bootstrap
assert 'windows_manifest_tool_usable "$prefix" || {' in bootstrap
assert '"$prefix/bin/llvm-mt" -manifest "$probe_dir/input.manifest"' in bootstrap
assert 'grep -Fq \'WHP.LLVM\'' in bootstrap

print('native LLVM wiring tests: passed')

# A native LLVM graph must not silently reuse CMake/Ninja state after an LLVM
# source change, even if timestamps do not trigger the RERUN_CMAKE rule.
assert 'WHP_CMAKE_CONFIG_SCHEMA=2' in bootstrap
assert 'LLVM_GIT_COMMIT=%q' in bootstrap
assert 'LLVM_SOURCE_DIR=%q' in bootstrap
assert 'unset CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM' in bootstrap
assert 'unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD' in bootstrap
assert 'unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES' in bootstrap
for stage in ('EXE', 'SHARED', 'MODULE', 'STATIC'):
    assert f'-DCMAKE_{stage}_LINKER_FLAGS_RELEASE=' in bootstrap
assert '-DCMAKE_STATIC_LINKER_FLAGS=' in bootstrap
assert 'unset CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE' in bootstrap
for entry in (
    '-UCMAKE_TOOLCHAIN_FILE', '-UCMAKE_SYSROOT',
    '-UCMAKE_FIND_ROOT_PATH', '-UCMAKE_PROJECT_TOP_LEVEL_INCLUDES',
    '-UCMAKE_C_COMPILER_TARGET', '-UCMAKE_CXX_COMPILER_TARGET',
    '-UCMAKE_ASM_COMPILER_TARGET', '-UCMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN',
    '-UCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN',
):
    assert entry in bootstrap[bootstrap.index('cmake_args=('):], entry
assert 'rm -rf "$LLVM_BUILD_DIR"' not in bootstrap

# Execute the actual native LLVM CMake cache marker, without a full LLVM build.
identity_body = bootstrap.split('cmake_config_identity="$(', 1)[1].split(
    '\n)"\n', 1
)[0]


def native_cmake_identity(revision: str, source_dir: str) -> str:
    script = (
        'set -euo pipefail\n'
        'llvm_revision="$1"\n'
        'LLVM_SOURCE_DIR="$2"\n'
        'bootstrap_cc_version=seed-cc\n'
        'bootstrap_cxx_version=seed-cxx\n'
        'cmake_cmd=cmake\n'
        'cmake_args=(-S /test/llvm -B /test/build -G Ninja)\n'
        'cmake_config_identity="$(\n' + identity_body + '\n)"\n'
        'printf "%s\n" "$cmake_config_identity"\n'
    )
    return subprocess.run(
        ['bash', '-c', script, 'native-llvm-cmake-test', revision, source_dir],
        text=True, capture_output=True, check=True,
    ).stdout


baseline_identity = native_cmake_identity('a' * 40, '/checkout/llvm-project')
assert baseline_identity != native_cmake_identity(
    'b' * 40, '/checkout/llvm-project'
), 'LLVM gitlink drift reused the native CMake graph'
assert baseline_identity != native_cmake_identity(
    'a' * 40, '/different/llvm-project'
), 'LLVM source path drift reused the native CMake graph'

# Run the exact host CMake environment filter with adversarial toolchain and
# generator settings. Host library discovery prefixes must remain unchanged.
cmake_env_isolation = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_ENV_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_ENV_END', 1)[0]
poisoned_cmake_env = {
    **os.environ,
    'CMAKE_TOOLCHAIN_FILE': '/cross/target.cmake',
    'CMAKE_GENERATOR': 'Unix Makefiles',
    'CMAKE_GENERATOR_PLATFORM': 'arm64',
    'CMAKE_PROJECT_TOP_LEVEL_INCLUDES': '/cross/inject.cmake',
    'PKG_CONFIG_SYSROOT_DIR': '/cross/sysroot',
    'PKG_CONFIG_LIBDIR': '/cross/pkgconfig',
    'CMAKE_PREFIX_PATH': '/native/deps',
    'PKG_CONFIG_PATH': '/native/pkgconfig',
}
filtered = subprocess.run(
    [
        'bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
        '\nprintf "%s|%s|%s|%s" "${CMAKE_TOOLCHAIN_FILE-unset}" '
        '"${CMAKE_GENERATOR-unset}" "${CMAKE_PREFIX_PATH-unset}" '
        '"${PKG_CONFIG_PATH-unset}"\n',
    ],
    env=poisoned_cmake_env, text=True, capture_output=True, check=True,
)
assert filtered.stdout == 'unset|unset|/native/deps|/native/pkgconfig'

# The seed compiler admission already ignores foreign headers and loaders.
# The subsequent native LLVM CMake/build phase must reject them as well.
poisoned_include_loader_vars = (
    'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH',
    'OBJC_INCLUDE_PATH', 'OBJCPLUS_INCLUDE_PATH',
    'LD_LIBRARY_PATH', 'LIBS', 'OBJCXXFLAGS', 'ASFLAGS',
)
for name in poisoned_include_loader_vars:
    poisoned_cmake_env[name] = '/foreign/target'
filtered_paths = subprocess.run(
    ['bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
     '\nfor name in CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH '
     'OBJC_INCLUDE_PATH OBJCPLUS_INCLUDE_PATH LD_LIBRARY_PATH '
     'LIBS OBJCXXFLAGS ASFLAGS; do\n'
     '    if [[ ${!name+x} ]]; then printf "leaked: %s\\n" "$name"; '
     'exit 1; fi\n'
     'done\n'],
    env=poisoned_cmake_env, text=True, capture_output=True, check=True,
)
assert filtered_paths.stdout == ''

# Exercise the real environment filter with stale driver/assembler inputs.
foreign_driver_vars = (
    'CLANG_CONFIG_PATH', 'IPHONEOS_DEPLOYMENT_TARGET',
    'TVOS_DEPLOYMENT_TARGET', 'WATCHOS_DEPLOYMENT_TARGET',
    'DRIVERKIT_DEPLOYMENT_TARGET', 'XROS_DEPLOYMENT_TARGET',
    'CMAKE_APPLE_SILICON_PROCESSOR', 'CMAKE_OSX_SYSROOT',
    'CMAKE_OSX_DEPLOYMENT_TARGET', 'ASM', 'ASMFLAGS',
    'CMAKE_ASM_COMPILER_LAUNCHER', 'CMAKE_C_COMPILER_LAUNCHER',
    'CMAKE_CXX_COMPILER_LAUNCHER', 'CMAKE_C_LINKER_LAUNCHER',
    'CMAKE_CXX_LINKER_LAUNCHER',
)
driver_env = dict(poisoned_cmake_env, CLANG_NO_DEFAULT_CONFIG='',
                  SDKROOT='/selected/MacOSX.sdk',
                  MACOSX_DEPLOYMENT_TARGET='27.2',
                  DEVELOPER_DIR='/selected/Developer',
                  NATIVE_LLVM_MACOS_ARCH='arm64e',
                  NATIVE_LLVM_BOOTSTRAP_CC='/selected/clang')
driver_env.update(dict.fromkeys(foreign_driver_vars, '/foreign'))
filtered_driver = subprocess.run(
    ['bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
     '\nfor name in "$@"; do\n'
     '    if [[ ${!name+x} ]]; then echo "leaked: $name"; exit 1; fi\n'
     'done\n'
     'printf "%s|%s|%s|%s|%s|%s|%s|%s" "$CLANG_NO_DEFAULT_CONFIG" '
     '"$SDKROOT" "$MACOSX_DEPLOYMENT_TARGET" "$DEVELOPER_DIR" '
     '"$NATIVE_LLVM_MACOS_ARCH" "$NATIVE_LLVM_BOOTSTRAP_CC" '
     '"$CMAKE_PREFIX_PATH" "$PKG_CONFIG_PATH"\n',
     'whp-llvm-driver-env', *foreign_driver_vars],
    env=driver_env, text=True, capture_output=True, check=True,
)
assert filtered_driver.stdout == (
    '1|/selected/MacOSX.sdk|27.2|/selected/Developer|arm64e|'
    '/selected/clang|/native/deps|/native/pkgconfig'
)
assert 'export SDKROOT="$sdkroot" MACOSX_DEPLOYMENT_TARGET="$deployment_target"' in bootstrap

# A matching marker must not hide an injected cross-toolchain cache entry.
cache_guard = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END', 1)[0]
assert 'native_llvm_cmake_cache_clean; then' in bootstrap
with tempfile.TemporaryDirectory(prefix='whp-llvm-cmake-guard-') as td:
    cache = Path(td) / 'CMakeCache.txt'

    def cache_clean(args=()) -> bool:
        values = ' '.join(shlex.quote(arg) for arg in args)
        result = subprocess.run(
            ['bash', '-c',
             'set -euo pipefail\nLLVM_BUILD_DIR="$1"\n' +
             f'cmake_args=({values})\n' +
             cache_guard + '\nnative_llvm_cmake_cache_clean',
             'whp-llvm-cmake-guard', td],
            text=True, capture_output=True, check=False,
        )
        return result.returncode == 0

    cache.write_text('CMAKE_GENERATOR:INTERNAL=Ninja\n', encoding='utf-8')
    assert cache_clean(), 'valid native Ninja graph was rejected'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_TOOLCHAIN_FILE:FILEPATH=/foreign/target.cmake\n',
        encoding='utf-8',
    )
    assert not cache_clean(), 'foreign toolchain cache entry was reused'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Unix Makefiles\n', encoding='utf-8',
    )
    assert not cache_clean(), 'non-Ninja generator cache was reused'
    for stale in (
        'CMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=-arch x86_64',
        'CMAKE_SHARED_LINKER_FLAGS_RELEASE:STRING=-Wl,-rpath,/cross/lib',
        'CMAKE_MODULE_LINKER_FLAGS_RELEASE:STRING=-fsanitize=address',
        'CMAKE_STATIC_LINKER_FLAGS_RELEASE:STRING=-arch x86_64',
        'CMAKE_EXE_LINKER_FLAGS:STRING=-Wl,-rpath,/target/lib',
        'CMAKE_SHARED_LINKER_FLAGS:STRING=-fuse-ld=lld',
        'CMAKE_STATIC_LINKER_FLAGS:STRING=--plugin=/foreign/lto.so',
        'CMAKE_C_COMPILER_TARGET:STRING=x86_64-unknown-linux-gnu',
        'CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN:PATH=/foreign/cross',
        'CMAKE_APPLE_SILICON_PROCESSOR:STRING=x86_64',
        'CMAKE_ASM_COMPILER_LAUNCHER:STRING=/foreign/launcher',
        'CMAKE_C_LINKER_LAUNCHER:STRING=/foreign/linker',
        'CMAKE_CXX_LINKER_LAUNCHER:STRING=/foreign/linker',
    ):
        cache.write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\n' + stale + '\n',
            encoding='utf-8',
        )
        assert not cache_clean(), f'poisoned native LLVM cache reused: {stale}'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_EXE_LINKER_FLAGS:STRING=\n'
        'CMAKE_SHARED_LINKER_FLAGS:STRING=\n'
        'CMAKE_MODULE_LINKER_FLAGS:STRING=\n'
        'CMAKE_STATIC_LINKER_FLAGS:STRING=\n'
        'CMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=\n',
        encoding='utf-8',
    )
    assert cache_clean(), 'a sanitized native linker cache was rejected'

    # A correct marker does not authenticate CMakeCache.txt. Every protected
    # value must still agree with the actual intended -D arguments, including
    # arm64e versus arm64, deployment version, SDK and cache launcher.
    wanted = {
        'CMAKE_OSX_ARCHITECTURES': ('STRING', 'arm64e'),
        'CMAKE_OSX_SYSROOT': ('PATH', '/sdk/MacOSX.sdk'),
        'CMAKE_OSX_DEPLOYMENT_TARGET': ('STRING', '27.2'),
        'LLVM_HOST_TRIPLE': ('STRING', 'arm64e-apple-macosx27.2'),
        'LLVM_DEFAULT_TARGET_TRIPLE': ('STRING', 'arm64e-apple-macosx27.2'),
        'CLANG_DEFAULT_LINKER': ('STRING', ''),
        'LLVM_ENABLE_LTO': ('BOOL', 'OFF'),
        'LLVM_ENABLE_PROJECTS': ('STRING', 'clang;lld'),
        'CMAKE_C_COMPILER_LAUNCHER': ('STRING', '/cache/sccache'),
        'CMAKE_CXX_COMPILER_LAUNCHER': ('STRING', '/cache/sccache'),
        'CMAKE_C_FLAGS_RELEASE': ('STRING', '-O2 -arch arm64e'),
        'CMAKE_C_COMPILER': ('FILEPATH', '/compiler/clang'),
        'CMAKE_CXX_COMPILER': ('FILEPATH', '/compiler/clang++'),
        'CMAKE_AR': ('FILEPATH', '/bin/llvm-ar'),
        'RUNTIMES_CMAKE_ARGS': ('UNINITIALIZED', '-DCMAKE_OSX_ARCHITECTURES=arm64e;-DCOMPILER_RT_ENABLE_IOS=OFF'),
    }
    options = tuple(f'-D{key}={value}' for key, (_, value) in wanted.items())
    def write_expected(overrides=None, omit=(), duplicate=None):
        values = dict(wanted)
        values.update(overrides or {})
        cache_lines = ['CMAKE_GENERATOR:INTERNAL=Ninja']
        for key, (kind, value) in values.items():
            if key not in omit:
                cache_lines.append(f'{key}:{kind}={value}')
        if duplicate:
            cache_lines.append(duplicate)
        cache.write_text('\n'.join(cache_lines) + '\n', encoding='utf-8')

    write_expected()
    assert cache_clean(options), 'matching protected CMake cache was rejected'
    for key, (kind, value), poisoned_value in (
        ('LLVM_HOST_TRIPLE', wanted['LLVM_HOST_TRIPLE'], 'aarch64-apple-darwin27.2'),
        ('LLVM_DEFAULT_TARGET_TRIPLE', wanted['LLVM_DEFAULT_TARGET_TRIPLE'], 'aarch64-apple-macosx27.2'),
        ('CLANG_DEFAULT_LINKER', wanted['CLANG_DEFAULT_LINKER'], 'lld'),
        ('CMAKE_OSX_ARCHITECTURES', wanted['CMAKE_OSX_ARCHITECTURES'], 'arm64'),
        ('CMAKE_OSX_DEPLOYMENT_TARGET', wanted['CMAKE_OSX_DEPLOYMENT_TARGET'], '27.3'),
        ('CMAKE_OSX_SYSROOT', wanted['CMAKE_OSX_SYSROOT'], '/foreign/iPhoneOS.sdk'),
        ('LLVM_ENABLE_LTO', wanted['LLVM_ENABLE_LTO'], 'Thin'),
        ('CMAKE_C_COMPILER_LAUNCHER', wanted['CMAKE_C_COMPILER_LAUNCHER'], '/foreign/wrapper'),
        ('CMAKE_C_FLAGS_RELEASE', wanted['CMAKE_C_FLAGS_RELEASE'], '-O3 -arch x86_64'),
        ('CMAKE_C_COMPILER', wanted['CMAKE_C_COMPILER'], '/foreign/clang'),
        ('CMAKE_AR', wanted['CMAKE_AR'], '/foreign/ar'),
        ('RUNTIMES_CMAKE_ARGS', wanted['RUNTIMES_CMAKE_ARGS'], '-DCMAKE_OSX_ARCHITECTURES=arm64'),
    ):
        write_expected({key: (kind, poisoned_value)})
        assert not cache_clean(options), f'poisoned {key} reused'
    for key in ('LLVM_HOST_TRIPLE', 'CMAKE_C_COMPILER_LAUNCHER'):
        write_expected(omit=(key,))
        assert not cache_clean(options), f'missing {key} reused'
    write_expected(duplicate='LLVM_HOST_TRIPLE:STRING=aarch64-apple-macosx27.2')
    assert not cache_clean(options), 'duplicate CMake target entry reused'
    write_expected()
    assert cache_clean(options), 'restored CMake cache did not validate'

# Prove shortcut precedence with the actual native seed-selection fragment.
# Inherited CC_FOR_BUILD and CXX_FOR_BUILD are both revalidated through the
# native C and C++ adapter probes before LLVM's ABI/triple admission. Explicit
# LLVM overrides still take precedence over default compiler discovery.
native_seed_selection = bootstrap.split(
    '# WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_SEED_SELECTION_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-seed-choice-') as td:
    root = Path(td)
    log = root / 'calls'
    (root / 'seeds').mkdir()
    for lang, adapter, override in (
        ('c', 'cc.sh', 'WHP_CC_SEED'),
        ('cxx', 'cxx.sh', 'WHP_CXX_SEED'),
    ):
        script = root / 'seeds' / adapter
        command = '--print-cc' if lang == 'c' else '--print-cxx'
        script.write_text(
            '#!/bin/sh\n'
            'printf "%s\\n" "' + adapter + '" >> "$WHP_LLVM_TEST_SEED_CALLS"\n'
            '[ "$1" = "' + command + '" ] || exit 81\n'
            'case "$' + override + '" in\n'
            '  FAIL) exit 82 ;;\n'
            '  "") printf "/mock/default-' + lang + '\\n" ;;\n'
            '  /*) printf "%s\\n" "$' + override + '" ;;\n'
            '  *) printf "/mock/%s\\n" "$' + override + '" ;;\n'
            'esac\n', encoding='utf-8',
        )
        script.chmod(0o755)

    def selected(cc='', cxx='', override_cc='', override_cxx=''):
        log.unlink(missing_ok=True)
        env = dict(os.environ, SOURCE_DIR=str(root),
                   WHP_LLVM_TEST_SEED_CALLS=str(log),
                   CC_FOR_BUILD=cc, CXX_FOR_BUILD=cxx,
                   NATIVE_LLVM_BOOTSTRAP_CC=override_cc,
                   NATIVE_LLVM_BOOTSTRAP_CXX=override_cxx)
        result = subprocess.run(
            ['bash', '-c', 'set -euo pipefail\n' +
             native_seed_selection +
             '\nprintf "%s|%s\\n" "$bootstrap_cc" "$bootstrap_cxx"\n'],
            env=env, text=True, capture_output=True, check=False,
        )
        calls = log.read_text().splitlines() if log.exists() else []
        return result, calls

    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/known/cc|/known/cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], 'LLVM skipped inherited C/C++ ABI revalidation'
    chosen, calls = selected(cc='/known/cc')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/known/cc|/mock/default-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected()
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/mock/default-c|/mock/default-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cc='explicit-cc',
                             override_cxx='explicit-cxx')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/mock/explicit-cc|/mock/explicit-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cc='FAIL')
    assert chosen.returncode != 0
    assert calls == ['cc.sh'], 'bad C override fell through to default'
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cxx='FAIL')
    assert chosen.returncode != 0
    assert calls == ['cc.sh', 'cxx.sh'], 'bad C++ override fell through to default'

print('native LLVM compiler-role shortcut regressions: passed')
LLVM_GIT_COMMIT=rev\nBOOTSTRAP_CC=clang\nBOOTSTRAP_CC_VERSION=1\nSDKROOT=/sdk\nMACOS_BOOTSTRAP_ARCH=arm64e'
new= Native macOS
# also limits compilation and TableGen work independently to reduce paging.
# Native LLVM pool overrides must stay independent of the ABI cache marker.
assert 'LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"' in bootstrap
assert 'LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"' in bootstrap
assert '[[ -n "${NATIVE_LLVM_COMPILE_JOBS:-}" ]] || LLVM_COMPILE_JOBS=2' in bootstrap
assert '[[ -n "${NATIVE_LLVM_TABLEGEN_JOBS:-}" ]] || LLVM_TABLEGEN_JOBS=1' in bootstrap
assert '"-DLLVM_PARALLEL_COMPILE_JOBS=$LLVM_COMPILE_JOBS"' in bootstrap
assert '"-DLLVM_PARALLEL_TABLEGEN_JOBS=$LLVM_TABLEGEN_JOBS"' in bootstrap
assert 'if [[ "$pool_jobs" == 0 ]]; then' in bootstrap

# Exercise the extracted pool policy without launching a native LLVM build.
# This checks macOS defaults, non-macOS behavior, explicit unlimits, and errors.
pool_policy = bootstrap.split(
    '# Cap expensive LLVM compile and TableGen work independently of -j and links.\n', 1
)[1].split('host_id="$host_tag-$host_platform"', 1)[0]
pool_probe = (
    'set -euo pipefail\n'
    'host_os="${WHP_HOST_OS}"\n'
    'LLVM_LINK_JOBS=2\n'
    'LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"\n'
    'LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"\n'
    + pool_policy
    + 'printf "%s|%s\\n" "${LLVM_COMPILE_JOBS:-unlimited}" '
      '"${LLVM_TABLEGEN_JOBS:-unlimited}"\n'
)
def check_native_pool(host, overrides, expected_output=None):
    env = os.environ.copy()
    for name in ('NATIVE_LLVM_COMPILE_JOBS', 'NATIVE_LLVM_TABLEGEN_JOBS'):
        env.pop(name, None)
    env['WHP_HOST_OS'] = host
    env.update(overrides)
    outcome = subprocess.run(
        ['bash', '-c', pool_probe], env=env, capture_output=True, text=True
    )
    if expected_output is None:
        assert outcome.returncode != 0 and 'must be 0 or a positive integer' in outcome.stderr
    else:
        assert outcome.returncode == 0, outcome.stderr
        assert outcome.stdout.strip() == expected_output

check_native_pool('macos', {}, '2|1')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '', 'NATIVE_LLVM_TABLEGEN_JOBS': ''}, '2|1')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': 'auto', 'NATIVE_LLVM_TABLEGEN_JOBS': 'auto'}, '2|1')
check_native_pool('linux', {}, 'unlimited|unlimited')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '0', 'NATIVE_LLVM_TABLEGEN_JOBS': '0'}, 'unlimited|unlimited')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '4', 'NATIVE_LLVM_TABLEGEN_JOBS': '2'}, '4|2')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': 'invalid'})
# Standalone macOS must use the shared budget without changing other hosts.
standalone_policy = bootstrap.split(
    '# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-budget-') as tmp:
    scripts = Path(tmp) / 'scripts'
    scripts.mkdir()
    budget = scripts / 'job-budget.py'
    budget.write_text('print(2)\n', encoding='utf-8')
    for host, jobs, expected in (
        ('macos', '', '--parallel 2'),
        ('macos', '3', '--parallel 3'),
        ('linux', '', '--parallel'),
    ):
        env = dict(os.environ, host_os=host, JOBS=jobs, SOURCE_DIR=tmp,
                   PYTHON=shutil.which('python3') or 'python3')
        probe = ('set -euo pipefail\ncmake_parallel_args=(--parallel)\n'
                 'if [[ -n "$JOBS" ]]; then cmake_parallel_args+=("$JOBS"); fi\n'
                 + standalone_policy + 'printf "%s\\n" "${cmake_parallel_args[*]}"\n')
        result = subprocess.run(['bash', '-c', probe], env=env,
                                capture_output=True, text=True, check=True)
        assert result.stdout.strip() == expected, result.stderr
    budget.write_text('print(0)\n', encoding='utf-8')
    env.update(host_os='macos', JOBS='')
    result = subprocess.run(['bash', '-c', probe], env=env,
                            capture_output=True, text=True)
    assert result.returncode != 0 and 'invalid count' in result.stderr

link_job_policies = (
    (bootstrap, 'NATIVE_LLVM_LINK_JOBS'),
    (i386_bootstrap, 'I386_LLVM_LINK_JOBS'),
    (powerpc_bootstrap, 'POWERPC_LLVM_LINK_JOBS'),
)
for llvm_bootstrap, override in link_job_policies:
    assert f'LLVM_LINK_JOBS="${{{override}:-2}}"' in llvm_bootstrap
    assert 'LLVM_PARALLEL_LINK_JOBS=$LLVM_LINK_JOBS' in llvm_bootstrap
    assert f'{override} must be a positive integer' in llvm_bootstrap

# A C++26 failure should not throw away buildable work that can be reused by
# the next incremental invocation. All LLVM bootstrap lanes use Ninja, so ask
# it to exhaust independent build edges before returning a non-zero status.
# This is not continue-on-success: the failed distribution still stops before
# install-distribution.
for llvm_bootstrap, executable in (
    (bootstrap, '"$cmake_cmd"'),
    (i386_bootstrap, '"$whp_llvm_cmake_cmd"'),
    (powerpc_bootstrap, '"$whp_llvm_cmake_cmd"'),
):
    assert (
        executable + ' --build "$LLVM_BUILD_DIR" --target distribution '
        '"${cmake_parallel_args[@]}" -- -k 0'
    ) in llvm_bootstrap
# The separate GNU Binutils/GCC PowerPC source-toolchain bootstrap does not
# have an LLVM CMake distribution target and retains its own validation.

# Windows manifest merging is an opt-in native-host utility, independent of
# QEMU's Meson version.rc resource compiler and Apple's arm64e Mach-O ABI.
# No libxml2 or llvm-mt edge is allowed into the default LLVM distribution.
assert 'LLVM_WINDOWS_MANIFEST="${NATIVE_LLVM_WINDOWS_MANIFEST:-0}"' in bootstrap
assert 'NATIVE_LLVM_WINDOWS_MANIFEST must be 0 or 1' in bootstrap
assert 'llvm_enable_libxml2=OFF' in bootstrap
assert 'llvm_enable_libxml2=FORCE_ON' in bootstrap
assert 'llvm_distribution_components="${llvm_distribution_components};llvm-mt"' in bootstrap
assert '"-DLLVM_ENABLE_LIBXML2=$llvm_enable_libxml2"' in bootstrap
assert 'windows_manifest_tool_usable()' in bootstrap
assert 'windows_manifest_tool_usable "$prefix" || {' in bootstrap
assert '"$prefix/bin/llvm-mt" -manifest "$probe_dir/input.manifest"' in bootstrap
assert 'grep -Fq \'WHP.LLVM\'' in bootstrap

print('native LLVM wiring tests: passed')

# A native LLVM graph must not silently reuse CMake/Ninja state after an LLVM
# source change, even if timestamps do not trigger the RERUN_CMAKE rule.
assert 'WHP_CMAKE_CONFIG_SCHEMA=2' in bootstrap
assert 'LLVM_GIT_COMMIT=%q' in bootstrap
assert 'LLVM_SOURCE_DIR=%q' in bootstrap
assert 'unset CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM' in bootstrap
assert 'unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD' in bootstrap
assert 'unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES' in bootstrap
for stage in ('EXE', 'SHARED', 'MODULE', 'STATIC'):
    assert f'-DCMAKE_{stage}_LINKER_FLAGS_RELEASE=' in bootstrap
assert '-DCMAKE_STATIC_LINKER_FLAGS=' in bootstrap
assert 'unset CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE' in bootstrap
for entry in (
    '-UCMAKE_TOOLCHAIN_FILE', '-UCMAKE_SYSROOT',
    '-UCMAKE_FIND_ROOT_PATH', '-UCMAKE_PROJECT_TOP_LEVEL_INCLUDES',
    '-UCMAKE_C_COMPILER_TARGET', '-UCMAKE_CXX_COMPILER_TARGET',
    '-UCMAKE_ASM_COMPILER_TARGET', '-UCMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN',
    '-UCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN',
):
    assert entry in bootstrap[bootstrap.index('cmake_args=('):], entry
assert 'rm -rf "$LLVM_BUILD_DIR"' not in bootstrap

# Execute the actual native LLVM CMake cache marker, without a full LLVM build.
identity_body = bootstrap.split('cmake_config_identity="$(', 1)[1].split(
    '\n)"\n', 1
)[0]


def native_cmake_identity(revision: str, source_dir: str) -> str:
    script = (
        'set -euo pipefail\n'
        'llvm_revision="$1"\n'
        'LLVM_SOURCE_DIR="$2"\n'
        'bootstrap_cc_version=seed-cc\n'
        'bootstrap_cxx_version=seed-cxx\n'
        'cmake_cmd=cmake\n'
        'cmake_args=(-S /test/llvm -B /test/build -G Ninja)\n'
        'cmake_config_identity="$(\n' + identity_body + '\n)"\n'
        'printf "%s\n" "$cmake_config_identity"\n'
    )
    return subprocess.run(
        ['bash', '-c', script, 'native-llvm-cmake-test', revision, source_dir],
        text=True, capture_output=True, check=True,
    ).stdout


baseline_identity = native_cmake_identity('a' * 40, '/checkout/llvm-project')
assert baseline_identity != native_cmake_identity(
    'b' * 40, '/checkout/llvm-project'
), 'LLVM gitlink drift reused the native CMake graph'
assert baseline_identity != native_cmake_identity(
    'a' * 40, '/different/llvm-project'
), 'LLVM source path drift reused the native CMake graph'

# Run the exact host CMake environment filter with adversarial toolchain and
# generator settings. Host library discovery prefixes must remain unchanged.
cmake_env_isolation = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_ENV_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_ENV_END', 1)[0]
poisoned_cmake_env = {
    **os.environ,
    'CMAKE_TOOLCHAIN_FILE': '/cross/target.cmake',
    'CMAKE_GENERATOR': 'Unix Makefiles',
    'CMAKE_GENERATOR_PLATFORM': 'arm64',
    'CMAKE_PROJECT_TOP_LEVEL_INCLUDES': '/cross/inject.cmake',
    'PKG_CONFIG_SYSROOT_DIR': '/cross/sysroot',
    'PKG_CONFIG_LIBDIR': '/cross/pkgconfig',
    'CMAKE_PREFIX_PATH': '/native/deps',
    'PKG_CONFIG_PATH': '/native/pkgconfig',
}
filtered = subprocess.run(
    [
        'bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
        '\nprintf "%s|%s|%s|%s" "${CMAKE_TOOLCHAIN_FILE-unset}" '
        '"${CMAKE_GENERATOR-unset}" "${CMAKE_PREFIX_PATH-unset}" '
        '"${PKG_CONFIG_PATH-unset}"\n',
    ],
    env=poisoned_cmake_env, text=True, capture_output=True, check=True,
)
assert filtered.stdout == 'unset|unset|/native/deps|/native/pkgconfig'

# The seed compiler admission already ignores foreign headers and loaders.
# The subsequent native LLVM CMake/build phase must reject them as well.
poisoned_include_loader_vars = (
    'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH',
    'OBJC_INCLUDE_PATH', 'OBJCPLUS_INCLUDE_PATH',
    'LD_LIBRARY_PATH', 'LIBS', 'OBJCXXFLAGS', 'ASFLAGS',
)
for name in poisoned_include_loader_vars:
    poisoned_cmake_env[name] = '/foreign/target'
filtered_paths = subprocess.run(
    ['bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
     '\nfor name in CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH '
     'OBJC_INCLUDE_PATH OBJCPLUS_INCLUDE_PATH LD_LIBRARY_PATH '
     'LIBS OBJCXXFLAGS ASFLAGS; do\n'
     '    if [[ ${!name+x} ]]; then printf "leaked: %s\\n" "$name"; '
     'exit 1; fi\n'
     'done\n'],
    env=poisoned_cmake_env, text=True, capture_output=True, check=True,
)
assert filtered_paths.stdout == ''

# Exercise the real environment filter with stale driver/assembler inputs.
foreign_driver_vars = (
    'CLANG_CONFIG_PATH', 'IPHONEOS_DEPLOYMENT_TARGET',
    'TVOS_DEPLOYMENT_TARGET', 'WATCHOS_DEPLOYMENT_TARGET',
    'DRIVERKIT_DEPLOYMENT_TARGET', 'XROS_DEPLOYMENT_TARGET',
    'CMAKE_APPLE_SILICON_PROCESSOR', 'CMAKE_OSX_SYSROOT',
    'CMAKE_OSX_DEPLOYMENT_TARGET', 'ASM', 'ASMFLAGS',
    'CMAKE_ASM_COMPILER_LAUNCHER', 'CMAKE_C_COMPILER_LAUNCHER',
    'CMAKE_CXX_COMPILER_LAUNCHER', 'CMAKE_C_LINKER_LAUNCHER',
    'CMAKE_CXX_LINKER_LAUNCHER',
)
driver_env = dict(poisoned_cmake_env, CLANG_NO_DEFAULT_CONFIG='',
                  SDKROOT='/selected/MacOSX.sdk',
                  MACOSX_DEPLOYMENT_TARGET='27.2',
                  DEVELOPER_DIR='/selected/Developer',
                  NATIVE_LLVM_MACOS_ARCH='arm64e',
                  NATIVE_LLVM_BOOTSTRAP_CC='/selected/clang')
driver_env.update(dict.fromkeys(foreign_driver_vars, '/foreign'))
filtered_driver = subprocess.run(
    ['bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
     '\nfor name in "$@"; do\n'
     '    if [[ ${!name+x} ]]; then echo "leaked: $name"; exit 1; fi\n'
     'done\n'
     'printf "%s|%s|%s|%s|%s|%s|%s|%s" "$CLANG_NO_DEFAULT_CONFIG" '
     '"$SDKROOT" "$MACOSX_DEPLOYMENT_TARGET" "$DEVELOPER_DIR" '
     '"$NATIVE_LLVM_MACOS_ARCH" "$NATIVE_LLVM_BOOTSTRAP_CC" '
     '"$CMAKE_PREFIX_PATH" "$PKG_CONFIG_PATH"\n',
     'whp-llvm-driver-env', *foreign_driver_vars],
    env=driver_env, text=True, capture_output=True, check=True,
)
assert filtered_driver.stdout == (
    '1|/selected/MacOSX.sdk|27.2|/selected/Developer|arm64e|'
    '/selected/clang|/native/deps|/native/pkgconfig'
)
assert 'export SDKROOT="$sdkroot" MACOSX_DEPLOYMENT_TARGET="$deployment_target"' in bootstrap

# A matching marker must not hide an injected cross-toolchain cache entry.
cache_guard = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END', 1)[0]
assert 'native_llvm_cmake_cache_clean; then' in bootstrap
with tempfile.TemporaryDirectory(prefix='whp-llvm-cmake-guard-') as td:
    cache = Path(td) / 'CMakeCache.txt'

    def cache_clean(args=()) -> bool:
        values = ' '.join(shlex.quote(arg) for arg in args)
        result = subprocess.run(
            ['bash', '-c',
             'set -euo pipefail\nLLVM_BUILD_DIR="$1"\n' +
             f'cmake_args=({values})\n' +
             cache_guard + '\nnative_llvm_cmake_cache_clean',
             'whp-llvm-cmake-guard', td],
            text=True, capture_output=True, check=False,
        )
        return result.returncode == 0

    cache.write_text('CMAKE_GENERATOR:INTERNAL=Ninja\n', encoding='utf-8')
    assert cache_clean(), 'valid native Ninja graph was rejected'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_TOOLCHAIN_FILE:FILEPATH=/foreign/target.cmake\n',
        encoding='utf-8',
    )
    assert not cache_clean(), 'foreign toolchain cache entry was reused'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Unix Makefiles\n', encoding='utf-8',
    )
    assert not cache_clean(), 'non-Ninja generator cache was reused'
    for stale in (
        'CMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=-arch x86_64',
        'CMAKE_SHARED_LINKER_FLAGS_RELEASE:STRING=-Wl,-rpath,/cross/lib',
        'CMAKE_MODULE_LINKER_FLAGS_RELEASE:STRING=-fsanitize=address',
        'CMAKE_STATIC_LINKER_FLAGS_RELEASE:STRING=-arch x86_64',
        'CMAKE_EXE_LINKER_FLAGS:STRING=-Wl,-rpath,/target/lib',
        'CMAKE_SHARED_LINKER_FLAGS:STRING=-fuse-ld=lld',
        'CMAKE_STATIC_LINKER_FLAGS:STRING=--plugin=/foreign/lto.so',
        'CMAKE_C_COMPILER_TARGET:STRING=x86_64-unknown-linux-gnu',
        'CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN:PATH=/foreign/cross',
        'CMAKE_APPLE_SILICON_PROCESSOR:STRING=x86_64',
        'CMAKE_ASM_COMPILER_LAUNCHER:STRING=/foreign/launcher',
        'CMAKE_C_LINKER_LAUNCHER:STRING=/foreign/linker',
        'CMAKE_CXX_LINKER_LAUNCHER:STRING=/foreign/linker',
    ):
        cache.write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\n' + stale + '\n',
            encoding='utf-8',
        )
        assert not cache_clean(), f'poisoned native LLVM cache reused: {stale}'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_EXE_LINKER_FLAGS:STRING=\n'
        'CMAKE_SHARED_LINKER_FLAGS:STRING=\n'
        'CMAKE_MODULE_LINKER_FLAGS:STRING=\n'
        'CMAKE_STATIC_LINKER_FLAGS:STRING=\n'
        'CMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=\n',
        encoding='utf-8',
    )
    assert cache_clean(), 'a sanitized native linker cache was rejected'

    # A correct marker does not authenticate CMakeCache.txt. Every protected
    # value must still agree with the actual intended -D arguments, including
    # arm64e versus arm64, deployment version, SDK and cache launcher.
    wanted = {
        'CMAKE_OSX_ARCHITECTURES': ('STRING', 'arm64e'),
        'CMAKE_OSX_SYSROOT': ('PATH', '/sdk/MacOSX.sdk'),
        'CMAKE_OSX_DEPLOYMENT_TARGET': ('STRING', '27.2'),
        'LLVM_HOST_TRIPLE': ('STRING', 'arm64e-apple-macosx27.2'),
        'LLVM_DEFAULT_TARGET_TRIPLE': ('STRING', 'arm64e-apple-macosx27.2'),
        'CLANG_DEFAULT_LINKER': ('STRING', ''),
        'LLVM_ENABLE_LTO': ('BOOL', 'OFF'),
        'LLVM_ENABLE_PROJECTS': ('STRING', 'clang;lld'),
        'CMAKE_C_COMPILER_LAUNCHER': ('STRING', '/cache/sccache'),
        'CMAKE_CXX_COMPILER_LAUNCHER': ('STRING', '/cache/sccache'),
        'CMAKE_C_FLAGS_RELEASE': ('STRING', '-O2 -arch arm64e'),
        'CMAKE_C_COMPILER': ('FILEPATH', '/compiler/clang'),
        'CMAKE_CXX_COMPILER': ('FILEPATH', '/compiler/clang++'),
        'CMAKE_AR': ('FILEPATH', '/bin/llvm-ar'),
        'RUNTIMES_CMAKE_ARGS': ('UNINITIALIZED', '-DCMAKE_OSX_ARCHITECTURES=arm64e;-DCOMPILER_RT_ENABLE_IOS=OFF'),
    }
    options = tuple(f'-D{key}={value}' for key, (_, value) in wanted.items())
    def write_expected(overrides=None, omit=(), duplicate=None):
        values = dict(wanted)
        values.update(overrides or {})
        cache_lines = ['CMAKE_GENERATOR:INTERNAL=Ninja']
        for key, (kind, value) in values.items():
            if key not in omit:
                cache_lines.append(f'{key}:{kind}={value}')
        if duplicate:
            cache_lines.append(duplicate)
        cache.write_text('\n'.join(cache_lines) + '\n', encoding='utf-8')

    write_expected()
    assert cache_clean(options), 'matching protected CMake cache was rejected'
    for key, (kind, value), poisoned_value in (
        ('LLVM_HOST_TRIPLE', wanted['LLVM_HOST_TRIPLE'], 'aarch64-apple-darwin27.2'),
        ('LLVM_DEFAULT_TARGET_TRIPLE', wanted['LLVM_DEFAULT_TARGET_TRIPLE'], 'aarch64-apple-macosx27.2'),
        ('CLANG_DEFAULT_LINKER', wanted['CLANG_DEFAULT_LINKER'], 'lld'),
        ('CMAKE_OSX_ARCHITECTURES', wanted['CMAKE_OSX_ARCHITECTURES'], 'arm64'),
        ('CMAKE_OSX_DEPLOYMENT_TARGET', wanted['CMAKE_OSX_DEPLOYMENT_TARGET'], '27.3'),
        ('CMAKE_OSX_SYSROOT', wanted['CMAKE_OSX_SYSROOT'], '/foreign/iPhoneOS.sdk'),
        ('LLVM_ENABLE_LTO', wanted['LLVM_ENABLE_LTO'], 'Thin'),
        ('CMAKE_C_COMPILER_LAUNCHER', wanted['CMAKE_C_COMPILER_LAUNCHER'], '/foreign/wrapper'),
        ('CMAKE_C_FLAGS_RELEASE', wanted['CMAKE_C_FLAGS_RELEASE'], '-O3 -arch x86_64'),
        ('CMAKE_C_COMPILER', wanted['CMAKE_C_COMPILER'], '/foreign/clang'),
        ('CMAKE_AR', wanted['CMAKE_AR'], '/foreign/ar'),
        ('RUNTIMES_CMAKE_ARGS', wanted['RUNTIMES_CMAKE_ARGS'], '-DCMAKE_OSX_ARCHITECTURES=arm64'),
    ):
        write_expected({key: (kind, poisoned_value)})
        assert not cache_clean(options), f'poisoned {key} reused'
    for key in ('LLVM_HOST_TRIPLE', 'CMAKE_C_COMPILER_LAUNCHER'):
        write_expected(omit=(key,))
        assert not cache_clean(options), f'missing {key} reused'
    write_expected(duplicate='LLVM_HOST_TRIPLE:STRING=aarch64-apple-macosx27.2')
    assert not cache_clean(options), 'duplicate CMake target entry reused'
    write_expected()
    assert cache_clean(options), 'restored CMake cache did not validate'

# Prove shortcut precedence with the actual native seed-selection fragment.
# Inherited CC_FOR_BUILD and CXX_FOR_BUILD are both revalidated through the
# native C and C++ adapter probes before LLVM's ABI/triple admission. Explicit
# LLVM overrides still take precedence over default compiler discovery.
native_seed_selection = bootstrap.split(
    '# WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_SEED_SELECTION_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-seed-choice-') as td:
    root = Path(td)
    log = root / 'calls'
    (root / 'seeds').mkdir()
    for lang, adapter, override in (
        ('c', 'cc.sh', 'WHP_CC_SEED'),
        ('cxx', 'cxx.sh', 'WHP_CXX_SEED'),
    ):
        script = root / 'seeds' / adapter
        command = '--print-cc' if lang == 'c' else '--print-cxx'
        script.write_text(
            '#!/bin/sh\n'
            'printf "%s\\n" "' + adapter + '" >> "$WHP_LLVM_TEST_SEED_CALLS"\n'
            '[ "$1" = "' + command + '" ] || exit 81\n'
            'case "$' + override + '" in\n'
            '  FAIL) exit 82 ;;\n'
            '  "") printf "/mock/default-' + lang + '\\n" ;;\n'
            '  /*) printf "%s\\n" "$' + override + '" ;;\n'
            '  *) printf "/mock/%s\\n" "$' + override + '" ;;\n'
            'esac\n', encoding='utf-8',
        )
        script.chmod(0o755)

    def selected(cc='', cxx='', override_cc='', override_cxx=''):
        log.unlink(missing_ok=True)
        env = dict(os.environ, SOURCE_DIR=str(root),
                   WHP_LLVM_TEST_SEED_CALLS=str(log),
                   CC_FOR_BUILD=cc, CXX_FOR_BUILD=cxx,
                   NATIVE_LLVM_BOOTSTRAP_CC=override_cc,
                   NATIVE_LLVM_BOOTSTRAP_CXX=override_cxx)
        result = subprocess.run(
            ['bash', '-c', 'set -euo pipefail\n' +
             native_seed_selection +
             '\nprintf "%s|%s\\n" "$bootstrap_cc" "$bootstrap_cxx"\n'],
            env=env, text=True, capture_output=True, check=False,
        )
        calls = log.read_text().splitlines() if log.exists() else []
        return result, calls

    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/known/cc|/known/cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], 'LLVM skipped inherited C/C++ ABI revalidation'
    chosen, calls = selected(cc='/known/cc')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/known/cc|/mock/default-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected()
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/mock/default-c|/mock/default-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cc='explicit-cc',
                             override_cxx='explicit-cxx')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/mock/explicit-cc|/mock/explicit-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cc='FAIL')
    assert chosen.returncode != 0
    assert calls == ['cc.sh'], 'bad C override fell through to default'
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cxx='FAIL')
    assert chosen.returncode != 0
    assert calls == ['cc.sh', 'cxx.sh'], 'bad C++ override fell through to default'

print('native LLVM compiler-role shortcut regressions: passed')
LLVM_GIT_COMMIT=rev\nBOOTSTRAP_CC=gcc\nBOOTSTRAP_CC_VERSION=2\nSDKROOT=/sdk\nMACOS_BOOTSTRAP_ARCH=arm64e'
[[ "$(native_llvm_installed_identity "$old")" == "$(native_llvm_installed_identity "$new")" ]]
for changed in "${new/rev/other}" "${new/\/sdk/\/other}" "${new/arm64e/arm64}"; do
    [[ "$(native_llvm_installed_identity "$old")" != "$(native_llvm_installed_identity "$changed")" ]]
done
'''], check=True)

# LLVM's large executable links retain a separate Ninja pool. Native macOS
# also limits compilation and TableGen work independently to reduce paging.
# Native LLVM pool overrides must stay independent of the ABI cache marker.
assert 'LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"' in bootstrap
assert 'LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"' in bootstrap
assert '[[ -n "${NATIVE_LLVM_COMPILE_JOBS:-}" ]] || LLVM_COMPILE_JOBS=2' in bootstrap
assert '[[ -n "${NATIVE_LLVM_TABLEGEN_JOBS:-}" ]] || LLVM_TABLEGEN_JOBS=1' in bootstrap
assert '"-DLLVM_PARALLEL_COMPILE_JOBS=$LLVM_COMPILE_JOBS"' in bootstrap
assert '"-DLLVM_PARALLEL_TABLEGEN_JOBS=$LLVM_TABLEGEN_JOBS"' in bootstrap
assert 'if [[ "$pool_jobs" == 0 ]]; then' in bootstrap

# Exercise the extracted pool policy without launching a native LLVM build.
# This checks macOS defaults, non-macOS behavior, explicit unlimits, and errors.
pool_policy = bootstrap.split(
    '# Cap expensive LLVM compile and TableGen work independently of -j and links.\n', 1
)[1].split('host_id="$host_tag-$host_platform"', 1)[0]
pool_probe = (
    'set -euo pipefail\n'
    'host_os="${WHP_HOST_OS}"\n'
    'LLVM_LINK_JOBS=2\n'
    'LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"\n'
    'LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"\n'
    + pool_policy
    + 'printf "%s|%s\\n" "${LLVM_COMPILE_JOBS:-unlimited}" '
      '"${LLVM_TABLEGEN_JOBS:-unlimited}"\n'
)
def check_native_pool(host, overrides, expected_output=None):
    env = os.environ.copy()
    for name in ('NATIVE_LLVM_COMPILE_JOBS', 'NATIVE_LLVM_TABLEGEN_JOBS'):
        env.pop(name, None)
    env['WHP_HOST_OS'] = host
    env.update(overrides)
    outcome = subprocess.run(
        ['bash', '-c', pool_probe], env=env, capture_output=True, text=True
    )
    if expected_output is None:
        assert outcome.returncode != 0 and 'must be 0 or a positive integer' in outcome.stderr
    else:
        assert outcome.returncode == 0, outcome.stderr
        assert outcome.stdout.strip() == expected_output

check_native_pool('macos', {}, '2|1')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '', 'NATIVE_LLVM_TABLEGEN_JOBS': ''}, '2|1')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': 'auto', 'NATIVE_LLVM_TABLEGEN_JOBS': 'auto'}, '2|1')
check_native_pool('linux', {}, 'unlimited|unlimited')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '0', 'NATIVE_LLVM_TABLEGEN_JOBS': '0'}, 'unlimited|unlimited')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': '4', 'NATIVE_LLVM_TABLEGEN_JOBS': '2'}, '4|2')
check_native_pool('macos', {'NATIVE_LLVM_COMPILE_JOBS': 'invalid'})
# Standalone macOS must use the shared budget without changing other hosts.
standalone_policy = bootstrap.split(
    '# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-budget-') as tmp:
    scripts = Path(tmp) / 'scripts'
    scripts.mkdir()
    budget = scripts / 'job-budget.py'
    budget.write_text('print(2)\n', encoding='utf-8')
    for host, jobs, expected in (
        ('macos', '', '--parallel 2'),
        ('macos', '3', '--parallel 3'),
        ('linux', '', '--parallel'),
    ):
        env = dict(os.environ, host_os=host, JOBS=jobs, SOURCE_DIR=tmp,
                   PYTHON=shutil.which('python3') or 'python3')
        probe = ('set -euo pipefail\ncmake_parallel_args=(--parallel)\n'
                 'if [[ -n "$JOBS" ]]; then cmake_parallel_args+=("$JOBS"); fi\n'
                 + standalone_policy + 'printf "%s\\n" "${cmake_parallel_args[*]}"\n')
        result = subprocess.run(['bash', '-c', probe], env=env,
                                capture_output=True, text=True, check=True)
        assert result.stdout.strip() == expected, result.stderr
    budget.write_text('print(0)\n', encoding='utf-8')
    env.update(host_os='macos', JOBS='')
    result = subprocess.run(['bash', '-c', probe], env=env,
                            capture_output=True, text=True)
    assert result.returncode != 0 and 'invalid count' in result.stderr

link_job_policies = (
    (bootstrap, 'NATIVE_LLVM_LINK_JOBS'),
    (i386_bootstrap, 'I386_LLVM_LINK_JOBS'),
    (powerpc_bootstrap, 'POWERPC_LLVM_LINK_JOBS'),
)
for llvm_bootstrap, override in link_job_policies:
    assert f'LLVM_LINK_JOBS="${{{override}:-2}}"' in llvm_bootstrap
    assert 'LLVM_PARALLEL_LINK_JOBS=$LLVM_LINK_JOBS' in llvm_bootstrap
    assert f'{override} must be a positive integer' in llvm_bootstrap

# A C++26 failure should not throw away buildable work that can be reused by
# the next incremental invocation. All LLVM bootstrap lanes use Ninja, so ask
# it to exhaust independent build edges before returning a non-zero status.
# This is not continue-on-success: the failed distribution still stops before
# install-distribution.
for llvm_bootstrap, executable in (
    (bootstrap, '"$cmake_cmd"'),
    (i386_bootstrap, '"$whp_llvm_cmake_cmd"'),
    (powerpc_bootstrap, '"$whp_llvm_cmake_cmd"'),
):
    assert (
        executable + ' --build "$LLVM_BUILD_DIR" --target distribution '
        '"${cmake_parallel_args[@]}" -- -k 0'
    ) in llvm_bootstrap
# The separate GNU Binutils/GCC PowerPC source-toolchain bootstrap does not
# have an LLVM CMake distribution target and retains its own validation.

# Windows manifest merging is an opt-in native-host utility, independent of
# QEMU's Meson version.rc resource compiler and Apple's arm64e Mach-O ABI.
# No libxml2 or llvm-mt edge is allowed into the default LLVM distribution.
assert 'LLVM_WINDOWS_MANIFEST="${NATIVE_LLVM_WINDOWS_MANIFEST:-0}"' in bootstrap
assert 'NATIVE_LLVM_WINDOWS_MANIFEST must be 0 or 1' in bootstrap
assert 'llvm_enable_libxml2=OFF' in bootstrap
assert 'llvm_enable_libxml2=FORCE_ON' in bootstrap
assert 'llvm_distribution_components="${llvm_distribution_components};llvm-mt"' in bootstrap
assert '"-DLLVM_ENABLE_LIBXML2=$llvm_enable_libxml2"' in bootstrap
assert 'windows_manifest_tool_usable()' in bootstrap
assert 'windows_manifest_tool_usable "$prefix" || {' in bootstrap
assert '"$prefix/bin/llvm-mt" -manifest "$probe_dir/input.manifest"' in bootstrap
assert 'grep -Fq \'WHP.LLVM\'' in bootstrap

print('native LLVM wiring tests: passed')

# A native LLVM graph must not silently reuse CMake/Ninja state after an LLVM
# source change, even if timestamps do not trigger the RERUN_CMAKE rule.
assert 'WHP_CMAKE_CONFIG_SCHEMA=2' in bootstrap
assert 'LLVM_GIT_COMMIT=%q' in bootstrap
assert 'LLVM_SOURCE_DIR=%q' in bootstrap
assert 'unset CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM' in bootstrap
assert 'unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD' in bootstrap
assert 'unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES' in bootstrap
for stage in ('EXE', 'SHARED', 'MODULE', 'STATIC'):
    assert f'-DCMAKE_{stage}_LINKER_FLAGS_RELEASE=' in bootstrap
assert '-DCMAKE_STATIC_LINKER_FLAGS=' in bootstrap
assert 'unset CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE' in bootstrap
for entry in (
    '-UCMAKE_TOOLCHAIN_FILE', '-UCMAKE_SYSROOT',
    '-UCMAKE_FIND_ROOT_PATH', '-UCMAKE_PROJECT_TOP_LEVEL_INCLUDES',
    '-UCMAKE_C_COMPILER_TARGET', '-UCMAKE_CXX_COMPILER_TARGET',
    '-UCMAKE_ASM_COMPILER_TARGET', '-UCMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN',
    '-UCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN',
):
    assert entry in bootstrap[bootstrap.index('cmake_args=('):], entry
assert 'rm -rf "$LLVM_BUILD_DIR"' not in bootstrap

# Execute the actual native LLVM CMake cache marker, without a full LLVM build.
identity_body = bootstrap.split('cmake_config_identity="$(', 1)[1].split(
    '\n)"\n', 1
)[0]


def native_cmake_identity(revision: str, source_dir: str) -> str:
    script = (
        'set -euo pipefail\n'
        'llvm_revision="$1"\n'
        'LLVM_SOURCE_DIR="$2"\n'
        'bootstrap_cc_version=seed-cc\n'
        'bootstrap_cxx_version=seed-cxx\n'
        'cmake_cmd=cmake\n'
        'cmake_args=(-S /test/llvm -B /test/build -G Ninja)\n'
        'cmake_config_identity="$(\n' + identity_body + '\n)"\n'
        'printf "%s\n" "$cmake_config_identity"\n'
    )
    return subprocess.run(
        ['bash', '-c', script, 'native-llvm-cmake-test', revision, source_dir],
        text=True, capture_output=True, check=True,
    ).stdout


baseline_identity = native_cmake_identity('a' * 40, '/checkout/llvm-project')
assert baseline_identity != native_cmake_identity(
    'b' * 40, '/checkout/llvm-project'
), 'LLVM gitlink drift reused the native CMake graph'
assert baseline_identity != native_cmake_identity(
    'a' * 40, '/different/llvm-project'
), 'LLVM source path drift reused the native CMake graph'

# Run the exact host CMake environment filter with adversarial toolchain and
# generator settings. Host library discovery prefixes must remain unchanged.
cmake_env_isolation = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_ENV_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_ENV_END', 1)[0]
poisoned_cmake_env = {
    **os.environ,
    'CMAKE_TOOLCHAIN_FILE': '/cross/target.cmake',
    'CMAKE_GENERATOR': 'Unix Makefiles',
    'CMAKE_GENERATOR_PLATFORM': 'arm64',
    'CMAKE_PROJECT_TOP_LEVEL_INCLUDES': '/cross/inject.cmake',
    'PKG_CONFIG_SYSROOT_DIR': '/cross/sysroot',
    'PKG_CONFIG_LIBDIR': '/cross/pkgconfig',
    'CMAKE_PREFIX_PATH': '/native/deps',
    'PKG_CONFIG_PATH': '/native/pkgconfig',
}
filtered = subprocess.run(
    [
        'bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
        '\nprintf "%s|%s|%s|%s" "${CMAKE_TOOLCHAIN_FILE-unset}" '
        '"${CMAKE_GENERATOR-unset}" "${CMAKE_PREFIX_PATH-unset}" '
        '"${PKG_CONFIG_PATH-unset}"\n',
    ],
    env=poisoned_cmake_env, text=True, capture_output=True, check=True,
)
assert filtered.stdout == 'unset|unset|/native/deps|/native/pkgconfig'

# The seed compiler admission already ignores foreign headers and loaders.
# The subsequent native LLVM CMake/build phase must reject them as well.
poisoned_include_loader_vars = (
    'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH',
    'OBJC_INCLUDE_PATH', 'OBJCPLUS_INCLUDE_PATH',
    'LD_LIBRARY_PATH', 'LIBS', 'OBJCXXFLAGS', 'ASFLAGS',
)
for name in poisoned_include_loader_vars:
    poisoned_cmake_env[name] = '/foreign/target'
filtered_paths = subprocess.run(
    ['bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
     '\nfor name in CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH '
     'OBJC_INCLUDE_PATH OBJCPLUS_INCLUDE_PATH LD_LIBRARY_PATH '
     'LIBS OBJCXXFLAGS ASFLAGS; do\n'
     '    if [[ ${!name+x} ]]; then printf "leaked: %s\\n" "$name"; '
     'exit 1; fi\n'
     'done\n'],
    env=poisoned_cmake_env, text=True, capture_output=True, check=True,
)
assert filtered_paths.stdout == ''

# Exercise the real environment filter with stale driver/assembler inputs.
foreign_driver_vars = (
    'CLANG_CONFIG_PATH', 'IPHONEOS_DEPLOYMENT_TARGET',
    'TVOS_DEPLOYMENT_TARGET', 'WATCHOS_DEPLOYMENT_TARGET',
    'DRIVERKIT_DEPLOYMENT_TARGET', 'XROS_DEPLOYMENT_TARGET',
    'CMAKE_APPLE_SILICON_PROCESSOR', 'CMAKE_OSX_SYSROOT',
    'CMAKE_OSX_DEPLOYMENT_TARGET', 'ASM', 'ASMFLAGS',
    'CMAKE_ASM_COMPILER_LAUNCHER', 'CMAKE_C_COMPILER_LAUNCHER',
    'CMAKE_CXX_COMPILER_LAUNCHER', 'CMAKE_C_LINKER_LAUNCHER',
    'CMAKE_CXX_LINKER_LAUNCHER',
)
driver_env = dict(poisoned_cmake_env, CLANG_NO_DEFAULT_CONFIG='',
                  SDKROOT='/selected/MacOSX.sdk',
                  MACOSX_DEPLOYMENT_TARGET='27.2',
                  DEVELOPER_DIR='/selected/Developer',
                  NATIVE_LLVM_MACOS_ARCH='arm64e',
                  NATIVE_LLVM_BOOTSTRAP_CC='/selected/clang')
driver_env.update(dict.fromkeys(foreign_driver_vars, '/foreign'))
filtered_driver = subprocess.run(
    ['bash', '-c', 'set -euo pipefail\n' + cmake_env_isolation +
     '\nfor name in "$@"; do\n'
     '    if [[ ${!name+x} ]]; then echo "leaked: $name"; exit 1; fi\n'
     'done\n'
     'printf "%s|%s|%s|%s|%s|%s|%s|%s" "$CLANG_NO_DEFAULT_CONFIG" '
     '"$SDKROOT" "$MACOSX_DEPLOYMENT_TARGET" "$DEVELOPER_DIR" '
     '"$NATIVE_LLVM_MACOS_ARCH" "$NATIVE_LLVM_BOOTSTRAP_CC" '
     '"$CMAKE_PREFIX_PATH" "$PKG_CONFIG_PATH"\n',
     'whp-llvm-driver-env', *foreign_driver_vars],
    env=driver_env, text=True, capture_output=True, check=True,
)
assert filtered_driver.stdout == (
    '1|/selected/MacOSX.sdk|27.2|/selected/Developer|arm64e|'
    '/selected/clang|/native/deps|/native/pkgconfig'
)
assert 'export SDKROOT="$sdkroot" MACOSX_DEPLOYMENT_TARGET="$deployment_target"' in bootstrap

# A matching marker must not hide an injected cross-toolchain cache entry.
cache_guard = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END', 1)[0]
assert 'native_llvm_cmake_cache_clean; then' in bootstrap
with tempfile.TemporaryDirectory(prefix='whp-llvm-cmake-guard-') as td:
    cache = Path(td) / 'CMakeCache.txt'

    def cache_clean(args=()) -> bool:
        values = ' '.join(shlex.quote(arg) for arg in args)
        result = subprocess.run(
            ['bash', '-c',
             'set -euo pipefail\nLLVM_BUILD_DIR="$1"\n' +
             f'cmake_args=({values})\n' +
             cache_guard + '\nnative_llvm_cmake_cache_clean',
             'whp-llvm-cmake-guard', td],
            text=True, capture_output=True, check=False,
        )
        return result.returncode == 0

    cache.write_text('CMAKE_GENERATOR:INTERNAL=Ninja\n', encoding='utf-8')
    assert cache_clean(), 'valid native Ninja graph was rejected'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_TOOLCHAIN_FILE:FILEPATH=/foreign/target.cmake\n',
        encoding='utf-8',
    )
    assert not cache_clean(), 'foreign toolchain cache entry was reused'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Unix Makefiles\n', encoding='utf-8',
    )
    assert not cache_clean(), 'non-Ninja generator cache was reused'
    for stale in (
        'CMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=-arch x86_64',
        'CMAKE_SHARED_LINKER_FLAGS_RELEASE:STRING=-Wl,-rpath,/cross/lib',
        'CMAKE_MODULE_LINKER_FLAGS_RELEASE:STRING=-fsanitize=address',
        'CMAKE_STATIC_LINKER_FLAGS_RELEASE:STRING=-arch x86_64',
        'CMAKE_EXE_LINKER_FLAGS:STRING=-Wl,-rpath,/target/lib',
        'CMAKE_SHARED_LINKER_FLAGS:STRING=-fuse-ld=lld',
        'CMAKE_STATIC_LINKER_FLAGS:STRING=--plugin=/foreign/lto.so',
        'CMAKE_C_COMPILER_TARGET:STRING=x86_64-unknown-linux-gnu',
        'CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN:PATH=/foreign/cross',
        'CMAKE_APPLE_SILICON_PROCESSOR:STRING=x86_64',
        'CMAKE_ASM_COMPILER_LAUNCHER:STRING=/foreign/launcher',
        'CMAKE_C_LINKER_LAUNCHER:STRING=/foreign/linker',
        'CMAKE_CXX_LINKER_LAUNCHER:STRING=/foreign/linker',
    ):
        cache.write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\n' + stale + '\n',
            encoding='utf-8',
        )
        assert not cache_clean(), f'poisoned native LLVM cache reused: {stale}'
    cache.write_text(
        'CMAKE_GENERATOR:INTERNAL=Ninja\n'
        'CMAKE_EXE_LINKER_FLAGS:STRING=\n'
        'CMAKE_SHARED_LINKER_FLAGS:STRING=\n'
        'CMAKE_MODULE_LINKER_FLAGS:STRING=\n'
        'CMAKE_STATIC_LINKER_FLAGS:STRING=\n'
        'CMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=\n',
        encoding='utf-8',
    )
    assert cache_clean(), 'a sanitized native linker cache was rejected'

    # A correct marker does not authenticate CMakeCache.txt. Every protected
    # value must still agree with the actual intended -D arguments, including
    # arm64e versus arm64, deployment version, SDK and cache launcher.
    wanted = {
        'CMAKE_OSX_ARCHITECTURES': ('STRING', 'arm64e'),
        'CMAKE_OSX_SYSROOT': ('PATH', '/sdk/MacOSX.sdk'),
        'CMAKE_OSX_DEPLOYMENT_TARGET': ('STRING', '27.2'),
        'LLVM_HOST_TRIPLE': ('STRING', 'arm64e-apple-macosx27.2'),
        'LLVM_DEFAULT_TARGET_TRIPLE': ('STRING', 'arm64e-apple-macosx27.2'),
        'CLANG_DEFAULT_LINKER': ('STRING', ''),
        'LLVM_ENABLE_LTO': ('BOOL', 'OFF'),
        'LLVM_ENABLE_PROJECTS': ('STRING', 'clang;lld'),
        'CMAKE_C_COMPILER_LAUNCHER': ('STRING', '/cache/sccache'),
        'CMAKE_CXX_COMPILER_LAUNCHER': ('STRING', '/cache/sccache'),
        'CMAKE_C_FLAGS_RELEASE': ('STRING', '-O2 -arch arm64e'),
        'CMAKE_C_COMPILER': ('FILEPATH', '/compiler/clang'),
        'CMAKE_CXX_COMPILER': ('FILEPATH', '/compiler/clang++'),
        'CMAKE_AR': ('FILEPATH', '/bin/llvm-ar'),
        'RUNTIMES_CMAKE_ARGS': ('UNINITIALIZED', '-DCMAKE_OSX_ARCHITECTURES=arm64e;-DCOMPILER_RT_ENABLE_IOS=OFF'),
    }
    options = tuple(f'-D{key}={value}' for key, (_, value) in wanted.items())
    def write_expected(overrides=None, omit=(), duplicate=None):
        values = dict(wanted)
        values.update(overrides or {})
        cache_lines = ['CMAKE_GENERATOR:INTERNAL=Ninja']
        for key, (kind, value) in values.items():
            if key not in omit:
                cache_lines.append(f'{key}:{kind}={value}')
        if duplicate:
            cache_lines.append(duplicate)
        cache.write_text('\n'.join(cache_lines) + '\n', encoding='utf-8')

    write_expected()
    assert cache_clean(options), 'matching protected CMake cache was rejected'
    for key, (kind, value), poisoned_value in (
        ('LLVM_HOST_TRIPLE', wanted['LLVM_HOST_TRIPLE'], 'aarch64-apple-darwin27.2'),
        ('LLVM_DEFAULT_TARGET_TRIPLE', wanted['LLVM_DEFAULT_TARGET_TRIPLE'], 'aarch64-apple-macosx27.2'),
        ('CLANG_DEFAULT_LINKER', wanted['CLANG_DEFAULT_LINKER'], 'lld'),
        ('CMAKE_OSX_ARCHITECTURES', wanted['CMAKE_OSX_ARCHITECTURES'], 'arm64'),
        ('CMAKE_OSX_DEPLOYMENT_TARGET', wanted['CMAKE_OSX_DEPLOYMENT_TARGET'], '27.3'),
        ('CMAKE_OSX_SYSROOT', wanted['CMAKE_OSX_SYSROOT'], '/foreign/iPhoneOS.sdk'),
        ('LLVM_ENABLE_LTO', wanted['LLVM_ENABLE_LTO'], 'Thin'),
        ('CMAKE_C_COMPILER_LAUNCHER', wanted['CMAKE_C_COMPILER_LAUNCHER'], '/foreign/wrapper'),
        ('CMAKE_C_FLAGS_RELEASE', wanted['CMAKE_C_FLAGS_RELEASE'], '-O3 -arch x86_64'),
        ('CMAKE_C_COMPILER', wanted['CMAKE_C_COMPILER'], '/foreign/clang'),
        ('CMAKE_AR', wanted['CMAKE_AR'], '/foreign/ar'),
        ('RUNTIMES_CMAKE_ARGS', wanted['RUNTIMES_CMAKE_ARGS'], '-DCMAKE_OSX_ARCHITECTURES=arm64'),
    ):
        write_expected({key: (kind, poisoned_value)})
        assert not cache_clean(options), f'poisoned {key} reused'
    for key in ('LLVM_HOST_TRIPLE', 'CMAKE_C_COMPILER_LAUNCHER'):
        write_expected(omit=(key,))
        assert not cache_clean(options), f'missing {key} reused'
    write_expected(duplicate='LLVM_HOST_TRIPLE:STRING=aarch64-apple-macosx27.2')
    assert not cache_clean(options), 'duplicate CMake target entry reused'
    write_expected()
    assert cache_clean(options), 'restored CMake cache did not validate'

# Prove shortcut precedence with the actual native seed-selection fragment.
# Inherited CC_FOR_BUILD and CXX_FOR_BUILD are both revalidated through the
# native C and C++ adapter probes before LLVM's ABI/triple admission. Explicit
# LLVM overrides still take precedence over default compiler discovery.
native_seed_selection = bootstrap.split(
    '# WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_SEED_SELECTION_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-seed-choice-') as td:
    root = Path(td)
    log = root / 'calls'
    (root / 'seeds').mkdir()
    for lang, adapter, override in (
        ('c', 'cc.sh', 'WHP_CC_SEED'),
        ('cxx', 'cxx.sh', 'WHP_CXX_SEED'),
    ):
        script = root / 'seeds' / adapter
        command = '--print-cc' if lang == 'c' else '--print-cxx'
        script.write_text(
            '#!/bin/sh\n'
            'printf "%s\\n" "' + adapter + '" >> "$WHP_LLVM_TEST_SEED_CALLS"\n'
            '[ "$1" = "' + command + '" ] || exit 81\n'
            'case "$' + override + '" in\n'
            '  FAIL) exit 82 ;;\n'
            '  "") printf "/mock/default-' + lang + '\\n" ;;\n'
            '  /*) printf "%s\\n" "$' + override + '" ;;\n'
            '  *) printf "/mock/%s\\n" "$' + override + '" ;;\n'
            'esac\n', encoding='utf-8',
        )
        script.chmod(0o755)

    def selected(cc='', cxx='', override_cc='', override_cxx=''):
        log.unlink(missing_ok=True)
        env = dict(os.environ, SOURCE_DIR=str(root),
                   WHP_LLVM_TEST_SEED_CALLS=str(log),
                   CC_FOR_BUILD=cc, CXX_FOR_BUILD=cxx,
                   NATIVE_LLVM_BOOTSTRAP_CC=override_cc,
                   NATIVE_LLVM_BOOTSTRAP_CXX=override_cxx)
        result = subprocess.run(
            ['bash', '-c', 'set -euo pipefail\n' +
             native_seed_selection +
             '\nprintf "%s|%s\\n" "$bootstrap_cc" "$bootstrap_cxx"\n'],
            env=env, text=True, capture_output=True, check=False,
        )
        calls = log.read_text().splitlines() if log.exists() else []
        return result, calls

    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/known/cc|/known/cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], 'LLVM skipped inherited C/C++ ABI revalidation'
    chosen, calls = selected(cc='/known/cc')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/known/cc|/mock/default-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected()
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/mock/default-c|/mock/default-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cc='explicit-cc',
                             override_cxx='explicit-cxx')
    assert chosen.returncode == 0, chosen.stderr
    assert chosen.stdout == '/mock/explicit-cc|/mock/explicit-cxx\n'
    assert calls == ['cc.sh', 'cxx.sh'], calls
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cc='FAIL')
    assert chosen.returncode != 0
    assert calls == ['cc.sh'], 'bad C override fell through to default'
    chosen, calls = selected(cc='/known/cc', cxx='/known/cxx',
                             override_cxx='FAIL')
    assert chosen.returncode != 0
    assert calls == ['cc.sh', 'cxx.sh'], 'bad C++ override fell through to default'

print('native LLVM compiler-role shortcut regressions: passed')
