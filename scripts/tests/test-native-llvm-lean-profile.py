#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from pathlib import Path
import subprocess
import itertools
import os
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BOOTSTRAP_PATH = ROOT / 'scripts' / 'bootstrap-native-clang.bash'
bootstrap = BOOTSTRAP_PATH.read_text(encoding='utf-8')

# Keep the bootstrap script syntactically valid before checking the policy
# strings below.  This test intentionally stays structural so it runs on Linux
# CI even though the lean runtime profile is consumed only by Darwin builds.
subprocess.run(['bash', '-n', str(BOOTSTRAP_PATH)], check=True)

# CMake must use the host Python already selected by QEMU, and replacing
# that interpreter in CMakeCache.txt must invalidate the saved Ninja graph.
python_handoff = bootstrap.split(
    '# WHP_NATIVE_LLVM_BUILD_PYTHON_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_BUILD_PYTHON_END', 1)[0]
cache_hit = bootstrap.split('native_llvm_installed_marker_matches && usable', 1)[1].split(
    '# Rebuild-only tools', 1)[0]
assert 'exit 0' in cache_hit and 'exit "$cache_probe_status"' in cache_hit
assert bootstrap.index('# Rebuild-only tools') < bootstrap.index(
    '# WHP_NATIVE_LLVM_BUILD_PYTHON_BEGIN')
cmake_args = bootstrap.split('\ncmake_args=(\n', 1)[1].split('\n)\n', 1)[0]
assert '"$llvm_python_cmake_arg"' in cmake_args
cache_guard = bootstrap.split(
    '# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END', 1)[0]
with tempfile.TemporaryDirectory(prefix='whp-llvm-python-') as tmp:
    root = Path(tmp).resolve()
    interpreter = root / 'host tools' / 'python3'
    interpreter.parent.mkdir()
    interpreter.symlink_to(sys.executable)
    script = ('set -euo pipefail\n' + python_handoff +
              '\nprintf "%s\\n" "$llvm_python_cmake_arg"')
    env = {**os.environ, 'PYTHON': './host tools/python3'}
    result = subprocess.run(['bash', '-c', script], cwd=root, env=env,
                            capture_output=True, text=True, check=True)
    expected = f'-DPython3_EXECUTABLE:FILEPATH={root}/./host tools/python3'
    assert result.stdout.strip() == expected, result.stdout
    missing = subprocess.run(
        ['bash', '-c', script], cwd=root,
        env={**env, 'PYTHON': './missing-python'}, capture_output=True, text=True,
    )
    assert missing.returncode != 0 and 'missing-python' in missing.stderr

    for selected in (expected.split('=', 1)[1], '/foreign/python3'):
        (root / 'CMakeCache.txt').write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\n'
            f'Python3_EXECUTABLE:FILEPATH={selected}\n', encoding='utf-8',
        )
        outcome = subprocess.run(
            ['bash', '-c', 'set -euo pipefail\nLLVM_BUILD_DIR=$1\n'
             'cmake_args=("$2")\n' + cache_guard +
             '\nnative_llvm_cmake_cache_clean', 'python-cache', str(root), expected],
            env=dict(os.environ, llvm_python=sys.executable),
            capture_output=True, text=True,
        )
        assert (outcome.returncode == 0) == (selected != '/foreign/python3'), (
            selected, outcome.stderr)

# The native macOS default must not reuse an install without backtraces.
crash_policy = bootstrap.split(
    '# WHP_NATIVE_LLVM_CRASH_BACKTRACES_BEGIN\n', 1
)[1].split('# WHP_NATIVE_LLVM_CRASH_BACKTRACES_END', 1)[0]
for host, setting, expected in (
    ('macos', '', 'ON'), ('macos', '0', 'OFF'), ('macos', '1', 'ON'),
    ('linux', '', 'OFF'), ('linux', '0', 'OFF'), ('linux', '1', 'ON'),
    ('freebsd', '', 'OFF'), ('macos', 'bogus', None),
):
    result = subprocess.run(
        ['bash', '-eu', '-c', 'llvm_distribution_components=clang\n' +
         crash_policy + '\nprintf "%s|%s|%s" "$llvm_crash_backtraces" '
         '"$llvm_distribution_components" "$llvm_crash_marker"'],
        env={**os.environ, 'host_os': host, 'NATIVE_LLVM_CRASH_BACKTRACES': setting},
        capture_output=True, text=True,
    )
    if expected is None:
        assert result.returncode != 0
        assert 'NATIVE_LLVM_CRASH_BACKTRACES must be 0 or 1' in result.stderr
    elif expected == 'OFF':
        assert result.returncode == 0 and result.stdout == 'OFF|clang|', result
    else:
        assert result.returncode == 0 and result.stdout == (
            'ON|clang;llvm-symbolizer|\nNATIVE_LLVM_CRASH_BACKTRACES=1'), result
