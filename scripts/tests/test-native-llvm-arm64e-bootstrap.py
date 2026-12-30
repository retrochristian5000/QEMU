#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from pathlib import Path
import os
import sys
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BOOTSTRAP = ROOT / 'scripts' / 'bootstrap-native-clang.bash'

text = BOOTSTRAP.read_text(encoding='utf-8')

# Native LLVM is a host tool, so its Darwin architecture policy is independent
# from QEMU TCG's WHP_MACOS_ARCH=auto safety gate. Apple Silicon auto must
# always use the normal macOS arm64 ABI, even when arm64e is available.
# Explicit arm64e remains gated by C/C++ ABI + pointer-authentication probes.
assert 'NATIVE_LLVM_MACOS_ARCH' in text
assert 'compiler_supports_macos_arch()' in text
assert 'sdk_real_path="$(cd "$sdkroot" && pwd -P)" || exit 1' in text
assert 'MacOSX*.sdk) ;;' in text
assert 'native LLVM host build requires a MacOSX.sdk' in text
# Even a successfully executed arm64e main() can conceal missing compiler
# pointer-authentication semantics. Both C and C++ probes must check the ABI
# and exercise an authenticated indirect function-pointer call.
arch_probe = text.split('compiler_supports_macos_arch()', 1)[1].split(
    'if [[ "$host_os" == macos ]]; then', 1
)[0]
assert 'arm64e)' in arch_probe
assert 'arm64)' in arch_probe
assert 'x86_64)' in arch_probe
assert '#if !defined(__arm64e__) || !defined(__PTRAUTH__)' in arch_probe
assert '#if !__has_feature(ptrauth_calls)' in arch_probe
assert 'int (*volatile callback)(void)' in arch_probe
assert 'return callback();' in arch_probe
assert 'requested_macos_arch="${NATIVE_LLVM_MACOS_ARCH:-auto}"' in text
arch_selection = text.split('case "$requested_macos_arch" in', 2)[2]
auto_block = arch_selection.split('auto)', 1)[1].split(';;', 1)[0]
assert 'darwin_cmake_arch=arm64' in auto_block
assert 'darwin_cmake_arch=arm64e' not in auto_block
assert 'compiler_supports_macos_arch' not in auto_block
# The shell combines the C and C++ probes with || across two lines.
# Match the compound condition while tolerating harmless whitespace changes.
import re
assert re.search(
    r'if\s+!\s+compiler_supports_macos_arch\s+"\$bootstrap_cc"\s+c\s+"\$darwin_cmake_arch"\s*\|\|\s*'
    r'!\s+compiler_supports_macos_arch\s+"\$bootstrap_cxx"\s+c\+\+\s+"\$darwin_cmake_arch"\s*;\s*then',
    text,
) is not None
assert 'darwin_cmake_arch=arm64e' in text
assert 'darwin_cmake_arch=arm64' in text
assert 'WHP native LLVM macOS arch:' in text
# Unlike the QEMU wrapper, a direct LLVM bootstrap used to have no explicit
# Apple Silicon macOS 11 deployment floor before CMake and compiler-rt.
assert '"$host_tag" == aarch64' in text
assert '10#${deployment_target%%.*} < 11' in text
assert 'native LLVM arm64/arm64e deployment target must be macOS 11.0 or newer' in text

assert '"$output" >"$log" 2>&1' in text
assert '#include <TargetConditionals.h>' in arch_probe
assert 'sizeof(void *) == 8 && sizeof(long) == 8' in arch_probe
assert 'compiler did not select native arm64 Mach-O ABI' in arch_probe
assert 'compiler did not select native x86_64 Mach-O ABI' in arch_probe
assert 'ABI compile/link failed' in arch_probe
assert 'ABI executable failed' in arch_probe

# The selected Mach-O ABI must be part of the cached toolchain identity so an
# older arm64 toolchain cannot be reused after an arm64e-capable host switches.
assert 'MACOS_BOOTSTRAP_ARCH=$darwin_cmake_arch' in text
assert 'WHP_CLANG_VERBOSE must be 0 or 1' in text
assert "llvm_bootstrap_cflags+=' -v'" in text
assert "llvm_bootstrap_cxxflags+=' -v'" in text
assert text.index("llvm_bootstrap_cflags+=' -v'") < text.index(
    'CMAKE_C_FLAGS_RELEASE=$llvm_bootstrap_cflags')
