#!/usr/bin/env python3
"""Native LLVM: explicit macOS host and default targets, Darwin seed admission."""
from pathlib import Path
import subprocess
import shlex
import shutil
import tempfile
import os

root = Path(__file__).resolve().parents[2]
s = (root / "scripts/bootstrap-native-clang.bash").read_text()
cmake = (root / "toolchains/llvm-project/llvm/CMakeLists.txt")
assert "-DLLVM_MACOS_EXPLICIT_DEFAULT_TRIPLE=ON" in s
assert "-DLLVM_MACOS_HOST_SDK_RESOLVE=ON" in s
assert '"-DCMAKE_OSX_SYSROOT=$sdkroot"' in s
assert 'MacOSX*.sdk) ;;' in s
assert 'llvm_host_triple="$bootstrap_cc_target_canonical"' in s
assert 'macos_native_triple' in s
assert 'host_product_version="$(macos_system_product_version)"' in s

block = s.split('# WHP_NATIVE_LLVM_TRIPLE_SELECTION_BEGIN\n', 1)[1].split(
    '# WHP_NATIVE_LLVM_TRIPLE_SELECTION_END', 1)[0]
assert 'macos_native_triple' in block
assert block.count('macos_upgrade_native_llvm_triple') == 2
assert '"$llvm_host_triple" != "$llvm_cxx_target_triple"' in block
assert 'llvm_default_target_triple="$llvm_host_triple"' in block

abi_helpers = (root / 'scripts/whp-build/macos-target-abi.bash').read_text()
assert '$SEEDS_DIR/sw_vers.sh" -productVersion' in abi_helpers
assert s.index('host_product_version="$(macos_system_product_version)"') < s.index(
    '# WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN')
# The version seed must stay in the QEMU checkout even with a broken dirname.
with tempfile.TemporaryDirectory(prefix='whp-macos-source-root-') as td:
    fixture = Path(td) / 'src' / 'QEMU with spaces'
    module_dir = fixture / 'scripts' / 'whp-build'
    module_dir.mkdir(parents=True)
    module = module_dir / 'macos-target-abi.bash'
    module.write_text(abi_helpers)
    (module_dir / 'shell-functions.sh').write_text(
        'whp_select_seed_directory() { SEEDS_DIR="$1/seeds"; }\n')
    seeds = fixture / 'seeds'
    seeds.mkdir()
    (seeds / 'sw_vers.sh').write_text('#!/bin/sh\nprintf "27.3\\n"\n')
    for explicit_root in (True, False):
        result = subprocess.run(
            ['bash', '-c',
             'set -eu; dirname() { printf "/wrong\\n"; }; '
             + ('SOURCE_DIR="$1"; ' if explicit_root else 'unset SOURCE_DIR; ')
             + 'source "$1/scripts/whp-build/macos-target-abi.bash"; '
             + 'macos_system_product_version',
             '--', str(fixture)], cwd=td, capture_output=True, text=True, check=True)
        assert result.stdout.strip() == '27.3', result.stderr

for version, expected in (('15.6', '15.6'), ('26.2.1', '26.2'),
                          ('27.0', '27.0')):
    result = subprocess.run(
        ['bash', '-c', abi_helpers + '\nmacos_default_deployment_version "$1"',
         '--', version], capture_output=True, text=True, check=True)
    assert result.stdout.strip() == expected
for arch, version in (('arm64', '10.15'), ('arm64e', 'invalid'),
                      ('unknown', '26.0'), ('arm64', '26.0.1.2')):
    result = subprocess.run(
        ['bash', '-c', abi_helpers + '\nmacos_native_triple "$1" "$2"',
         '--', arch, version], capture_output=True, text=True)
    assert result.returncode != 0