for option in ('LLVM_ENABLE_BACKTRACES', 'LLVM_ENABLE_UNWIND_TABLES'):
    assert f'"-D{option}=$llvm_crash_backtraces"' in cmake_args
    assert option in cache_guard
with tempfile.TemporaryDirectory(prefix='whp-llvm-crash-cache-') as tmp:
    cache = Path(tmp) / 'CMakeCache.txt'
    for backtraces, unwind in (('ON', 'ON'), ('ON', 'OFF'), ('OFF', 'ON')):
        cache.write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\n'
            f'LLVM_ENABLE_BACKTRACES:BOOL={backtraces}\n'
            f'LLVM_ENABLE_UNWIND_TABLES:BOOL={unwind}\n',
            encoding='utf-8',
        )
        outcome = subprocess.run(
            ['bash', '-eu', '-c', 'LLVM_BUILD_DIR=$1\n'
             'cmake_args=(-DLLVM_ENABLE_BACKTRACES=ON -DLLVM_ENABLE_UNWIND_TABLES=ON)\n'
             + cache_guard + '\nnative_llvm_cmake_cache_clean',
             'crash-cache', tmp],
            env=dict(os.environ, llvm_python=sys.executable),
            capture_output=True, text=True,
        )
        assert (outcome.returncode == 0) == (backtraces == unwind == 'ON'), outcome
assert 'expected_marker+="$llvm_crash_marker"' in bootstrap
assert '"$prefix/bin/llvm-symbolizer" --version' in bootstrap

# Release must retain NDEBUG while avoiding the extra optimizer work of -O3.
# Keep native LLVM C/C++ compilation independent from QEMU host CPU tuning.
assert "llvm_bootstrap_cflags='-O2 -DNDEBUG'" in bootstrap
assert "llvm_bootstrap_cxxflags='-O2 -DNDEBUG'" in bootstrap
assert 'compiler_accepts_native_tune()' not in bootstrap
assert '-mtune=native' not in bootstrap
assert '-march=native' not in bootstrap
assert '-mcpu=native' not in bootstrap
assert '"-DCMAKE_C_FLAGS_RELEASE=$llvm_bootstrap_cflags"' in bootstrap
assert '"-DCMAKE_CXX_FLAGS_RELEASE=$llvm_bootstrap_cxxflags"' in bootstrap
assert 'CMAKE_C_FLAGS_RELEASE=$llvm_bootstrap_cflags' in bootstrap
assert 'CMAKE_CXX_FLAGS_RELEASE=$llvm_bootstrap_cxxflags' in bootstrap

# CPPFLAGS is an outer QEMU policy, not a native LLVM performance knob.
# CMake may retain old global C/CXX flags in an existing CMakeCache.txt even
# after inherited CFLAGS/CXXFLAGS are unset. Clear those cache entries, while
# preserving the controlled Release flags and changing the installed ABI key.
assert 'unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS' in bootstrap
assert '    -DCMAKE_C_FLAGS=\n' in bootstrap
assert '    -DCMAKE_CXX_FLAGS=\n' in bootstrap
assert 'CMAKE_C_FLAGS=\nCMAKE_CXX_FLAGS=\n' in bootstrap
assert 'CPPFLAGS=' not in bootstrap[bootstrap.index('cmake_args=('):]

# The C++ language level is independent from release optimization. Keep C++23
# as the WHP native bootstrap baseline, require the requested level instead of
# silently falling back, and make it part of the installed-toolchain cache identity.
assert 'LLVM_CXX_STANDARD="${NATIVE_LLVM_CXX_STANDARD:-23}"' in bootstrap
assert 'compiler_supports_cxx_standard()' in bootstrap
assert '"-DCMAKE_CXX_STANDARD=$LLVM_CXX_STANDARD"' in bootstrap
assert '-DCMAKE_CXX_STANDARD_REQUIRED=ON' in bootstrap
assert 'CMAKE_CXX_STANDARD=$LLVM_CXX_STANDARD' in bootstrap
assert 'CMAKE_CXX_STANDARD_REQUIRED=ON' in bootstrap