assert text.index("llvm_bootstrap_cxxflags+=' -v'") < text.index(
    'CMAKE_CXX_FLAGS_RELEASE=$llvm_bootstrap_cxxflags')
assert 'LLVM_HOST_ALLOCATOR=$llvm_host_allocator' in text
assert 'LLVM_JEMALLOC_SHA256=$llvm_jemalloc_sha256' in text
assert '-DLLVM_JEMALLOC_LIBRARY=$llvm_jemalloc_library' in text
assert 'llvm_profile_id="$host_id$llvm_allocator_suffix"' in text
assert 'LLVM_HOST_ALLOCATOR LLVM_JEMALLOC_LIBRARY' in text

# The actual profile resolver uses the selected ABI, not the uname CPU
# family. Exercise fresh profiles, interrupted builds, cached installs,
# mismatched/duplicate metadata, allocator variants and explicit overrides.
profile_block = text.split(
    '# WHP_NATIVE_LLVM_PROFILE_DIR_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_PROFILE_DIR_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-profile-') as scratch:
    root = Path(scratch)
    fake_python = root / 'python'
    fake_python.write_text('#!/bin/sh\nprintf "%s\\n" "$WHP_TEST_COMPONENT"\n')
    fake_python.chmod(0o755)
    from shutil import rmtree

    def resolve_profile(arch, cache=None, marker=None, suffix='', new=False,
                        overrides=None, host='macos'):
        component = root / 'component'
        if component.exists():
            rmtree(component)
        tag = 'aarch64'
        platform = 'apple-darwin' if host == 'macos' else 'linux'
        legacy = component / f'{tag}-{platform}{suffix}'
        named = component / f'{arch}-{platform}{suffix}'
        if cache is not None:
            cache_file = legacy / 'work/llvm-build/CMakeCache.txt'
            cache_file.parent.mkdir(parents=True)
            cache_file.write_text(cache)
        if marker is not None:
            marker_file = legacy / 'install/.whp-native-llvm'
            marker_file.parent.mkdir(parents=True)
            marker_file.write_text(marker)
        if new:
            named.mkdir(parents=True)
        env = dict(os.environ)
        for var in ('NATIVE_LLVM_DIR', 'NATIVE_LLVM_WORK_DIR',
                    'NATIVE_LLVM_BUILD_DIR'):
            env.pop(var, None)
        env.update({
            'PYTHON': str(fake_python), 'WHP_TEST_COMPONENT': str(component),
            'SOURCE_DIR': str(root), 'host_kernel': 'Darwin',
            'host_arch': 'arm64', 'host_tag': tag, 'host_platform': platform,
            'host_id': f'{tag}-{platform}', 'host_os': host,
            'darwin_cmake_arch': arch, 'llvm_allocator_suffix': suffix,
        })
        env.update(overrides or {})
        result = subprocess.run(
            ['bash', '-euc', profile_block +
             '\nprintf "%s\\n" "$TOOLCHAIN_DIR" "$TOOLCHAIN_WORK_DIR" "$LLVM_BUILD_DIR"'],
            env=env, capture_output=True, text=True, check=True,
        )
        return tuple(Path(line) for line in result.stdout.splitlines()), legacy, named

    for arch in ('arm64', 'arm64e'):
        same_cache = f'CMAKE_OSX_ARCHITECTURES:STRING={arch}\n'
        same_marker = f'MACOS_BOOTSTRAP_ARCH={arch}\n'
        other = 'arm64e' if arch == 'arm64' else 'arm64'
        other_cache = f'CMAKE_OSX_ARCHITECTURES:STRING={other}\n'
        other_marker = f'MACOS_BOOTSTRAP_ARCH={other}\n'
        for cache, marker, new, reuse in (
            (None, None, False, False),
            (same_cache, None, False, True),
            (None, same_marker, False, True),
            (same_cache, same_marker, False, True),
            (other_cache, None, False, False),
            (None, other_marker, False, False),
            (same_cache, other_marker, False, False),
            (same_cache + same_cache, None, False, False),
            (None, same_marker + same_marker, False, False),
            (same_cache.replace(arch, 'arm64;arm64e'), None, False, False),
            (same_cache, same_marker, True, False),
        ):
            for suffix in ('', '-jemalloc'):
                paths, legacy, named = resolve_profile(
                    arch, cache, marker, suffix, new)
                selected = legacy if reuse else named
                assert paths == (selected / 'install', selected / 'work',
                                 selected / 'work/llvm-build'), paths
    paths, legacy, named = resolve_profile('arm64e',
        'CMAKE_OSX_ARCHITECTURES:STRING=arm64e\n',
        overrides={'NATIVE_LLVM_DIR': '/explicit/install',
                   'NATIVE_LLVM_WORK_DIR': '/explicit/work',
                   'NATIVE_LLVM_BUILD_DIR': '/explicit/build'})
    assert paths == (Path('/explicit/install'), Path('/explicit/work'),
                     Path('/explicit/build')), paths
    paths, legacy, named = resolve_profile('arm64', host='linux')
    assert paths == (legacy / 'install', legacy / 'work',
                     legacy / 'work/llvm-build'), paths


