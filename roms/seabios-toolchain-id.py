#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Fingerprint the tools used by SeaBIOS without hashing large LLVM binaries."""

import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


def identify_file(path):
    try:
        resolved = path.resolve(strict=True)
        info = resolved.stat()
    except FileNotFoundError:
        return None

    identity = [str(resolved), info.st_dev, info.st_ino, info.st_size,
                info.st_mtime_ns, info.st_ctime_ns, info.st_mode]
    # Hash small wrappers and revision markers; use metadata for large tools.
    # Avoid reading hundreds of megabytes of compiler data on every build.
    if resolved.is_file() and info.st_size <= 128 * 1024:
        identity.append(hashlib.sha256(resolved.read_bytes()).hexdigest())
    return identity


def validate_managed_gnu(marker, root):
    """Reject a fork-built suite whose recorded pins no longer match HEAD."""
    fields = dict(line.split('=', 1) for line in marker.read_text().splitlines()
                  if '=' in line)
    if fields.get('GCC_SOURCE_MODE') != 'fork':
        raise ValueError('managed GNU x86 marker lacks fork provenance')
    if not (root / '.git').exists():
        raise ValueError('cannot verify managed GNU x86 pins without QEMU Git metadata')
    git_env = {key: value for key, value in os.environ.items()
               if not key.startswith('GIT_')}
    for module, field in (('toolchains/gcc', 'GCC_SOURCE_REVISION'),
                          ('toolchains/binutils-gdb', 'BINUTILS_SOURCE_REVISION')):
        entry = subprocess.check_output(
            ['git', '-C', str(root), 'ls-tree', 'HEAD', '--', module],
            env=git_env, text=True).split()
        if (len(entry) != 4 or entry[:2] != ['160000', 'commit']
                or entry[3] != module or fields.get(field) != entry[2]):
            raise ValueError(f'{module} pin changed or is unavailable; '
                             'rerun QEMU build.sh to refresh the managed GNU toolchain')


def fingerprint(cross_prefix, hostcc):
    compiler = cross_prefix + 'gcc'
    tools = [compiler, *(cross_prefix + name for name in
                        ('cpp', 'as', 'ld', 'objcopy', 'objdump', 'strip', 'nm'))]
    # Fingerprint both known launchers and the actual native compiler.
    # Compiler arguments are not executable identities.
    for tool in shlex.split(hostcc):
        tools.append(tool)
        if Path(tool).name not in ('sccache', 'ccache'):
            break
    # An explicitly selected NASM is part of the firmware compiler identity.
    if os.environ.get('BIOS_IRQ_ASM') == 'nasm':
        tools.extend(shlex.split(os.environ.get('NASM', 'nasm'))[:1])
    if os.environ.get('SEABIOS_LINKER', 'toolchain') != 'toolchain':
        tools.extend(shlex.split(os.environ.get('SEABIOS_LINKER_PATH', ''))[:1])
    identities = {}
    checked_gnu = set()
    for tool in tools:
        selected = shutil.which(tool)
        if selected is None:
            if tool == compiler and os.environ.get('SEABIOS_MANAGED_GNU') == '1':
                raise ValueError('managed GNU x86 driver is missing; rerun QEMU build.sh')
            identities[tool] = None
            continue
        # Preserve the invocation path: llvm-strip and llvm-objcopy can be
        # aliases of the same executable with different argv[0] semantics.
        path = Path(os.path.abspath(selected))
        identities[tool] = [str(path), identify_file(path)]
        prefix = path.parent.parent
        gnu_marker = prefix / '.whp-i386-gnu-toolchain'
        if (tool == compiler and os.environ.get('SEABIOS_MANAGED_GNU') == '1'
                and not gnu_marker.is_file()):
            raise ValueError('managed GNU x86 marker is missing; rerun QEMU build.sh')
        if gnu_marker.is_file() and gnu_marker not in checked_gnu:
            validate_managed_gnu(gnu_marker, Path(__file__).resolve().parent.parent)
            identities[str(gnu_marker)] = identify_file(gnu_marker)
            checked_gnu.add(gnu_marker)
        if tool == compiler and gnu_marker.is_file():
            # A GCC driver may remain unchanged while cc1 is replaced.
            cc1 = subprocess.check_output(
                [str(path), '-print-prog-name=cc1'], text=True,
                stderr=subprocess.DEVNULL).strip()
            selected_cc1 = shutil.which(cc1) if cc1 else None
            if not selected_cc1:
                raise ValueError('managed GNU x86 cc1 is missing; rerun QEMU build.sh')
            frontend = Path(selected_cc1).resolve(strict=True)
            if prefix.resolve() not in frontend.parents:
                raise ValueError('managed GNU x86 cc1 resolves outside its installation')
            identities['gcc-cc1'] = identify_file(frontend)
        marker = prefix / '.whp-i386-toolchain'
        if marker.is_file():
            for dependency in (
                marker,
                prefix / 'libexec' / 'seabios-llvm-objdump.py',
                *(prefix / 'llvm' / 'bin' / name for name in
                  ('clang', 'ld.lld', 'llvm-objcopy', 'llvm-objdump',
                   'llvm-strip')),
                prefix / 'llvm' / '.whp-native-llvm',
            ):
                identities[str(dependency)] = identify_file(dependency)

    encoded = json.dumps(identities, sort_keys=True, separators=(',', ':'))
    return hashlib.sha256(encoded.encode('utf-8')).hexdigest()