for host_os, arch, version, seed, wanted in [
    ("macos", "arm64", "26.0", "aarch64-apple-darwin25.0.0", "aarch64-apple-macosx26.0"),
    ("macos", "arm64", "15.6", "aarch64-apple-darwin24.6", "aarch64-apple-macosx15.6"),
    ("macos", "arm64", "27.2", "arm64-apple-darwin27.3.0", "aarch64-apple-macosx27.2"),
    ("macos", "aarch64", "27.2", "arm64-apple-macosx26.0", "aarch64-apple-macosx27.2"),
    ("macos", "arm64e", "27.2", "arm64-apple-darwin27.3.0", "arm64e-apple-macosx27.2"),
    ("macos", "arm64e", "27.2", "aarch64-apple-darwin27.2.0", "arm64e-apple-macosx27.2"),
    ("macos", "arm64e", "26.3", "arm64e-apple-darwin25.2.0", "arm64e-apple-macosx26.3"),
    ("macos", "x86_64", "13.7", "x86_64-apple-darwin22", "x86_64-apple-macosx13.7"),
    ("linux", "x86_64", "", "x86_64-unknown-linux-gnu", "x86_64-unknown-linux-gnu"),
]:
    setup = (
        f'host_os={host_os}\nhost_tag={("aarch64" if arch.startswith("arm64") else arch)}\n'
        f'host_product_version=27.4.1\ndeployment_target={version!r}\n'
        f'darwin_cmake_arch={arch!r}\n'
        f'bootstrap_cc_target_canonical={seed!r}\n'
        f'bootstrap_cxx_target_canonical={seed!r}\n'
    )
    result = subprocess.run(["bash", "-c", 'set -eu\n' + abi_helpers + setup +
                             block + '\nprintf "%s|%s\\n" "$llvm_host_triple" '
                                     '"$llvm_default_target_triple"'],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == wanted + "|" + wanted, (
        host_os, arch, version, result.stdout, result.stderr)
    if host_os == "macos":
        system_arch = "aarch64" if arch.startswith("arm64") else arch
        assert f"WHP native LLVM system triple: {system_arch}-apple-macosx27.4.1" in result.stderr
        assert f"WHP native LLVM deployment triple: {wanted}" in result.stderr

# Exercise both seed spellings through the actual handoff, including different
# default versions. The selected effective ABI, not the seed spelling, wins.
for c_seed, cxx_seed, selected, expected in (
    ("aarch64-apple-darwin27.3", "arm64-apple-macosx26.0", "arm64",
     "aarch64-apple-macosx27.2"),
    ("arm64-apple-darwin27.3", "aarch64-apple-macosx26.0", "arm64e",
     "arm64e-apple-macosx27.2"),
    ("arm64-apple-darwin27.3", "arm64e-apple-macosx27.0", "arm64e",
     "arm64e-apple-macosx27.2"),
    ("arm64e-apple-darwin27.3", "arm64-apple-macosx27.0", "arm64", None),
    ("arm64-apple-darwin27.3", "arm64e-apple-macosx27.0", "arm64", None),
    ("arm64-apple-darwin27.3", "arm64-unknown-darwin27.0", "arm64e", None),
    ("arm64-apple-darwin27.3", "arm64-apple-ios27.0", "arm64e", None),
    ("arm64-apple-darwin27.3", "aarch64_32-apple-darwin27.0", "arm64e", None),
    ("arm64-apple-darwin27.3", "arm64ec-apple-darwin27.0", "arm64e", None),
    ("arm64-apple-darwin27.3", "arm64e.x1-apple-darwin27.0", "arm64e", None),
):
    setup = (
        "host_os=macos\nhost_tag=aarch64\nhost_product_version=27.3\n"
        "deployment_target=27.2\n"
        f"darwin_cmake_arch={shlex.quote(selected)}\n"
        f"bootstrap_cc_target_canonical={shlex.quote(c_seed)}\n"
        f"bootstrap_cxx_target_canonical={shlex.quote(cxx_seed)}\n"
    )
    result = subprocess.run(
        ["bash", "-c", "set -euo pipefail\n" + abi_helpers + setup + block
         + '\nprintf "%s\\n" "$llvm_default_target_triple"'],
        capture_output=True, text=True)
    if expected is None:
        assert result.returncode != 0, (c_seed, cxx_seed, selected)
    else:
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == expected, result.stdout

# Never rewrite untrusted or non-Apple Darwin triples to Apple macOS.
for bad_seed, selected, version in [
    ('aarch64-unknown-darwin27.2', 'arm64', '27.2'),
    ('aarch64-apple-ios27.2', 'arm64', '27.2'),
    ('aarch64-apple-darwin27.2-simulator', 'arm64', '27.2'),
    ('x86_64-apple-darwin25.0', 'arm64e', '26.0'),
    ('arm64e-apple-macosx27.2', 'arm64', '27.2'),
    ('aarch64-apple-darwin25.0', 'arm64', '10.15'),
    ('aarch64-apple-darwin25.0', 'arm64', 'invalid'),
]:
    result = subprocess.run(
        ['bash', '-c', 'set -euo pipefail\n' + abi_helpers +
         '\nmacos_upgrade_native_llvm_triple "$1" "$2" "$3"\n',
         '--', bad_seed, selected, version], capture_output=True, text=True)
    assert result.returncode != 0, (bad_seed, selected, result.stdout)



# The native bootstrap C seed must not bypass the same validated adapter used
# for C++. This can occur when a standalone invocation inherits CC_FOR_BUILD
# without passing through build.sh, before any LLVM target-triple conversion.
seed_selection = s.split(
    "# WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN\n", 1
)[1].split("# WHP_NATIVE_LLVM_SEED_SELECTION_END", 1)[0]
assert 'bootstrap_cc="$(WHP_CC_SEED="$CC_FOR_BUILD"' in seed_selection

with tempfile.TemporaryDirectory(prefix="whp-llvm-seed-handoff-") as td:
    seed_dir = Path(td) / "seeds"
    seed_dir.mkdir()
    cc_seed = seed_dir / "cc.sh"
    cc_seed.write_text(
        '#!/bin/sh\n'
        'if [ "$WHP_CC_SEED" = stale-darwin ]; then\n'
        '    printf "rejected stale C seed\\n" >&2\n'
        '    exit 17\n'
        'fi\n'
        'printf "%s\\n" "$WHP_CC_SEED"\n',
        encoding="utf-8",
    )
    cxx_seed = seed_dir / "cxx.sh"
    cxx_seed.write_text(
        '#!/bin/sh\n'
        'printf "%s\\n" "$WHP_CXX_SEED"\n',
        encoding="utf-8",
    )
    cc_seed.chmod(0o700)
    cxx_seed.chmod(0o700)
    selection_shell = (
        'set -euo pipefail\nSOURCE_DIR="$1"\nSEEDS_DIR="$SOURCE_DIR/seeds"\n'
        + seed_selection
        + '\nprintf "%s|%s\\n" "$bootstrap_cc" "$bootstrap_cxx"\n'
    )

    def check_seed_handoff(cc, explicit=None):
        env = os.environ.copy()
        for key in (
            "CC_FOR_BUILD", "CXX_FOR_BUILD", "WHP_CC_SEED", "WHP_CXX_SEED",
            "NATIVE_LLVM_BOOTSTRAP_CC", "NATIVE_LLVM_BOOTSTRAP_CXX",
        ):
            env.pop(key, None)
        env.update({"CC_FOR_BUILD": cc, "CXX_FOR_BUILD": "accepted-cxx"})
        if explicit is not None:
            env["NATIVE_LLVM_BOOTSTRAP_CC"] = explicit
        return subprocess.run(
            ["bash", "-c", selection_shell, "--", td],
            env=env, capture_output=True, text=True,
        )

    rejected = check_seed_handoff("stale-darwin")
    assert rejected.returncode != 0
    assert "rejected stale C seed" in rejected.stderr

    admitted = check_seed_handoff("accepted-darwin")
    assert admitted.returncode == 0, admitted.stderr
    assert admitted.stdout.strip() == "accepted-darwin|accepted-cxx"

    overridden = check_seed_handoff("stale-darwin", explicit="selected-cc")
    assert overridden.returncode == 0, overridden.stderr
    assert overridden.stdout.strip() == "selected-cc|accepted-cxx"

# A Darwin kernel triple and a macOS product triple may describe the same
# bootstrap ABI. Exercise the actual admission guard separately from the
# stricter installed-LLVM product-triple contract.
def bootstrap_function(name):
    start = s.index(f'\n{name}()\n{{') + 1
    end = s.index('\n}\n', start) + 3
    return s[start:end]


helpers = (root / 'scripts/whp-build/macos-target-abi.bash').read_text() + '\n'
helpers += '\n'.join(bootstrap_function(name) for name in (
    'canonical_native_arch', 'canonical_native_target_triple',
    'linux_target_abi_key', 'native_target_matches_host',
    'native_installed_target_matches_host', 'native_target_abi_key',
))
guard = '# Keep C and C++ on one host target ABI' + s.split(
    '# Keep C and C++ on one host target ABI', 1)[1].split(
        '\nnative_bootstrap_lp64_probe()', 1)[0]

for host_os, c_target, cxx_target, accepted in [
    ('macos', 'aarch64-apple-darwin27.2.0', 'aarch64-apple-macosx27.2', True),
    ('macos', 'arm64-apple-macosx27.2', 'aarch64-apple-darwin27.2.0', True),
    ('macos', 'aarch64-apple-darwin25.2.0', 'aarch64-apple-macosx26.2', True),
    ('macos', 'aarch64-apple-darwin24.6.0', 'aarch64-apple-macosx15.6', True),
    ('macos', 'aarch64-apple-darwin19.6.0', 'aarch64-apple-macosx10.15.6', True),
    ('macos', 'aarch64-apple-darwin27.2.0', 'aarch64-apple-macosx27.3', True),
    ('macos', 'aarch64-apple-darwin27.2.1', 'aarch64-apple-macosx27.2', True),
    ('macos', 'aarch64-apple-darwin27.2.0', 'x86_64-apple-macosx27.2', False),
    # Unversioned Darwin/macOS seed identities are valid; deployment is
    # supplied explicitly by the native LLVM bootstrap.
    ('macos', 'aarch64-apple-darwin', 'aarch64-apple-macosx27.2', True),
    ('macos', 'aarch64-apple-darwin27.2.0', 'aarch64-apple-darwin', True),
    ('macos', 'aarch64-apple-macosx', 'aarch64-apple-macosx27.2', True),
    ('macos', 'aarch64-apple-darwin', 'aarch64-apple-macosx', True),
    ('macos', 'aarch64-apple-darwin', 'aarch64-apple-ios27.2', False),
    ('macos', 'aarch64-apple-darwin27.2.0', 'aarch64-apple-ios27.2', False),
    ('macos', 'aarch64-apple-darwin27.2.0', 'aarch64-apple-ios27.2-simulator', False),
    ('macos', 'aarch64-apple-darwin27.2.0', 'aarch64-apple-ios27.2-macabi', False),
    ('linux', 'x86_64-unknown-linux-gnu', 'x86_64-unknown-linux-gnu', True),
    ('linux', 'x86_64-pc-linux-gnu', 'x86_64-unknown-linux-gnu', True),
    ('linux', 'amd64-linux-gnu', 'x86_64-unknown-linux-gnu', True),
    ('linux', 'x86_64-unknown-linux', 'x86_64-linux', True),
    ('linux', 'x86_64-unknown-linux-gnu', 'x86_64-unknown-linux-musl', False),
    ('linux', 'x86_64-unknown-linux-gnux32', 'x86_64-unknown-linux-gnux32', False),
    ('linux', 'x86_64-unknown-linux-gnu_ilp32', 'x86_64-unknown-linux-gnu_ilp32', False),
    ('linux', 'x86_64-unknown-linux-gnu-extra', 'x86_64-unknown-linux-gnu', False),
]:
    setup = (
        'set -euo pipefail\n'
        f'host_os={shlex.quote(host_os)}\n'
        'darwin_cmake_arch=arm64\n'
        f'host_tag={"aarch64" if host_os == "macos" else "x86_64"}\n'
        f'bootstrap_cc_target_canonical={shlex.quote(c_target)}\n'
        f'bootstrap_cxx_target_canonical={shlex.quote(cxx_target)}\n'
    )
    result = subprocess.run(
        ['bash', '-c', setup + helpers + '\n'
         + 'bootstrap_cc_target_canonical="$(canonical_native_target_triple '
           '"$bootstrap_cc_target_canonical")"\n'
         + 'bootstrap_cxx_target_canonical="$(canonical_native_target_triple '
           '"$bootstrap_cxx_target_canonical")"\n'
         + 'native_target_matches_host "$bootstrap_cc_target_canonical"\n'
         + 'native_target_matches_host "$bootstrap_cxx_target_canonical"\n'
         + guard],
        capture_output=True, text=True,
    )
    assert (result.returncode == 0) == accepted, (
        host_os, c_target, cxx_target, result.returncode, result.stderr)

# CPU generations within 32-bit x86 share the Linux calling ABI. This does
# not make 32-bit x86 a supported host for this LP64 LLVM bootstrap, and
# the original target triple still determines minimum ISA requirements.
key_probe = ('set -euo pipefail\n' + helpers + '\n'
             + 'host_os=linux\n'
             + 'native_target_abi_key "$1"\n')
for target in ('i386-linux-gnu', 'i486-pc-linux-gnu',
               'i586-unknown-linux-gnu', 'i686-linux-gnu'):
    result = subprocess.run(['bash', '-c', key_probe, '--', target],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == 'i386-linux-gnu', (target, result.stdout)

# A Darwin-family target does not imply an Apple vendor. The syntax parser
# retains distinct vendors and their original Darwin version numbers; it does
# not assert that their runtime/linker ABIs are interchangeable.
darwin_identity_probe = ('set -euo pipefail\n' + helpers + '\n'
                         + 'darwin_target_identity "$1"\n')
for triple, expected in (
    ('arm64-apple-darwin24.0.0', 'aarch64-apple-darwin24.0.0'),
    ('arm64-unknown-darwin24.0.0', 'aarch64-unknown-darwin24.0.0'),
    ('arm64-pc-darwin24.0.0', 'aarch64-pc-darwin24.0.0'),
    ('arm64e-custom-darwin27.1', 'arm64e-custom-darwin27.1'),
    ('arm64-unknown-macosx15.0', 'aarch64-unknown-macosx15.0'),
    ('x86_64-unknown-darwin', 'x86_64-unknown-darwin'),
):
    result = subprocess.run(['bash', '-c', darwin_identity_probe, '--', triple],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == expected, (triple, result.stdout)

for triple in (
    'arm64-unknown-ios18.0',
    'arm64--darwin24.0',
    'arm64-unknown-darwin24.0-simulator',
    'arm64-unknown-macosx15.0-macabi',
    'arm64-unknown-darwin24.0.0.0',
):
    result = subprocess.run(['bash', '-c', darwin_identity_probe, '--', triple],
                            capture_output=True, text=True)
    assert result.returncode != 0, (triple, result.stdout)

# Apple arm64e has a distinct pointer-authentication ABI. It must remain
# different from ordinary arm64 even when the OS/version spelling agrees.
macos_key_probe = ('set -euo pipefail\n' + helpers + '\n'
                   + 'macos_target_abi_key "$1"\n')
for triple, expected in (
    ('arm64-apple-macosx27.2', 'aarch64-apple-macosx27.2.0'),
    ('arm64e-apple-macosx27.2', 'arm64e-apple-macosx27.2.0'),
    ('arm64e-apple-darwin27.2.0', 'arm64e-apple-macosx27.2.0'),
):
    result = subprocess.run(['bash', '-c', macos_key_probe, '--', triple],
                            capture_output=True, text=True, check=True)
    assert result.stdout.strip() == expected, (triple, result.stdout)

# Installed Clang/Clang++ may report a versioned Darwin kernel triple
# representing the configured macOS product ABI. The ABI comparison in usable()
# and the SDK/link/runtime probes are still mandatory; a bare Darwin or
# different architecture is not interchangeable.
assert s.count('native_installed_target_matches_host "$target" || {') == 2
installed_target_probe = ('set -euo pipefail\n' + helpers + '\n'
                          'host_os=macos\n'
                          'host_tag="$2"\n'
                          'darwin_cmake_arch="$3"\n'
                          'native_installed_target_matches_host "$1"\n')
for triple, arch, selected, accepted in (
    ('aarch64-apple-macosx27.3', 'aarch64', 'arm64', True),
    ('arm64-apple-macosx27.3.0', 'aarch64', 'arm64', True),
    ('arm64e-apple-macosx27.3', 'aarch64', 'arm64e', True),
    ('aarch64-apple-macosx27.3', 'aarch64', 'arm64e', False),
    ('arm64e-apple-macosx27.3', 'aarch64', 'arm64', False),
    ('x86_64-apple-macosx15.6', 'x86_64', 'x86_64', True),
    ('aarch64-apple-darwin27.3.0', 'aarch64', 'arm64', True),
    ('arm64-apple-darwin24.0.0', 'aarch64', 'arm64', True),
    ('arm64e-apple-darwin27.3.0', 'aarch64', 'arm64e', True),
    ('aarch64-apple-darwin27.3.0', 'aarch64', 'arm64e', False),
    ('arm64e-apple-darwin27.3.0', 'aarch64', 'arm64', False),
    ('aarch64-apple-darwin', 'aarch64', 'arm64', False),
    ('aarch64-apple-macosx', 'aarch64', 'arm64', False),
    ('aarch64-apple-ios27.3', 'aarch64', 'arm64', False),
    ('aarch64-apple-macosx27.3-simulator', 'aarch64', 'arm64', False),
):
    result = subprocess.run(
        ['bash', '-c', installed_target_probe, '--', triple, arch, selected],
        capture_output=True, text=True,
    )
    assert (result.returncode == 0) == accepted, (
        triple, result.returncode, result.stderr,
    )

# Keep the compiler-rt, native LLVM default, and platform checks distinct.
assert '"-DLLVM_DEFAULT_TARGET_TRIPLE=$llvm_default_target_triple"' in s
assert '"-DLLVM_HOST_TRIPLE=$llvm_host_triple"' in s
assert "LLVM_TARGETS_TO_BUILD='AArch64;X86;PowerPC'" in s
if cmake.is_file():  # Submodule may not be initialized in standalone CI.
    llvm = cmake.read_text()
    assert "LLVM_MACOS_EXPLICIT_DEFAULT_TRIPLE" in llvm
    assert "CMAKE_OSX_DEPLOYMENT_TARGET" in llvm
# Verify a stale compiler --target is not concealed in generated CMake
# compiler information after CMakeCache.txt has been cleared.
for lang in ("C", "CXX", "ASM"):
    assert f"-UCMAKE_{lang}_COMPILER_ARG1" in s
assert "native_llvm_reset_compiler_arg1_metadata || {" in s
assert "if native_llvm_cmake_compiler_arg1_poisoned; then" in s
arg1_helpers = "\n".join(bootstrap_function(name) for name in (
    "native_llvm_cmake_compiler_arg1_poisoned",
    "native_llvm_reset_compiler_arg1_metadata",
))
with tempfile.TemporaryDirectory(prefix="whp-native-llvm-arg1-") as td:
    build = Path(td)
    cache = build / "CMakeCache.txt"
    metadata_dir = build / "CMakeFiles" / "fixture"
    metadata_dir.mkdir(parents=True)
    compiler_file = metadata_dir / "CMakeCCompiler.cmake"
    compiler_file.write_text(
        'set(CMAKE_C_COMPILER_ARG1 "--target=arm64e-apple-darwin27.2")\n')
    cache.write_text("CMAKE_C_COMPILER_ARG1:STRING=\n")
    probe = (
        'set -euo pipefail\nLLVM_BUILD_DIR="$1"\n' + arg1_helpers
        + '\nnative_llvm_cmake_compiler_arg1_poisoned\n'
        + 'native_llvm_reset_compiler_arg1_metadata\n'
        + 'if native_llvm_cmake_compiler_arg1_poisoned; then exit 1; fi\n'
    )
    result = subprocess.run(
        ["bash", "-c", probe, "--", str(build)],
        capture_output=True, text=True, check=True)
    assert "clearing stale CMake compiler ARG1" in result.stderr
    assert not compiler_file.exists() and cache.exists()

    if shutil.which("cmake") and shutil.which("ninja"):
        # Real CMake reproducer: -U alone does not clear the generated file.
        src = build / "src"
        src.mkdir()
        (src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.21)\n"
            "project(arg1_probe LANGUAGES C CXX)\n")
        output = build / "out"
        cmake_cmd = ["cmake", "-G", "Ninja", "-S", str(src), "-B", str(output)]
        subprocess.run(cmake_cmd + ["-DCMAKE_C_COMPILER_ARG1=-DSTALE_C_TRIPLE"],
                       stdout=subprocess.DEVNULL, check=True)
        infos = list((output / "CMakeFiles").glob("*/CMakeCCompiler.cmake"))
        assert len(infos) == 1
        assert "STALE_C_TRIPLE" in infos[0].read_text()
        subprocess.run(cmake_cmd + ["-UCMAKE_C_COMPILER_ARG1"],
                       stdout=subprocess.DEVNULL, check=True)
        assert "STALE_C_TRIPLE" in infos[0].read_text()
        subprocess.run(
            ["bash", "-c",
             'set -euo pipefail\nLLVM_BUILD_DIR="$1"\n' + arg1_helpers
             + '\nnative_llvm_reset_compiler_arg1_metadata\n',
             "--", str(output)],
            capture_output=True, check=True)
        subprocess.run(cmake_cmd + ["-UCMAKE_C_COMPILER_ARG1"],
                       stdout=subprocess.DEVNULL, check=True)
        assert "STALE_C_TRIPLE" not in infos[0].read_text()

print("Native LLVM explicit macOS host/default triples: verified")