# CMake's parent graph and compiler-rt ExternalProjects must consume the same
# selected architecture; otherwise clang could be arm64e while its runtimes are
# silently built for a different ABI.
assert text.count('-DCMAKE_OSX_ARCHITECTURES=$darwin_cmake_arch') >= 2

# LLVM's CMake-side check must consume CMake's configured Apple target and
# effective compiler predefines, not infer an arm64e ABI from host hardware.
llvm_cmake = ROOT / 'toolchains' / 'llvm-project' / 'llvm' / 'CMakeLists.txt'
llvm_config = ROOT / 'toolchains' / 'llvm-project' / 'llvm' / 'cmake' / 'config-ix.cmake'
if llvm_cmake.is_file() and llvm_config.is_file():
    cmake_text = llvm_cmake.read_text(encoding='utf-8')
    config_text = llvm_config.read_text(encoding='utf-8')
    assert 'CMAKE_SYSTEM_NAME STREQUAL "Darwin"' in cmake_text
    assert 'NOT CMAKE_CROSSCOMPILING' in cmake_text
    assert 'CMAKE_OSX_ARCHITECTURES STREQUAL "arm64e"' in cmake_text
    assert 'CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"' in cmake_text
    assert 'CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64"' in cmake_text
    assert '#if !defined(__arm64e__) || !defined(__PTRAUTH__)' in cmake_text
    assert 'check_cxx_source_compiles' in cmake_text
    assert 'check_cxx_source_compiles("${_llvm_macos_cxx_sdk_check}"' in cmake_text
    assert 'set(_llvm_macos_cxx_sdk_check "${_llvm_macos_sdk_check}")' in cmake_text
    assert '#include <cstddef>' in cmake_text
    assert '#include <memory>' in cmake_text
    # A backslash-continued #if can lose its continuation in CMake's
    # try_compile source string and reject an otherwise valid macOS SDK.
    sdk_probe_source = cmake_text.split('set(_llvm_macos_sdk_check [[', 1)[1].split(']])', 1)[0]
    assert '\\' + '\n' not in sdk_probe_source
    assert 'LLVM_HOST_TRIPLE' in config_text
    assert 'CMAKE_HOST_APPLE AND CMAKE_SYSTEM_NAME STREQUAL "Darwin"' in config_text
    assert 'Native macOS LLVM host triple must describe macOS/Darwin' in config_text