# PCH is an actual LLVM target feature (LLVMSupport + dependent reuse), not
# merely a disabled CMake global flag. Exercise the bootstrap selection itself
# with hermetic compiler/cache identities; do not invoke a full LLVM build.
assert 'LLVM_PCH="${NATIVE_LLVM_PCH:-auto}"' in bootstrap
assert 'CMAKE_DISABLE_PRECOMPILE_HEADERS=$cmake_disable_precompile_headers' in bootstrap
assert '"-DCMAKE_DISABLE_PRECOMPILE_HEADERS=$cmake_disable_precompile_headers"' in bootstrap
# Avoid re-enabling cache launches through LLVM_CCACHE_BUILD/RULE_LAUNCH_COMPILE.
assert '-DLLVM_CCACHE_BUILD=OFF' in bootstrap
start = bootstrap.index('# WHP_NATIVE_LLVM_PCH_POLICY_BEGIN')
end = bootstrap.index('# WHP_NATIVE_LLVM_PCH_POLICY_END', start)
pch_policy = bootstrap[start:end]

for host, compiler, launcher, mode, disabled, expected_rc, managed in (
    ('macos', 'Apple clang version 17.0.0', '', 'auto', 'OFF', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/ccache', 'auto', 'OFF', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/sccache', 'auto', 'OFF', 0, 0),
    ('macos', 'clang version 19.1.0', '', 'auto', 'OFF', 0, 0),
    ('macos', 'clang version 17.0.0', '', 'auto', 'ON', 0, 0),
    ('macos', 'gcc (GCC) 15.1.0', '', 'auto', 'ON', 0, 0),
    ('linux', 'clang version 20.0.0', '', 'auto', 'ON', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '', '0', 'ON', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '', '1', 'OFF', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/sccache', '1', 'OFF', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/ccache', '1', 'OFF', 0, 0),
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/ccache', '0', 'ON', 0, 0),
    ('macos', 'clang version 19.1.0', '/usr/bin/sccache', '1', 'OFF', 0, 0),
    ('linux', 'clang version 20.0.0', '/usr/bin/ccache', '1', 'OFF', 0, 0),
    ('linux', 'clang version 20.0.0', '/usr/bin/sccache', 'auto', 'ON', 0, 0),
    ('linux', 'clang version 20.0.0', '/usr/bin/sccache', '1', 'OFF', 0, 0),
    ('macos', 'gcc (GCC) 15.1.0', '/usr/bin/sccache', 'auto', 'ON', 0, 0),
    # Managed fork: PCH objects use sccache while PCH producers remain
    # explicitly uncacheable in its Clang argument parser.
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/sccache', 'auto', 'OFF', 0, 1),
    ('macos', 'Apple clang version 17.0.0', '/usr/bin/sccache', '1', 'OFF', 0, 1),
    ('linux', 'clang version 20.0.0', '/usr/bin/sccache', '1', 'OFF', 0, 1),
):
    result = subprocess.run(
        ['bash', '-c', 'set -euo pipefail\n' +
         'cmake_compiler_launcher_args=("-DCMAKE_C_COMPILER_LAUNCHER=$compiler_cache_cmd" '
         '"-DCMAKE_CXX_COMPILER_LAUNCHER=$compiler_cache_cmd")\n' +
         pch_policy +
         '\nprintf "%s|%s|%s" "$cmake_disable_precompile_headers" '
         '"${cmake_compiler_launcher_args[0]}" "${cmake_compiler_launcher_args[1]}"'],
        env={
            'PATH': '/usr/bin:/bin',
            'host_os': host,
            'bootstrap_cxx_version': compiler,
            'compiler_cache_cmd': launcher,
            'LLVM_PCH': mode,
            'WHP_MANAGED_SCCACHE': str(managed),
        },
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    assert result.returncode == expected_rc, (
        host, compiler, launcher, mode, result.stderr)
    assert expected_rc == 0, (host, compiler, launcher, mode)
    c_launcher = f'-DCMAKE_C_COMPILER_LAUNCHER={launcher}'
    # A system sccache or ccache cannot claim the managed fork's validated
    # binary PCH hashing. Preserve C caching while bypassing C++ consumers.
    managed_pch = managed and launcher.endswith('/sccache')
    cpp_launcher = ('-DCMAKE_CXX_COMPILER_LAUNCHER='
                    if launcher.endswith(('/sccache', '/ccache'))
                    and disabled == 'OFF' and not managed_pch
                    else f'-DCMAKE_CXX_COMPILER_LAUNCHER={launcher}')
    assert result.stdout == f'{disabled}|{c_launcher}|{cpp_launcher}', (
        host, compiler, launcher, mode, result.stdout)

# LLVM telemetry is not part of the QEMU compiler/linker contract.
assert '-DLLVM_ENABLE_TELEMETRY=OFF' in bootstrap
assert 'LLVM_ENABLE_TELEMETRY=OFF' in bootstrap

# compiler-rt is an ExternalProject on Darwin.  Remove runtimes that WHP does
# not consume, while retaining sanitizers, libFuzzer, and the profile runtime
# used by QEMU diagnostics/fuzzing/coverage workflows.
runtime_off = (
    'COMPILER_RT_ENABLE_IOS=OFF',
    'COMPILER_RT_ENABLE_MACCATALYST=OFF',
    'COMPILER_RT_ENABLE_WATCHOS=OFF',
    'COMPILER_RT_ENABLE_TVOS=OFF',
    'COMPILER_RT_ENABLE_XROS=OFF',
    'COMPILER_RT_BUILD_XRAY=OFF',
    'COMPILER_RT_BUILD_CTX_PROFILE=OFF',
    'COMPILER_RT_BUILD_MEMPROF=OFF',
    'COMPILER_RT_BUILD_ORC=OFF',
    'COMPILER_RT_BUILD_GWP_ASAN=OFF',
    'COMPILER_RT_INCLUDE_TESTS=OFF',
)
runtime_on = (
    'COMPILER_RT_BUILD_SANITIZERS=$llvm_build_sanitizers',
    'COMPILER_RT_BUILD_LIBFUZZER=ON',
    'COMPILER_RT_BUILD_PROFILE=ON',
)

assert 'darwin_runtimes_cmake_args=' in bootstrap
runtime_start = bootstrap.index('darwin_external_cmake_args=')
runtime_end = bootstrap.index('cmake_darwin_runtime_args=(', runtime_start)
runtime_block = bootstrap[runtime_start:runtime_end]
for policy in runtime_off + runtime_on:
    assert policy in runtime_block, policy
    assert policy in bootstrap, policy

# The Apple-host iOS=OFF policy must reach both independently configured
# projects. Other sanitizer/profile toggles remain runtime-only.
external_block = bootstrap[bootstrap.index('darwin_external_cmake_args='):
                           bootstrap.index('darwin_runtimes_cmake_args=',
                                           bootstrap.index('darwin_external_cmake_args='))]
assert ';-DCOMPILER_RT_ENABLE_IOS=OFF"' in external_block
assert 'COMPILER_RT_BUILD_SANITIZERS=' not in external_block
assert '"-DRUNTIMES_CMAKE_ARGS=$darwin_runtimes_cmake_args"' in bootstrap
assert '"-DBUILTINS_CMAKE_ARGS=$darwin_external_cmake_args;-DCOMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins"' in bootstrap

# Any of these policy changes must invalidate an older installed compiler cache.
assert 'BOOTSTRAP_SCHEMA=15' in bootstrap
for policy in runtime_off + runtime_on:
    assert policy in bootstrap[bootstrap.index('expected_marker='):], policy

# The same shell policy used by the bootstrap must accept unsanitized
# builds and reject incompatible requests before invoking CMake.
policy = ROOT / 'scripts/whp-build/native-llvm-sanitizers.bash'
subprocess.run(['bash', '-n', str(policy)], check=True)
keys = ('QEMU_ASAN', 'QEMU_UBSAN', 'QEMU_TSAN',
        'NATIVE_LLVM_VALIDATE_ASAN', 'llvm_tsan_objc',
        'llvm_tsan_objcxx', 'llvm_tsan_libffi', 'llvm_user_sanitizer_flags')
for setting in ('', 'auto', '0', '1', 'n', 'y', 'invalid'):
    for requested in itertools.product((False, True), repeat=len(keys)):
        env = dict(os.environ, host_os='macos',
                   NATIVE_LLVM_BUILD_SANITIZERS=setting)
        env.update({key: ('1' if enabled else '0') if i < 4 or key == 'llvm_user_sanitizer_flags'
                    else ('ON' if enabled else 'OFF')
                    for i, (key, enabled) in enumerate(zip(keys, requested))})
        result = subprocess.run(
            ['bash', '-eu', '-c',
             'source "$1"; whp_native_llvm_sanitizer_policy; printf "%s" "$llvm_build_sanitizers"',
             'policy-test', str(policy)],
            env=env, capture_output=True, text=True)
        expected = setting != 'invalid' and (
            setting not in ('0', 'n') or not any(requested))
        assert (result.returncode == 0) == expected, (setting, requested, result.stderr)
        if expected:
            enabled = setting in ('1', 'y') or (setting in ('', 'auto') and any(requested))
            assert result.stdout == ('ON' if enabled else 'OFF')
        else:
            assert 'NATIVE_LLVM_BUILD_SANITIZERS' in result.stderr

assert 'if [[ "$llvm_build_sanitizers" == ON ]]; then' in bootstrap
assert bootstrap.index('compiler_rt_archive_abi.py') < bootstrap.index(
    'if [[ "$llvm_build_sanitizers" == ON ]]; then')

print('native LLVM lean profile tests: passed')
