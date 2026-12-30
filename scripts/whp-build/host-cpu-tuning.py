#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import argparse
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from typing import List, Optional, Sequence, Tuple

_ALLOWED_PREFIXES = ('-march=', '-mcpu=', '-mtune=')
_ALLOWED_VALUE_CHARS = frozenset(
    'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.,+:/=-'
)
_TARGET_CPU_QUOTED_RE = re.compile(r'"-target-cpu"\s+"([A-Za-z0-9_.+-]+)"')
_TARGET_CPU_PLAIN_RE = re.compile(
    r'(?:^|\s)-target-cpu\s+([A-Za-z0-9_.+-]+)', re.MULTILINE
)


def parse_custom_flags(value: str) -> List[str]:
    try:
        flags = shlex.split(value)
    except ValueError as exc:
        raise ValueError(f'invalid QEMU host CPU tuning: {exc}') from exc
    if not flags:
        raise ValueError('QEMU host CPU tuning cannot be empty')
    for flag in flags:
        if not flag.startswith(_ALLOWED_PREFIXES):
            raise ValueError(
                f'unsupported QEMU host CPU tuning token: {flag}; '
                'only -march=, -mcpu=, and -mtune= are accepted'
            )
        cpu_value = flag.split('=', 1)[1]
        if not cpu_value or any(ch not in _ALLOWED_VALUE_CHARS for ch in cpu_value):
            raise ValueError(f'invalid QEMU host CPU tuning value: {cpu_value}')
    return flags


def _command(command: str) -> List[str]:
    try:
        parts = shlex.split(command)
    except ValueError as exc:
        raise ValueError(f'invalid compiler command {command!r}: {exc}') from exc
    if not parts:
        raise ValueError('compiler command cannot be empty')
    executable = shutil.which(parts[0])
    if executable is None and not pathlib.Path(parts[0]).is_file():
        raise ValueError(f'compiler command is unavailable: {command}')
    return parts