# Apple SME runtime assembly must test its driver spelling for the selected
# ABI, not hard-code a spelling independently of the capability probe.
compiler_rt_builtins = (
    ROOT / 'toolchains' / 'llvm-project' / 'compiler-rt' / 'lib' / 'builtins'
    / 'CMakeLists.txt'
)
if compiler_rt_builtins.is_file():
    compiler_rt_text = compiler_rt_builtins.read_text(encoding='utf-8')
    assert 'foreach(march -march=armv8.3-a+sme2 -march=armv8.3a+sme2)' in compiler_rt_text
    assert 'set(apple_sme_arch_flags -arch ${arch})' in compiler_rt_text
    assert 'FLAGS ${apple_sme_arch_flags} ${march} -x assembler' in compiler_rt_text
    assert 'COMPILE_FLAGS "${apple_sme_march}"' in compiler_rt_text
    assert 'SOURCE "pacia x0, x1\\nsmstart\\nldr zt0, [sp]"' in compiler_rt_text
    apple_sme_source = compiler_rt_builtins.parent / 'aarch64/arm_apple_sme_abi.s'
    assert '.arch armv8.3-a+sme2' in apple_sme_source.read_text(encoding='utf-8')


    # Exercise the actual flag-selection block, without needing an Apple SDK.
    selection = compiler_rt_text.split(
        '    set(apple_sme_probe_archs ${CMAKE_OSX_ARCHITECTURES})', 1
    )[1].split('    list(APPEND aarch64_SOURCES aarch64/arm_apple_sme_abi.s)', 1)[0]
    selection = 'set(apple_sme_probe_archs ${CMAKE_OSX_ARCHITECTURES})' + selection
    with tempfile.TemporaryDirectory(prefix='whp-sme-march-') as td:
        script = Path(td) / 'probe.cmake'
        script.write_text(
            'cmake_minimum_required(VERSION 3.20)\n'
            'set(CMAKE_OSX_ARCHITECTURES "arm64;arm64e")\n'
            'function(try_compile_only output)\n'
            '  list(FIND ARGN "-arch" arch_index)\n'
            '  if(arch_index LESS 0)\n'
            '    message(FATAL_ERROR "missing ABI")\n'
            '  endif()\n'
            '  math(EXPR arch_index "${arch_index}+1")\n'
            '  list(GET ARGN ${arch_index} arch)\n'
            '  if("-march=armv8.3-a+sme2" IN_LIST ARGN)\n'
            '    set(kind canonical)\n'
            '  elseif("-march=armv8.3a+sme2" IN_LIST ARGN)\n'
            '    set(kind legacy)\n'
            '  else()\n'
            '    message(FATAL_ERROR "missing march")\n'
            '  endif()\n'
            '  message(STATUS "probe=${arch}:${kind}")\n'
            '  if(MODE STREQUAL "neither" OR\n'
            '     (MODE STREQUAL "legacy" AND kind STREQUAL "canonical" AND arch STREQUAL "arm64e"))\n'
            '    set(${output} FALSE PARENT_SCOPE)\n'
            '  else()\n'
            '    set(${output} TRUE PARENT_SCOPE)\n'
            '  endif()\n'
            'endfunction()\n' + selection +
            '\nmessage(STATUS "selected=${apple_sme_march}")\n',
            encoding='utf-8',
        )
        for mode, expected in (
            ('canonical', '-march=armv8.3-a+sme2'),
            ('legacy', '-march=armv8.3a+sme2'),
            ('neither', None),
        ):
            result = subprocess.run(
                ['cmake', '-DMODE=' + mode, '-P', str(script)],
                text=True, capture_output=True, check=False, timeout=30,
            )
            if expected:
                assert result.returncode == 0, result.stderr
                assert 'selected=' + expected in result.stdout, result.stdout
                assert 'probe=arm64e:' in result.stdout, result.stdout
                assert 'probe=arm64:' in result.stdout, result.stdout
            else:
                assert result.returncode != 0
                assert 'neither -march=armv8.3-a+sme2' in result.stderr, result.stderr

# The installed compiler must be smoke-tested with the ABI selected for the
# toolchain itself.  A plain clang invocation defaults back to arm64 on macOS
# and would therefore fail to prove that an arm64e bootstrap can compile C.
assert 'smoke_arch_args=(' in text
assert '-arch "$darwin_cmake_arch"' in text
assert '"${smoke_arch_args[@]}"' in text
assert '#ifndef __arm64e__' in text
assert 'whp_arm64e_fp' in text
assert '#if !defined(__PTRAUTH__) || !__has_feature(ptrauth_calls)' in text
assert 'whp_arm64e_cxx_smoke' in text

# LLD ARM64e support is admitted by an authenticated-relocation link probe,
# not by architecture spelling, a trivial link, or an old blanket prohibition.
assert 'whp_bootstrap_arm64e_lld_auth_probe()' in text
assert 'WHP_ARM64E_USE_LLD="${WHP_ARM64E_USE_LLD:-0}"' in text
probe = (ROOT / 'scripts' / 'whp-build' / 'arm64e-lld-probe.bash').read_text(encoding='utf-8')
assert 'arm64e-lld-probe.bash' in text
assert '.quad _whp_auth_target@AUTH(ia,42,addr)' in probe
assert 'DYLD_CHAINED_PTR_ARM64E_USERLAND24' in probe
# The otool-style driver shares llvm-objdump's decoder and should provide a
# second public Mach-O inspection interface without replacing PAC bit tests.
assert 'llvm-otool' in probe
assert ' -chained_fixups ' in probe
assert ' -dyld_info ' in probe
assert 'bootstrap_lld_arch_ok=0' in text
assert '"$WHP_ARM64E_USE_LLD" == 1' in text
assert '"$bootstrap_lld_arch_ok" == 1' in text
assert text.index('whp_bootstrap_arm64e_lld_auth_probe()') < text.index('-fuse-ld=lld')

