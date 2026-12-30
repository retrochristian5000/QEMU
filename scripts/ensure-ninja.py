#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import platform
import shlex
import shutil
import subprocess
import sys
import tempfile
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import seed_directory, user_cache_root, cache_absolute_path
from bootstrap_env import clean_host_environment, reconcile_submodule, select_native_sdk
SUBMODULE_REL = pathlib.Path('toolchains/ninja-builder')
SUBMODULE_DIR = ROOT / SUBMODULE_REL
NINJA_BOOTSTRAP_SCHEMA='9'
APPLE_SILICON_MACHINES = ('arm64', 'arm64e', 'aarch64')


def run_text(command: List[str], cwd: pathlib.Path | None = None) -> str:
    completed = subprocess.run(
        command,
        cwd=cwd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.strip() or completed.stdout.strip()
        raise RuntimeError(f"command failed: {' '.join(command)}{': ' + detail if detail else ''}")
    return completed.stdout.strip()


def git_checkout_available() -> bool:
    git = os.environ.get('GIT') or os.environ.get('WHP_GIT_SEED') or 'git'
    return shutil.which(git) is not None and (ROOT / '.git').exists()


def archive_source_signature() -> str:
    digest = hashlib.sha256()
    if not (SUBMODULE_DIR / 'configure.py').is_file():
        raise RuntimeError(
            f'bundled Ninja source is unavailable: {SUBMODULE_DIR}; '
            'initialize toolchains/ninja-builder or use a Git checkout'
        )
    for path in sorted(SUBMODULE_DIR.rglob('*')):
        if not path.is_file() or '.git' in path.parts or 'build' in path.parts:
            continue
        digest.update(str(path.relative_to(SUBMODULE_DIR)).encode('utf-8'))
        digest.update(b'\0')
        digest.update(path.read_bytes())
        digest.update(b'\0')
    return f'archive-{digest.hexdigest()}'


def ensure_ninja_source() -> str:
    # host-tools.sh publishes GIT only after selecting the downstream tool.
    git = os.environ.get('GIT') or os.environ.get('WHP_GIT_SEED') or 'git'
    if (os.environ.get('GIT') or os.environ.get('WHP_GIT_SEED')) and not shutil.which(git):
        raise RuntimeError(f'Ninja Git seed is not executable: {git}')
    if not git_checkout_available():
        return archive_source_signature()

    revision = reconcile_submodule(ROOT, SUBMODULE_REL, git=git)

    dirty = run_text(
        [git, '-C', str(SUBMODULE_DIR), 'status', '--porcelain', '--untracked-files=no']
    )
    if dirty:
        raise RuntimeError(
            'bundled Ninja submodule has tracked changes; commit them in the Ninja fork '
            'and update the QEMU gitlink'
        )
    return revision


def select_host_cxx() -> str:
    requested = os.environ.get('CXX_FOR_BUILD')
    if requested:
        return requested

    adapter = seed_directory(ROOT) / 'cxx.sh'
    if adapter.is_file() and os.access(adapter, os.X_OK):
        completed = subprocess.run(
            [str(adapter), '--print-cxx'],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        candidate = completed.stdout.strip()
        if completed.returncode == 0 and candidate:
            return candidate
        detail = completed.stderr.strip()
        raise RuntimeError(
            'QEMU cxx.sh could not resolve the Ninja build C++ compiler'
            + (f': {detail}' if detail else '')
        )

    raise RuntimeError('a native host C++17 compiler is required to bootstrap bundled Ninja')


def select_host_sdkroot() -> str:
    return select_native_sdk(ROOT)


def compiler_supports_macos_arch(cxx: str, sdkroot: str, arch: str) -> bool:
    argv = shlex.split(cxx)
    if not argv or platform.system() != 'Darwin' or not sdkroot:
        return False

    # Match QEMU's own ARM64e admission gate: verify the ABI feature macros
    # and execute an indirect function-pointer call, not just a trivial main.
    # The C++ helper must exercise pointer authentication on supported hosts.
    source = 'int main() { return 0; }\n'
    if arch == 'arm64e':
        source = (
            '#if !defined(__arm64e__) || !defined(__PTRAUTH__)\n'
            '#error "Clang did not select the ARM64e pointer-authentication ABI"\n'
            '#endif\n'
            '#if !__has_feature(ptrauth_calls)\n'
            '#error "Clang ARM64e indirect-call authentication is unavailable"\n'
            '#endif\n'
            'static int whp_ninja_probe_callback(void) { return 0; }\n'
            'int main(void) {\n'
            '    int (*volatile callback)(void) = whp_ninja_probe_callback;\n'
            '    return callback();\n'
            '}\n'
        )

    # Probe the same sanitized SDK, target and linker flags as the actual
    # bootstrap. Ambient recipe paths must not decide host ABI admission.
    env = bootstrap_environment(cxx, sdkroot, macos_arch=arch)
    with tempfile.TemporaryDirectory(prefix='whp-ninja-arch-') as tmp:
        output = pathlib.Path(tmp) / 'probe'
        completed = subprocess.run(
            [
                *argv,
                *shlex.split(env['CXXFLAGS']),
                '-x', 'c++', '-',
                *shlex.split(env['LDFLAGS']),
                '-o', str(output),
            ],
            env=env,
            input=source,
            text=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        if completed.returncode != 0 or not output.is_file():
            return False
        # Require the actual Mach-O subtype and a successful execution; an
        # accepted compiler flag or an arm64-only binary is not proof of arm64e.
        # macOS 15 can link arm64e while rejecting it at launch.
        return binary_has_macos_arch(output, arch) and binary_is_usable(output)


def select_host_macos_arch(cxx: str, sdkroot: str) -> str:
    if platform.system() != 'Darwin':
        return ''

    requested = os.environ.get('NINJA_MACOS_ARCH', 'auto')
    if requested not in ('auto', 'arm64', 'arm64e', 'x86_64'):
        raise RuntimeError(
            'NINJA_MACOS_ARCH must be auto, arm64, arm64e, or x86_64: '
            f'{requested}'
        )

    machine = platform.machine().lower()
    if machine in APPLE_SILICON_MACHINES:
        if requested == 'auto':
            if compiler_supports_macos_arch(cxx, sdkroot, 'arm64e'):
                return 'arm64e'
            return 'arm64'
        if requested == 'arm64':
            return 'arm64'
        if requested == 'arm64e':
            if not compiler_supports_macos_arch(cxx, sdkroot, 'arm64e'):
                raise RuntimeError(
                    'requested Ninja arm64e bootstrap cannot be compiled, linked, '
                    'and executed by the selected compiler, SDK, and host macOS'
                )
            return 'arm64e'
        raise RuntimeError(
            f'requested Ninja macOS architecture is not native to Apple Silicon: {requested}'
        )

    if machine in ('x86_64', 'amd64'):
        if requested in ('auto', 'x86_64'):
            return 'x86_64'
        raise RuntimeError(
            f'requested Ninja macOS architecture is not native to x86_64: {requested}'
        )

    raise RuntimeError(f'unsupported macOS host architecture for Ninja bootstrap: {machine}')


def select_compiler_cache() -> str:
    policy = os.environ.get('COMPILER_CACHE', 'auto')
    if policy not in ('auto', 'ccache', 'sccache', 'none'):
        raise RuntimeError(
            f'COMPILER_CACHE must be auto, ccache, sccache, or none: {policy}'
        )

    explicit = os.environ.get('WHP_COMPILER_CACHE_CMD', '')
    if policy == 'none':
        if explicit:
            raise RuntimeError('COMPILER_CACHE=none conflicts with WHP_COMPILER_CACHE_CMD')
        return ''
    if explicit:
        argv = shlex.split(explicit)
        if len(argv) != 1:
            raise RuntimeError('WHP_COMPILER_CACHE_CMD must name exactly one executable')
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if not path or not pathlib.Path(path).is_file() or not os.access(path, os.X_OK):
            raise RuntimeError(f'compiler cache is not executable: {candidate}')
        cache_kind = pathlib.Path(path).name
        if cache_kind not in ('ccache', 'sccache'):
            raise RuntimeError(f'unsupported compiler cache command: {path}')
        if policy != 'auto' and policy != cache_kind:
            raise RuntimeError(
                f'COMPILER_CACHE={policy} conflicts with WHP_COMPILER_CACHE_CMD={explicit}'
            )
        return str(path)

    names = ('ccache', 'sccache') if policy == 'auto' else (policy,)
    for name in names:
        path = shutil.which(name)
        if path:
            return path
    if policy != 'auto':
        raise RuntimeError(f'requested compiler cache is not installed: {policy}')
    return ''


def compiler_cache_directory(cache_name: str) -> pathlib.Path:
    """Use the same local cache root and raw host tag as the shell wrappers."""
    if cache_name == 'ccache':
        requested = os.environ.get('CCACHE_DIR')
    elif cache_name == 'sccache':
        requested = os.environ.get('SCCACHE_DIR')
    else:
        raise RuntimeError(f'unsupported compiler cache provider: {cache_name}')
    if requested:
        return cache_absolute_path(requested, os.environ)
    override = os.environ.get('WHP_COMPILER_CACHE_ROOT')
    root = (cache_absolute_path(override, os.environ) if override else
            user_cache_root(platform.system()) / 'compiler')
    cache_tag = f'{platform.system()}-{platform.machine()}'
    return root.resolve() / f'{cache_name}-{cache_tag}'


def apply_compiler_cache_budget(env: dict[str, str], cache_name: str) -> None:
    """Match whp-build/compiler-cache-policy.sh without launching a shell."""
    budget = env.get('WHP_COMPILER_CACHE_SIZE', '')
    if not budget:
        return
    magnitude = budget[:-1]
    if (budget[-1] not in 'MG' or not 1 <= len(magnitude) <= 8 or
            magnitude.startswith('0') or not magnitude.isascii() or
            not magnitude.isdecimal()):
        raise RuntimeError('WHP_COMPILER_CACHE_SIZE must be a positive integer '
                           '(up to eight digits) followed by M or G')
    if cache_name == 'ccache' and not env.get('CCACHE_CONFIGPATH'):
        env.setdefault('CCACHE_MAXSIZE', budget)
    elif cache_name == 'sccache' and not env.get('SCCACHE_CONF'):
        env.setdefault('SCCACHE_CACHE_SIZE', budget)


def compiler_version(command: str) -> str:
    argv = shlex.split(command)
    if not argv:
        raise RuntimeError('empty host C++ compiler command')
    executable = shutil.which(argv[0]) if not pathlib.Path(argv[0]).is_absolute() else argv[0]
    if not executable or not pathlib.Path(executable).exists():
        raise RuntimeError(f'host C++ compiler is not executable: {argv[0]}')
    completed = subprocess.run(
        [*argv, '--version'],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    first = completed.stdout.splitlines()[0] if completed.stdout else ''
    if completed.returncode != 0 or not first:
        raise RuntimeError(f'could not identify host C++ compiler: {command}')
    return first


def producer_file_identity(path: pathlib.Path) -> dict:
    """Cheap change detection for a resolved native producer."""
    actual = path.resolve(strict=True)
    metadata = actual.stat()
    return {
        'path': str(actual),
        'device': metadata.st_dev,
        'inode': metadata.st_ino,
        'size': metadata.st_size,
        'mtime_ns': metadata.st_mtime_ns,
        'ctime_ns': metadata.st_ctime_ns,
    }


def producer_identity(cxx: str, sdkroot: str) -> str:
    """Revalidate producer inputs on every installed-tool cache lookup.

    Do not hash the whole SDK or compiler on every QEMU invocation.
    SDK settings are small, and file metadata detects ordinary tool updates.
    """
    argv = shlex.split(cxx)
    if not argv:
        raise RuntimeError('empty host C++ compiler command')
    tools = argv[:1]
    if pathlib.Path(argv[0]).name in ('ccache', 'sccache'):
        if len(argv) < 2:
            raise RuntimeError('host C++ cache launcher lacks a compiler')
        tools.append(argv[1])
    compiler = []
    for tool in tools:
        executable = shutil.which(tool)
        if not executable:
            raise RuntimeError(f'host C++ tool is not executable: {tool}')
        compiler.append(producer_file_identity(pathlib.Path(executable)))

    ar = os.environ.get('AR_FOR_BUILD', '')
    archiver = resolve_build_archiver(ar) if ar else shutil.which('ar')
    identity = host_environment_inputs(sdkroot)
    identity.update(
        compiler=compiler,
        archiver=producer_file_identity(pathlib.Path(archiver)) if archiver else None,
    )
    return hashlib.sha256(json.dumps(identity, sort_keys=True).encode('utf-8')).hexdigest()


def host_environment_inputs(sdkroot: str) -> dict:
    """Keep SDK and runtime requirements independent of seed provenance."""
    identity = {'python_version': sys.version}
    if platform.system() == 'Darwin':
        identity['developer_dir'] = os.environ.get('DEVELOPER_DIR', '')
        identity['deployment_target'] = os.environ.get('MACOSX_DEPLOYMENT_TARGET', '')
        if sdkroot:
            sdk = pathlib.Path(sdkroot).resolve(strict=True)
            identity['sdk'] = str(sdk)
            settings = {}
            for name in ('SDKSettings.json', 'SDKSettings.plist'):
                path = sdk / name
                if path.is_file():
                    with path.open('rb') as stream:
                        digest = hashlib.sha256()
                        for chunk in iter(lambda: stream.read(65536), b''):
                            digest.update(chunk)
                    settings[name] = digest.hexdigest()
            identity['sdk_settings'] = settings
    return identity


def host_environment_identity(sdkroot: str) -> str:
    return hashlib.sha256(
        json.dumps(host_environment_inputs(sdkroot), sort_keys=True).encode('utf-8')
    ).hexdigest()


def marker_text(
    revision: str,
    cxx: str,
    cxx_version: str,
    sdkroot: str,
    macos_arch: str = '',
    *, producer: str, environment: str | None = None,
) -> str:
    return (
        f'NINJA_BOOTSTRAP_SCHEMA={NINJA_BOOTSTRAP_SCHEMA}\n'
        f'SOURCE_DIR={ROOT}\n'
        f'NINJA_GIT_COMMIT={revision}\n'
        f'HOST_SYSTEM={platform.system()}\n'
        f'HOST_MACHINE={platform.machine()}\n'
        f'PYTHON={pathlib.Path(sys.executable).resolve()}\n'
        f'CXX={cxx}\n'
        f'CXX_VERSION={cxx_version}\n'
        f'PRODUCER_ID={producer}\n'
        f'SDKROOT={sdkroot}\n'
        f'NINJA_MACOS_ARCH={macos_arch}\n'
        + (f'HOST_ENV_ID={environment}\n' if environment is not None else '')
    )


def installed_marker_matches(marker: pathlib.Path, expected: str) -> bool:
    """Producer changes alone must not discard a validated executable.

    Legacy markers combine producer and SDK inputs in a single digest.
    Accept those only on an exact legacy match; never guess the SDK identity.
    """
    if not marker.is_file() or marker.is_symlink():
        return False
    actual = marker.read_text(encoding='utf-8')
    if actual == expected:
        return True
    legacy = ''.join(line for line in expected.splitlines(keepends=True)
                     if not line.startswith('HOST_ENV_ID='))
    if actual == legacy:
        return True
    if not any(line.startswith('HOST_ENV_ID=') for line in actual.splitlines()):
        return False

    def contract(text):
        return [line for line in text.splitlines()
                if not line.startswith(('CXX=', 'CXX_VERSION=', 'PRODUCER_ID='))]

    return contract(actual) == contract(expected)


def ninja_binary(directory: pathlib.Path) -> pathlib.Path:
    for name in ('ninja', 'ninja.exe'):
        candidate = directory / name
        if candidate.is_file():
            return candidate
    return directory / ('ninja.exe' if os.name == 'nt' else 'ninja')


def binary_is_usable(path: pathlib.Path) -> bool:
    if not path.is_file():
        return False
    try:
        completed = subprocess.run(
            [str(path), '--version'],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
    except OSError:
        return False
    return completed.returncode == 0


def binary_has_macos_arch(path: pathlib.Path, arch: str) -> bool:
    if platform.system() != 'Darwin' or not arch:
        return True
    lipo = shutil.which('lipo')
    if not lipo:
        return False
    completed = subprocess.run(
        [lipo, '-archs', str(path)],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return completed.returncode == 0 and arch in completed.stdout.split()


def cached_auto_arm64e_ninja(
    binary: pathlib.Path, marker: pathlib.Path, expected_marker: str,
) -> bool:
    """Reuse an already validated ARM64e helper without re-linking a probe.

    Still verify both the Mach-O slice and actual execution. A cached marker
    alone cannot prove that the current macOS host can launch ARM64e.
    Explicit NINJA_MACOS_ARCH choices keep their usual probe/selection path.
    """
    return (
        platform.system() == 'Darwin'
        and platform.machine().lower() in APPLE_SILICON_MACHINES
        and os.environ.get('NINJA_MACOS_ARCH', 'auto') == 'auto'
        and installed_marker_matches(marker, expected_marker)
        and binary_has_macos_arch(binary, 'arm64e')
        and binary_is_usable(binary)
    )


def atomic_install(staging: pathlib.Path, final: pathlib.Path) -> None:
    backup = final.with_name(final.name + f'.old.{os.getpid()}')
    shutil.rmtree(backup, ignore_errors=True)
    if final.exists():
        final.rename(backup)
    try:
        staging.rename(final)
    except Exception:
        if not final.exists() and backup.exists():
            backup.rename(final)
        raise
    shutil.rmtree(backup, ignore_errors=True)


def copy_ninja_source(destination: pathlib.Path) -> None:
    # configure.py can regenerate lexer/parser sources when re2c is installed.
    # Build from an isolated source copy so optional host tools can never dirty
    # the pinned Ninja submodule.
    shutil.copytree(
        SUBMODULE_DIR,
        destination,
        symlinks=True,
        ignore=shutil.ignore_patterns('.git', 'build', 'build.ninja', 'ninja', 'ninja.exe'),
    )


def resolve_build_archiver(value: str) -> str:
    """Freeze an externally selected host ar before changing build directory.

    Keep the invoked symlink basename (not Path.resolve()), since archive
    providers can be multicall tools. Never interpret AR_FOR_BUILD as a shell
    command or inherit QEMU artifact AR for a native Ninja bootstrap.
    """
    requested = value
    if not requested:
        raise RuntimeError("AR_FOR_BUILD must name a host archiver")
    # A path may contain spaces, but a bare executable name must not smuggle
    # arguments or silently resolve a same-named local file outside PATH.
    if os.path.sep in requested:
        candidate = requested
    elif any(c.isspace() for c in requested):
        raise RuntimeError(f"AR_FOR_BUILD must name one executable: {value}")
    else:
        candidate = shutil.which(requested)
    if not candidate or not os.path.isfile(candidate) or not os.access(candidate, os.X_OK):
        raise RuntimeError(f"AR_FOR_BUILD is not executable: {value}")
    return os.path.abspath(candidate)


def select_host_re2c() -> str:
    adapter = seed_directory(ROOT) / 're2c.sh'
    return run_text(['/bin/sh', str(adapter), '--print-optional'])


def bootstrap_environment(
    cxx: str,
    sdkroot: str,
    compiler_cache: str = '',
    compiler_cache_dir: pathlib.Path | None = None,
    macos_arch: str = '',
) -> dict[str, str]:
    bootstrap_env = clean_host_environment(os.environ)
    # Ninja is a host build helper. Do not let ambient target/search-path state
    # choose headers, libraries, architectures, or CMake/pkg-config prefixes
    # before the platform wrapper has a chance to sanitize the main QEMU build.
    # Explicit host compiler, SDK, cache and archive-tool inputs are restored
    # below after this isolation boundary.
    for key in (
        'CC', 'CFLAGS', 'CXXFLAGS', 'CPPFLAGS', 'LDFLAGS', 'AR', 'SDKROOT',
        'CCACHE_DIR', 'SCCACHE_DIR',
        'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'OBJC_INCLUDE_PATH',
        'COMPILER_PATH', 'GCC_EXEC_PREFIX', 'LIBRARY_PATH',
        'DYLD_LIBRARY_PATH', 'DYLD_FALLBACK_LIBRARY_PATH',
        'DYLD_INSERT_LIBRARIES', 'CMAKE_PREFIX_PATH', 'CMAKE_LIBRARY_PATH',
        'CMAKE_INCLUDE_PATH', 'PKG_CONFIG_PATH', 'PKG_CONFIG_LIBDIR',
        'PKG_CONFIG_SYSROOT_DIR', 'ACLOCAL_PATH', 'ARCHFLAGS',
    ):
        bootstrap_env.pop(key, None)

    bootstrap_env['CXX'] = cxx
    if compiler_cache:
        cache_name = pathlib.Path(compiler_cache).name
        if cache_name not in ('ccache', 'sccache'):
            raise RuntimeError(f'unsupported compiler cache command: {compiler_cache}')
        apply_compiler_cache_budget(bootstrap_env, cache_name)
        bootstrap_env['CXX'] = f'{shlex.quote(compiler_cache)} {cxx}'
        if compiler_cache_dir is not None:
            if cache_name == 'ccache':
                bootstrap_env['CCACHE_DIR'] = str(compiler_cache_dir)
            else:
                bootstrap_env['SCCACHE_DIR'] = str(compiler_cache_dir)
        if cache_name == 'sccache':
            # Match whp-build/sccache-policy.sh, even without an explicit
            # cache directory. Preserve explicit environment/config values.
            profile = bootstrap_env.get('WHP_SCCACHE_PROFILE', 'conservative')
            if profile not in ('conservative', 'performance'):
                raise RuntimeError('WHP_SCCACHE_PROFILE must be conservative or performance')
            if not bootstrap_env.get('SCCACHE_CONF'):
                bootstrap_env.setdefault(
                    'SCCACHE_IDLE_TIMEOUT', '600' if profile == 'performance' else '180',
                )
                if profile == 'performance':
                    bootstrap_env.setdefault('SCCACHE_CACHE_ZSTD_LEVEL', '1')
            if 'SCCACHE_IDLE_TIMEOUT' in bootstrap_env:
                timeout = bootstrap_env['SCCACHE_IDLE_TIMEOUT']
                if not timeout or not timeout.isascii() or not timeout.isdecimal():
                    raise RuntimeError('SCCACHE_IDLE_TIMEOUT must be seconds (0 means never)')

    if sdkroot:
        flags = []
        if platform.system() == 'Darwin' and macos_arch:
            flags.extend(('-arch', macos_arch))
        flags.extend(('-isysroot', shlex.quote(sdkroot)))
        common_flags = ' '.join(flags)
        bootstrap_env['SDKROOT'] = sdkroot
        bootstrap_env['CXXFLAGS'] = common_flags
        # Ninja's configure.py already forwards CXXFLAGS to the C++ linker.
        # Keep only additional link options here, not a second SDK/arch pair.
        link_flags = ''
        if platform.system() == 'Darwin':
            # Ninja is a build helper, not a QEMU deliverable. Optimize and
            # dead-strip the helper itself without leaking these flags into
            # QEMU, firmware, or cross-toolchain link commands.
            link_flags = '-Wl,-O2 -Wl,-dead_strip'
        bootstrap_env['LDFLAGS'] = link_flags
    if os.environ.get('AR_FOR_BUILD'):
        native_ar = resolve_build_archiver(os.environ['AR_FOR_BUILD'])
        bootstrap_env['AR_FOR_BUILD'] = native_ar
        bootstrap_env['AR'] = native_ar
    return bootstrap_env


def bootstrap_job_limit() -> int:
    """Limit the final self-rebuild, not the serial first-stage compiler.

    NINJA_BOOTSTRAP_JOBS is an explicit override. The ordinary QEMU JOBS
    budget may further reduce the conservative two-job bootstrap default.
    Neither setting changes the cached binary's ABI or artifact identity.
    """
    explicit = os.environ.get('NINJA_BOOTSTRAP_JOBS', '')
    ordinary = os.environ.get('JOBS', '')
    value = explicit or ordinary or '2'
    if not value.isascii() or not value.isdecimal():
        raise RuntimeError('NINJA_BOOTSTRAP_JOBS/JOBS must be a positive integer')
    jobs = int(value)
    if jobs < 1 or jobs > 2147483647:
        raise RuntimeError('NINJA_BOOTSTRAP_JOBS/JOBS must be between 1 and 2147483647')
    return jobs if explicit else min(2, jobs)


def ensure_bundled_ninja(qemu_build_dir: pathlib.Path) -> pathlib.Path:
    revision = ensure_ninja_source()
    cxx = select_host_cxx()
    sdkroot = select_host_sdkroot()
    compiler_cache = select_compiler_cache()
    cxx_version = compiler_version(cxx)
    producer = producer_identity(cxx, sdkroot)
    environment = host_environment_identity(sdkroot)

    host_tag = f'{platform.system().lower()}-{platform.machine().lower()}'
    host_tools_root = qemu_build_dir.parent / '.whp-host-tools'
    final_dir = host_tools_root / f'ninja-{host_tag}'
    marker = final_dir / '.whp-ninja-tool'
    binary = ninja_binary(final_dir)

    # On repeated Apple Silicon builds, a matching installed ARM64e Ninja
    # is already a stronger runtime check than another temporary C++ link.
    # This fast path avoids the compiler probe only for auto selection.
    arm64e_marker = marker_text(revision, cxx, cxx_version, sdkroot, 'arm64e',
                             producer=producer, environment=environment)
    if cached_auto_arm64e_ninja(binary, marker, arm64e_marker):
        print(f'Reused bundled Ninja: {binary}', file=sys.stderr)
        return binary.resolve()

    macos_arch = select_host_macos_arch(cxx, sdkroot)
    expected_marker = marker_text(revision, cxx, cxx_version, sdkroot, macos_arch,
                                  producer=producer, environment=environment)
    if (
        installed_marker_matches(marker, expected_marker)
        and binary_is_usable(binary)
        and binary_has_macos_arch(binary, macos_arch)
    ):
        print(f'Reused bundled Ninja: {binary}', file=sys.stderr)
        return binary.resolve()

    if marker.is_file():
        print('WHP Ninja: cached helper identity or runtime validation changed; '
              'rebuilding bundled Ninja', file=sys.stderr)
    # Resolve only when rebuilding; a usable installed Ninja needs no re2c.
    re2c = select_host_re2c()
    host_tools_root.mkdir(parents=True, exist_ok=True)
    staging = host_tools_root / f'{final_dir.name}.new.{os.getpid()}'
    shutil.rmtree(staging, ignore_errors=True)
    staging.mkdir(parents=True)
    staged_source = staging / 'source'
    bootstrap_dir = staging / 'bootstrap'
    copy_ninja_source(staged_source)
    bootstrap_dir.mkdir()

    compiler_cache_dir = None
    if compiler_cache:
        compiler_cache_dir = compiler_cache_directory(pathlib.Path(compiler_cache).name)
        compiler_cache_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    bootstrap_env = bootstrap_environment(
        cxx,
        sdkroot,
        compiler_cache,
        compiler_cache_dir,
        macos_arch,
    )

    bootstrap_env['RE2C'] = re2c
    print(f'Bundled Ninja re2c: {re2c or "checked-in sources"}', file=sys.stderr)

    print(
        f'Bootstrapping bundled Ninja {revision[:12]} with {cxx_version}',
        file=sys.stderr,
    )
    if sdkroot:
        print(f'Bundled Ninja macOS SDK: {sdkroot}', file=sys.stderr)
    if macos_arch:
        print(f'Bundled Ninja macOS arch: {macos_arch}', file=sys.stderr)
    if compiler_cache and compiler_cache_dir is not None:
        print(
            f'Bundled Ninja compiler cache: {compiler_cache} ({compiler_cache_dir})',
            file=sys.stderr,
        )
    try:
        jobs = bootstrap_job_limit()
        print(f'Bundled Ninja final self-rebuild jobs: {jobs}', file=sys.stderr)
        subprocess.run(
            [sys.executable, str(staged_source / 'configure.py'), '--bootstrap',
             '--bootstrap-jobs', str(jobs)],
            cwd=bootstrap_dir,
            env=bootstrap_env,
            stdout=sys.stderr,
            stderr=sys.stderr,
            check=True,
        )
        staged_binary = ninja_binary(bootstrap_dir)
        if not binary_is_usable(staged_binary):
            raise RuntimeError(f'bundled Ninja bootstrap did not produce a usable binary: {staged_binary}')
        if not binary_has_macos_arch(staged_binary, macos_arch):
            raise RuntimeError(
                f'bundled Ninja bootstrap produced the wrong macOS architecture: '
                f'expected {macos_arch or "native"}'
            )
        published_binary = staging / staged_binary.name
        shutil.copy2(staged_binary, published_binary)
        if not binary_is_usable(published_binary):
            raise RuntimeError(f'copied bundled Ninja binary is unusable: {published_binary}')
        if not binary_has_macos_arch(published_binary, macos_arch):
            raise RuntimeError(
                f'copied bundled Ninja has the wrong macOS architecture: '
                f'expected {macos_arch or "native"}'
            )
        shutil.rmtree(staged_source)
        shutil.rmtree(bootstrap_dir)
        (staging / '.whp-ninja-tool').write_text(expected_marker, encoding='utf-8')
        atomic_install(staging, final_dir)
    except Exception:
        shutil.rmtree(staging, ignore_errors=True)
        raise

    binary = ninja_binary(final_dir)
    print(f'Bundled Ninja ready: {binary}', file=sys.stderr)
    return binary.resolve()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--build-dir', required=True)
    args = parser.parse_args()

    try:
        path = ensure_bundled_ninja(pathlib.Path(args.build_dir).expanduser().resolve())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f'error: bundled Ninja bootstrap failed: {exc}', file=sys.stderr)
        return 1

    print(path)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