def compiler_accepts(command: str, language: str, flags: Sequence[str],
                     target_flags: Sequence[str] = ()) -> bool:
    cmd = _command(command)
    with tempfile.TemporaryDirectory(prefix='whp-host-cpu-') as td:
        source = pathlib.Path(td) / 'probe.c'
        output = pathlib.Path(td) / 'probe.o'
        source.write_text('int main(void) { return 0; }\n', encoding='utf-8')
        result = subprocess.run(
            [*cmd, *target_flags, *flags, '-Werror', '-x', language,
             '-c', str(source), '-o', str(output)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        # Informational options such as Clang's -mtune=help exit successfully
        # without compiling. Require an object, not just a zero exit status.
        return result.returncode == 0 and output.is_file() and output.stat().st_size > 0


# -mcpu replaces the CPU that -arch arm64e implies. A CPU without PAuth
# keeps __arm64e__ and the ptrauth feature macros, accepts an empty main(),
# then stops signing returns and crashes the backend at the first
# authenticated indirect call. Compare real code against the untuned ABI.
_ARM64E_TUNING_PROBE = (
    'int whp_tuning_callee(int);\n'
    'int (*volatile whp_tuning_pointer)(int) = whp_tuning_callee;\n'
    'int whp_tuning_probe(int value)\n'
    '{\n'
    '    return whp_tuning_pointer(value) + whp_tuning_callee(value);\n'
    '}\n'
)
_MNEMONIC_RE = re.compile(r'^\s+([a-z][a-z0-9]*)\b', re.MULTILINE)
_PAUTH_CATEGORIES = (
    ('signed pointers', re.compile(r'pac[a-z0-9]+')),
    ('authenticated calls', re.compile(r'b(?:l)?ra[ab]z?')),
    ('authenticated returns',
     re.compile(r'reta[ab][a-z0-9]*|auti[ab](?:sp|z|1716)')),
)


def _targets_arm64e(target_flags: Sequence[str]) -> bool:
    return any(flag == '-arch' and value == 'arm64e'
               for flag, value in zip(target_flags, target_flags[1:]))


def pointer_auth_categories(command: str, language: str,
                            flags: Sequence[str],
                            target_flags: Sequence[str]) -> Optional[frozenset]:
    """Return the pointer-authentication code kinds a compile emits."""
    cmd = _command(command)
    with tempfile.TemporaryDirectory(prefix='whp-host-cpu-pauth-') as td:
        source = pathlib.Path(td) / 'probe.c'
        output = pathlib.Path(td) / 'probe.s'
        source.write_text(_ARM64E_TUNING_PROBE, encoding='utf-8')
        result = subprocess.run(
            [*cmd, *target_flags, *flags, '-O2', '-x', language,
             '-S', str(source), '-o', str(output)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        if result.returncode != 0 or not output.is_file():
            return None
        mnemonics = set(_MNEMONIC_RE.findall(
            output.read_text(encoding='utf-8', errors='replace')))
    return frozenset(name for name, pattern in _PAUTH_CATEGORIES
                     if any(pattern.fullmatch(m) for m in mnemonics))


def keeps_arm64e_pointer_auth(command: str, language: str,
                              flags: Sequence[str],
                              target_flags: Sequence[str]) -> bool:
    if not _targets_arm64e(target_flags):
        return True
    baseline = pointer_auth_categories(command, language, (), target_flags)
    tuned = pointer_auth_categories(command, language, flags, target_flags)
    if baseline is None or tuned is None:
        print(f'error: {language} compiler cannot build authenticated arm64e '
              f'code with CPU tuning: {" ".join(flags)}', file=sys.stderr)
        return False
    missing = sorted(baseline - tuned)
    if missing:
        print(f'error: CPU tuning {" ".join(flags)} drops arm64e '
              f'{", ".join(missing)} in {language}', file=sys.stderr)
        return False
    return True


def compilers_accept(
    flags: Sequence[str],
    cc: str,
    cxx: str,
    objc: Optional[str] = None,
    target_flags: Sequence[str] = (),
) -> bool:
    for command, language in ((cc, 'c'), (cxx, 'c++'), (objc, 'objective-c')):
        if not command:
            continue
        if not compiler_accepts(command, language, flags, target_flags):
            return False
        if not keeps_arm64e_pointer_auth(command, language, flags,
                                         target_flags):
            return False
    return True


def compiler_native_cpu(command: str, language: str = 'c',
                        target_flags: Sequence[str] = ()) -> Optional[str]:
    """Return Clang's concrete host CPU name without enabling it for codegen."""
    cmd = _command(command)
    result = subprocess.run(
        [
            *cmd,
            *target_flags,
            '-mcpu=native',
            '-###',
            '-x',
            language,
            '-c',
            '-',
            '-o',
            os.devnull,
        ],
        input='int whp_native_cpu_probe(void) { return 0; }\n',
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if result.returncode != 0:
        return None
    output = f'{result.stderr}\n{result.stdout}'
    match = _TARGET_CPU_QUOTED_RE.search(output)
    if match is None:
        match = _TARGET_CPU_PLAIN_RE.search(output)
    if match is None:
        return None
    return match.group(1)


def native_candidates(host_arch: str) -> Tuple[Tuple[str, ...], ...]:
    arch = host_arch.lower()
    if arch in ('arm64', 'arm64e', 'aarch64'):
        # Keep native ARM64 and ARM64e builds on their selected ISA baseline.  -mcpu=native
        # enables host ISA extensions, while -mtune only changes scheduling and
        # cost modelling.  A concrete tune CPU is substituted earlier when the
        # active Clang exposes one through -mcpu=native -###.
        return (('-mtune=native',),)
    if arch in ('x86_64', 'amd64'):
        return (
            ('-march=native', '-mtune=native'),
            ('-march=native',),
            ('-mtune=native',),
        )
    return (
        ('-mcpu=native',),
        ('-march=native', '-mtune=native'),
        ('-march=native',),
        ('-mtune=native',),
    )


def resolve_cpu_tuning(
    value: str,
    host_arch: str,
    cc: str,
    cxx: str,
    objc: Optional[str] = None,
    target_flags: Sequence[str] = (),
) -> List[str]:
    requested = value.strip()
    if requested == 'portable':
        return []
    if requested == 'native':
        arch = host_arch.lower()
        if arch in ('arm64', 'arm64e', 'aarch64'):
            native_cpu = compiler_native_cpu(cc, target_flags=target_flags)
            if native_cpu:
                concrete_tune = (f'-mtune={native_cpu}',)
                if compilers_accept(concrete_tune, cc, cxx, objc, target_flags):
                    return list(concrete_tune)
        for candidate in native_candidates(host_arch):
            if compilers_accept(candidate, cc, cxx, objc, target_flags):
                return list(candidate)
        return []

    flags = parse_custom_flags(requested)
    if not compilers_accept(flags, cc, cxx, objc, target_flags):
        raise ValueError(
            f'active QEMU host compilers reject CPU tuning: {requested}'
        )
    return flags


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--value', required=True)
    parser.add_argument('--host-arch', required=True)
    parser.add_argument('--cc', default='cc')
    parser.add_argument('--cxx', default='c++')
    parser.add_argument('--objc')
    parser.add_argument('--target-flag', action='append', default=[],
                        help='one managed target/SDK flag per occurrence')
    args = parser.parse_args(argv)
    # Never allow arbitrary compiler overrides through the managed target-flag
    # channel. Each macOS build has one selected arch, SDK and deployment target.
    target = args.target_flag
    if target and not (
        len(target) == 5
        and target[0] == '-arch'
        and target[1] in ('arm64', 'arm64e', 'x86_64')
        and target[2] == '-isysroot'
        and bool(target[3])
        and re.fullmatch(r'-mmacosx-version-min=[0-9]+(?:\.[0-9]+){0,2}',
                         target[4])
    ):
        parser.error('invalid managed Darwin target flags')
    try:
        flags = resolve_cpu_tuning(
            args.value, args.host_arch, args.cc, args.cxx, args.objc,
            args.target_flag
        )
    except (OSError, ValueError) as exc:
        print(f'error: {exc}', file=sys.stderr)
        return 2
    print(' '.join(flags))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