print('native LLVM arm64e bootstrap policy: verified')

# Execute the actual Apple architecture selection with synthetic ABI
# validators. A requested arm64e build used to probe both compilers twice.
# The same verified C/C++ pair can be reused only inside that invocation.
arch_begin = text.index(
    'if [[ "$host_os" == macos ]]; then\n'
    '    # Only a successful explicit arm64e C *and* C++ admission'
)
arch_end = text.index('\ncompiler_supports_cxx_standard()', arch_begin)
arch_selection = text[arch_begin:arch_end]
with tempfile.TemporaryDirectory(prefix='whp-llvm-arm64e-once-') as td:
    probe_log = Path(td) / 'arch-probes'

    def run_arch(requested: str, reject=''):
        probe_log.unlink(missing_ok=True)
        env = {
            **os.environ, 'NATIVE_LLVM_MACOS_ARCH': requested,
            'WHP_LLVM_ARCH_LOG': str(probe_log),
            'WHP_LLVM_ARCH_REJECT': reject,
        }
        shell = (
            'set -euo pipefail\n'
            'host_os=macos\nhost_tag=aarch64\n'
            'bootstrap_cc=/mock/native-c\nbootstrap_cxx=/mock/native-cxx\n'
            'sdkroot=/mock/MacOSX.sdk\ndeployment_target=15.0\n'
            'sdk_header_sha256=fixture-digest\n'
            'darwin_arm64e_compat_builtins=OFF\n'
            'llvm_tsan_libffi=OFF\nllvm_tsan_objcxx=OFF\n'
            'llvm_tsan_objc=OFF\nllvm_build_sanitizers=OFF\n'
            'compiler_cache_cmd=""\n'
            'compiler_supports_macos_arch() {\n'
            '  printf "%s|%s\\n" "$2" "$3" >> "$WHP_LLVM_ARCH_LOG"\n'
            '  [[ "$2" != "$WHP_LLVM_ARCH_REJECT" ]]\n'
            '}\n' + arch_selection +
            '\nprintf "selected=%s\\n" "$darwin_cmake_arch"\n'
        )
        result = subprocess.run(
            ['bash', '-c', shell], env=env, text=True,
            capture_output=True, check=False,
        )
        calls = probe_log.read_text().splitlines() if probe_log.exists() else []
        return result, calls

    passing, calls = run_arch('arm64e')
    assert passing.returncode == 0, passing.stderr
    assert passing.stdout == 'selected=arm64e\n', passing.stdout
    assert calls == ['c|arm64e', 'c++|arm64e'], calls
    passing, calls = run_arch('auto')
    assert passing.returncode == 0, passing.stderr
    assert calls == ['c|arm64', 'c++|arm64'], calls
    failing, calls = run_arch('arm64e', reject='c++')
    assert failing.returncode != 0
    assert calls == ['c|arm64e', 'c++|arm64e'], calls
    assert 'unsupported' in failing.stderr, failing.stderr

print('native LLVM one-shot arm64e C/C++ probe: verified')