# These variables control the outer QEMU graph or progress display, not
# the firmware compiler, linker or Kconfig. Keep unknown variables in the
# fingerprint so new firmware-specific overrides cannot silently go stale.
NON_FIRMWARE_ENV = frozenset({
    'SHLVL', '_', 'PWD', 'OLDPWD', 'WHP_SEABIOS_FORCE_REBUILD',
    'NINJA_STATUS', 'NINJA_STATUS_INTERVAL_MS', 'WHP_OPENBIOS_EDGE_JOBS',
    'JOBS', 'BUILD_TARGETS', 'QEMU_TARGET_LIST', 'QEMU_X86_FAMILY_LINK',
    'QEMU_HOST_MODULES',
})


def firmware_environment(environ):
    return {k: v for k, v in environ.items() if k not in NON_FIRMWARE_ENV}


def build_signature(source, config, mode, make, cross_prefix, hostcc,
                    build_root, output_dir):
    """Cache only clean Git checkouts with known firmware build inputs."""
    source = Path(source).resolve()
    if not (source / '.git').exists():
        print('SeaBIOS cache unavailable: source is not a Git checkout', file=sys.stderr)
        return ''
    git_env = {key: value for key, value in os.environ.items()
               if not key.startswith('GIT_')}

    def git(*args):
        return subprocess.check_output(['git', '-C', str(source), *args],
                                       env=git_env, stderr=subprocess.DEVNULL)

    if Path(os.fsdecode(git('rev-parse', '--show-toplevel')).strip()).resolve() != source:
        print('SeaBIOS cache unavailable: unexpected Git root', file=sys.stderr)
        return ''
    if git('status', '--porcelain', '--untracked-files=all',
           '--ignore-submodules=none'):
        print('SeaBIOS cache unavailable: source checkout is dirty', file=sys.stderr)
        return ''

    roms = Path(__file__).resolve().parent
    root = roms.parent
    inputs = [Path(config), roms / 'Makefile', Path(__file__),
              root / 'scripts/meson-build-seabios.bash',
              root / 'scripts/whp-build/seabios-linker.bash']
    if mode == 'bios':
        inputs.extend(roms.glob('config.seabios-*'))
        inputs.extend(p for p in (roms / 'ide-optionrom').rglob('*')
                      if p.is_file())
    elif mode == 'vgabios':
        inputs.extend(roms.glob('config.vga-*'))
    elif mode == 'grub':
        inputs.append(roms / 'config.seabios-grub')
    else:
        return ''

    # Keep the source checkout clean: local edits use the normal Make path.
    # Environment overrides can change flags, tools and firmware layout.
    env = firmware_environment(os.environ)
    auxiliary = {}
    # SeaBIOS honors an explicit PYTHON command as well as python3.
    python = shlex.split(os.environ.get('PYTHON', 'python3'))
    for tool in (make, 'python3', 'bash', 'nasm', 'iasl', *python[:1]):
        selected = shutil.which(tool)
        auxiliary[tool] = identify_file(Path(selected)) if selected else None

    data = {
        'source': str(source),
        'revision': git('rev-parse', '--verify', 'HEAD').decode().strip(),
        'version_file': ((source / '.version').read_bytes().hex()
                         if (source / '.version').is_file() else None),
        'mode': mode,
        'build_root': str(Path(build_root).resolve()),
        'output_dir': str(Path(output_dir).resolve()),
        'files': {str(p): hashlib.sha256(p.read_bytes()).hexdigest()
                  for p in sorted(set(inputs))},
        'toolchain': fingerprint(cross_prefix, hostcc),
        'auxiliary_tools': auxiliary,
        'environment': env,
    }
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()


if __name__ == '__main__':
    if len(sys.argv) == 10 and sys.argv[1] == '--build-signature':
        try:
            print(build_signature(*sys.argv[2:]))
        except (OSError, ValueError, subprocess.CalledProcessError) as exc:
            # Report the class only; environment values may be sensitive.
            print(f'SeaBIOS cache unavailable: {type(exc).__name__}', file=sys.stderr)
            print('')
    elif len(sys.argv) == 3:
        try:
            print(fingerprint(sys.argv[1], sys.argv[2]))
        except (OSError, ValueError, subprocess.CalledProcessError) as exc:
            sys.exit(f'SeaBIOS toolchain validation failed: {exc}')
    else:
        sys.exit('usage: seabios-toolchain-id.py CROSS_PREFIX HOSTCC')