# Exercise the actual bootstrap ABI function with a controlled compiler
# driver. Static string checks cannot establish that the selected ISA is
# included in the compilation source or that failures remain diagnosable.
arch_function = (
    'compiler_supports_macos_arch()\n{' +
    text.split('compiler_supports_macos_arch()\n{', 1)[1].split(
        '\nif [[ "$host_os" == macos ]]; then', 1
    )[0]
)
with tempfile.TemporaryDirectory(prefix='whp-llvm-abi-stage-') as td:
    root = Path(td)
    fake_cc = root / 'mock-cc'
    source_file = root / 'source.c'
    fake_cc.write_text(
        '#!/bin/sh\n'
        'out=""\n'
        'while [ "$#" -gt 0 ]; do\n'
        '  case "$1" in\n'
        '    -o) out=$2; shift 2 ;;\n'
        '    *) shift ;;\n'
        '  esac\n'
        'done\n'
        'cat > "$WHP_ABI_SOURCE_LOG"\n'
        'if [ "$WHP_ABI_MOCK_MODE" = compile ]; then\n'
        '  echo "WHP_MOCK_ABI_COMPILE_LINK_FAILURE" >&2\n'
        '  exit 61\n'
        'fi\n'
        'cat > "$out" <<\'SOURCE\'\n'
        '#!/bin/sh\n'
        'if [ "$WHP_ABI_MOCK_MODE" = execute ]; then\n'
        '  echo "WHP_MOCK_ABI_EXEC_FAILURE" >&2\n'
        '  exit 62\n'
        'fi\n'
        'exit 0\n'
        'SOURCE\n'
        'chmod +x "$out"\n',
        encoding='utf-8',
    )
    fake_cc.chmod(0o755)

    def run_probe(arch: str, language='c', mode='ok'):
        source_file.unlink(missing_ok=True)
        env = dict(
            os.environ, TMPDIR=str(root),
            WHP_ABI_SOURCE_LOG=str(source_file),
            WHP_ABI_MOCK_MODE=mode,
        )
        shell = (
            'set -euo pipefail\n'
            'sdkroot=/mock/MacOSX.sdk\n'
            'deployment_target=26.0\n' + arch_function +
            '\ncompiler_supports_macos_arch "$1" "$2" "$3"\n'
        )
        result = subprocess.run(
            ['bash', '-c', shell, 'whp-abi-probe', str(fake_cc),
             language, arch],
            env=env, text=True, capture_output=True, check=False,
        )
        # No successful or rejected native probe may leak temporary files.
        assert not list(root.glob('whp-native-llvm-arch.*'))
        return result, (
            source_file.read_text(encoding='utf-8')
            if source_file.exists() else ''
        )

    for arch, arch_guard in (
        ('arm64', '#if !defined(__aarch64__) || defined(__arm64e__)'),
        ('arm64e', '#if !defined(__arm64e__) || !defined(__PTRAUTH__)'),
        ('x86_64', '#if !defined(__x86_64__) || defined(__arm64e__)'),
    ):
        for language in ('c', 'c++'):
            outcome, c_source = run_probe(arch, language)
            assert outcome.returncode == 0, (arch, language, outcome.stderr)
            assert arch_guard in c_source, (arch, language, c_source)
            assert '#include <TargetConditionals.h>' in c_source
            assert 'sizeof(void *) == 8 && sizeof(long) == 8' in c_source
            assert ('int (*volatile callback)(void)' in c_source) == (
                arch == 'arm64e'
            )

    failed, _ = run_probe('arm64', 'c', 'compile')
    assert failed.returncode != 0
    assert 'ABI compile/link failed (exit 61)' in failed.stderr
    assert 'WHP_MOCK_ABI_COMPILE_LINK_FAILURE' in failed.stderr
    assert 'SDK: /mock/MacOSX.sdk' in failed.stderr
    assert 'deployment: 26.0' in failed.stderr

    failed, _ = run_probe('arm64e', 'c++', 'execute')
    assert failed.returncode != 0
    assert 'ABI executable failed (exit 62)' in failed.stderr
    assert 'WHP_MOCK_ABI_EXEC_FAILURE' in failed.stderr

    failed, _ = run_probe('other')
    assert failed.returncode != 0
    assert 'unsupported native LLVM macOS ABI probe architecture' in failed.stderr

print('native LLVM C/C++ ABI-stage failure diagnostics: verified')


# Exercise the actual installed-toolchain ABI gates without a macOS runner.
# These fake executables emulate llvm-lipo and the compiler object writer;
# native CI runs the same gates against genuine Mach-O files.
assert "native_llvm_macos_executables_usable \"$prefix\"" in text
assert "native_llvm_macos_default_objects_usable \"$prefix\"" in text
assert 'darwin_runtimes_cmake_args="$darwin_external_cmake_args;-DLLVM_MACOS_EXPLICIT_DEFAULT_TRIPLE=ON' in text
abi_functions = text.split("\nnative_llvm_macos_binary_matches()\n", 1)[1].split(
    "\nusable()\n", 1)[0]
abi_functions = "native_llvm_macos_binary_matches()\n" + abi_functions
with tempfile.TemporaryDirectory(prefix="whp-llvm-installed-abi-") as td:
    root = Path(td)
    prefix = root / "toolchain"
    (prefix / "bin").mkdir(parents=True)
    (prefix / "lib").mkdir()
    lipo = prefix / "bin/llvm-lipo"
    lipo.write_text('#!/bin/sh\ncase "$2" in */llvm-lipo) echo "$FAKE_EXEC_ARCH";; */*.o) cat "$2";; *) echo "$FAKE_EXEC_ARCH";; esac\n')
    lipo.chmod(0o700)
    config = prefix / "bin/llvm-config"
    config.write_text('#!/bin/sh\necho "$FAKE_HOST_TRIPLE"\n')
    config.chmod(0o700)
    for name in ("clang", "clang++"):
        driver = prefix / "bin" / name
        driver.write_text(
            '#!/bin/sh\nwhile [ "$#" -gt 0 ]; do\n'
            '  case "$1" in -arch|--target*) exit 99;; -o) shift; out=$1;; esac\n'
            '  shift\ndone\ncat >/dev/null\nprintf "%s\\n" "$FAKE_OBJECT_ARCH" > "$out"\n'
        )
        driver.chmod(0o700)
    for expected, executable_arch, default_arch, host_triple, status in (
        ("arm64e", "arm64e", "arm64e", "arm64e-apple-macosx26.0", True),
        ("arm64e", "arm64", "arm64e", "arm64e-apple-macosx26.0", False),
        ("arm64e", "arm64 arm64e", "arm64e", "arm64e-apple-macosx26.0", False),
        ("arm64e", "arm64e", "arm64", "arm64e-apple-macosx26.0", False),
        ("arm64e", "arm64e", "arm64e", "arm64-apple-macosx26.0", False),
        ("arm64", "arm64", "arm64", "arm64-apple-macosx26.0", True),
        ("arm64", "arm64e", "arm64", "arm64-apple-macosx26.0", False),
    ):
        env = dict(os.environ, TMPDIR=str(root), FAKE_EXEC_ARCH=executable_arch,
                   FAKE_OBJECT_ARCH=default_arch, FAKE_HOST_TRIPLE=host_triple,
                   darwin_cmake_arch=expected, NATIVE_LLVM_ENABLE_LLDB="0",
                   NATIVE_LLVM_SHARED_TOOLCHAIN="0",
                   llvm_host_triple=f"{expected}-apple-macosx26.0")
        shell = (
            'set -eu\n'
            'native_llvm_validation_error() { printf "%s\\n" "$*" >&2; }\n'
            'native_target_abi_key() { printf "%s\\n" "$1"; }\n'
            'native_installed_target_matches_host() { return 0; }\n'
            + abi_functions
            + '\nnative_llvm_macos_executables_usable "$1" && native_llvm_macos_default_objects_usable "$1"'
        )
        result = subprocess.run(["bash", "-c", shell, "abi", str(prefix)], env=env,
                                capture_output=True, text=True)
        assert (result.returncode == 0) == status, (expected, executable_arch, default_arch, result)
        assert not list(root.glob("whp-llvm-default-abi.*"))

print("Native LLVM installed executable/default-object ABI: 7 cases passed")


# LLVM_ENABLE_LLD chooses the build linker, not the LLD project. A stale ON
# must not override the managed default or conflict with an exact path.
linker_selection = text.split("\nbootstrap_linker_args=()\n", 1)[1].split(
    '\nprintf \'WHP native LLVM bootstrap linker:', 1)[0]
linker_selection = "bootstrap_linker_args=()\n" + linker_selection
cache_guard = text.split("\nnative_llvm_cmake_cache_clean()\n", 1)[1].split(
    "\n# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END", 1)[0]
cache_guard = "native_llvm_cmake_cache_clean()\n" + cache_guard
with tempfile.TemporaryDirectory(prefix="whp-native-llvm-linker-cache-") as td:
    root = Path(td)
    prefix = root / "install"
    (prefix / "bin").mkdir(parents=True)
    linker = prefix / "bin/ld64.lld"
    linker.write_text("#!/bin/sh\nexit 0\n")
    linker.chmod(0o700)
    build = root / "build"
    build.mkdir()
    cache = build / "CMakeCache.txt"

    for host, eligible, probe, expected in (
        ("macos", "0", "1", "system"),
        ("macos", "1", "0", "system"),
        ("macos", "1", "1", str(linker)),
        ("linux", "1", "1", "system"),
    ):
        env = dict(os.environ, host_os=host, bootstrap_lld_arch_ok=eligible,
                   TOOLCHAIN_DIR=str(prefix), LLVM_BUILD_DIR=str(build),
                   WHP_TEST_LINK_PROBE=probe, llvm_python=sys.executable)
        shell = (
            'set -euo pipefail\n'
            'bootstrap_lld_link_probe() { [[ "$WHP_TEST_LINK_PROBE" == 1 ]]; }\n'
            + linker_selection
            + '\nprintf "selected=%s\\n" "$bootstrap_linker_name"\n'
            + 'printf "%s\\n" "${bootstrap_linker_args[@]}"\n'
        )
        selected = subprocess.run(
            ["bash", "-c", shell], env=env, text=True,
            capture_output=True, check=True, timeout=20,
        ).stdout.splitlines()
        assert selected[0] == "selected=" + expected, selected
        args = selected[1:]
        assert args.count("-DLLVM_ENABLE_LLD=OFF") == 1, args
        assert ("-DLLVM_USE_LINKER=lld" in args) == (expected != "system")
        assert ("-DLLVM_USE_LINKER_PATH=" + ("" if expected == "system" else expected)) in args
        values = dict(arg[2:].split("=", 1) for arg in args)
        assert len(values) == len(args), args
        for cache_mode, good in (("OFF", True), ("ON", False), (None, False)):
            rows = ["CMAKE_GENERATOR:INTERNAL=Ninja"]
            for key, value in values.items():
                if key == "LLVM_ENABLE_LLD":
                    if cache_mode is not None:
                        rows.append(key + ":BOOL=" + cache_mode)
                else:
                    rows.append(key + ":STRING=" + value)
            cache.write_text("\n".join(rows) + "\n")
            check = (
                'set -euo pipefail\n'
                'native_llvm_cmake_compiler_arg1_poisoned() { return 1; }\n'
                'cmake_args=("$@")\n' + cache_guard
                + '\nnative_llvm_cmake_cache_clean\n'
            )
            result = subprocess.run(
                ["bash", "-c", check, "cache-check", *args], env=env,
                text=True, capture_output=True, timeout=20, check=False,
            )
            assert (result.returncode == 0) == good, (host, cache_mode, result.stderr)

print("Native LLVM linker selection/cache policy: 12 cases passed")


# The native linker cache distinguishes the actual driver-selected executable,
# not merely -fuse-ld or a basename, and detects same-path replacement.
linker_identity_fn = text.split("\nnative_llvm_bootstrap_linker_identity()\n", 1)[1].split(
    "\nbootstrap_linker_cache_ok=1", 1)[0]
linker_identity_fn = "native_llvm_bootstrap_linker_identity()\n" + linker_identity_fn
with tempfile.TemporaryDirectory(prefix="whp-llvm-linker-identity-") as td:
    root = Path(td)
    system = root / "system tools" / "ld64.lld"
    managed = root / "bootstrap tools" / "ld64.lld"
    for path in (system, managed):
        path.parent.mkdir()
        path.write_text("#!/bin/sh\nexit 0\n")
        path.chmod(0o700)
    fake = root / "seed-clang"
    fake.write_text(
        "#!/bin/sh\n"
        'echo "clang version fixture" >&2\n'
        'printf \' "%s" "-o" "/dev/null"\\n\' "$WHP_FAKE_LINKER" >&2\n'
    )
    fake.chmod(0o700)

    def identify(path, selection="system", host="macos", arch="arm64e"):
        env = dict(os.environ, host_os=host, llvm_python=sys.executable,
                   bootstrap_cc=str(fake), bootstrap_cxx=str(fake),
                   darwin_cmake_arch=arch, sdkroot="/fake/MacOSX.sdk",
                   deployment_target="26.0", bootstrap_linker_name=str(selection),
                   WHP_FAKE_LINKER=str(path))
        return subprocess.run(
            ["bash", "-euc", linker_identity_fn
             + "\nnative_llvm_bootstrap_linker_identity"],
            env=env, text=True, capture_output=True, timeout=25,
        )

    baseline = identify(system)
    assert baseline.returncode == 0, baseline.stderr
    assert len(baseline.stdout.splitlines()) == 2
    assert str(system) in baseline.stdout
    same_bytes_different_path = identify(managed, managed)
    assert same_bytes_different_path.returncode == 0, same_bytes_different_path.stderr
    assert baseline.stdout != same_bytes_different_path.stdout
    assert identify(managed, managed).stdout == same_bytes_different_path.stdout
    managed.write_text("#!/bin/sh\nexit 1\n")
    assert identify(managed, managed).stdout != same_bytes_different_path.stdout
    assert identify(system, arch="arm64").stdout != baseline.stdout
    assert identify(system, managed).returncode != 0
    assert identify(root / "missing").returncode != 0
    assert identify(root / "missing", host="linux").stdout == "host-default\n"
print("Native LLVM selected linker identity: 8 checks passed")
