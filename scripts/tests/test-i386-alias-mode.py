#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the POSIX i386 alias enforces guest Long Mode policy."""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import tempfile


def check_source():
    root = Path(__file__).resolve().parents[2]
    vl = (root / 'system/vl.c').read_text()
    cpu = (root / 'target/i386/cpu.c').read_text()
    migration = (root / 'target/i386/machine.c').read_text()
    assert 'qemu_system_i386_alias =' in vl
    assert vl.index('qemu_system_i386_alias =') < vl.index('qemu_init_subsystems();')
    assert 'if (!cpu_option && qemu_system_i386_alias)' in vl
    start = cpu.index('void x86_cpu_expand_features(')
    body = cpu[start:cpu.index('\n}', start)]
    assert body.index('for (l = minus_features;') < body.index(
        'if (qemu_system_i386_alias)')
    mask = 'env->features[FEAT_8000_0001_EDX] &= ~CPUID_EXT2_LM;'
    assert body.index('if (qemu_system_i386_alias)') < body.index(mask)
    assert body.index('xcc->max_features') < body.index(mask)
    assert body.index(mask) < body.index('bool lm =')
    assert body.index(mask) < body.index('ARRAY_SIZE(feature_dependencies)')
    assert 'qemu_system_i386_alias' in migration[migration.index(
        'static int cpu_post_load('):]
    print('Alias policy precedes CPU identity and feature dependencies')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', type=Path)
    args = parser.parse_args()
    check_source()
    spec = importlib.util.spec_from_file_location(
        'long_mode_probe', Path(__file__).with_name('test-x86-long-mode-msrs.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    with tempfile.TemporaryDirectory(prefix='i386-alias-mode-') as tmp:
        root = Path(tmp)
        asm, obj = root / 'probe.S', root / 'probe.o'
        asm.write_text(module.ROM)
        roms = {}
        for lm in (0, 1):
            rom = root / f'lm{lm}.bin'
            subprocess.run(['as', '--32', '--fatal-warnings', '--defsym',
                            f'EXPECT_LM={lm}', str(asm), '-o', str(obj)],
                           check=True)
            subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0', '--oformat',
                            'binary', '-e', 'start', str(obj), '-o', str(rom)],
                           check=True)
            assert rom.stat().st_size == 65536
            roms[lm] = rom

        print('Both alias capability ROMs assembled')
        if not args.qemu:
            return
        qemu = args.qemu.resolve()
        alias = root / 'qemu-system-i386'
        alias.symlink_to(qemu)
        cases = [(alias, None, 0), (alias, 'qemu32', 0),
                 (alias, 'qemu64', 0), (alias, 'max', 0),
                 (alias, 'max,+lm', 0), (alias, 'qemu64,lm=on', 0),
                 (alias, 'qemu64,lm=on,x-force-features=on', 0),
                 (qemu, None, 1), (qemu, 'max', 1)]
        for binary, cpu, lm in cases:
            command = [
                str(binary), '-machine', 'pc', '-accel', 'tcg,thread=single',
                '-nodefaults', '-display', 'none', '-monitor', 'none',
                '-serial', 'none', '-no-reboot', '-bios', str(roms[lm]),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=4',
            ]
            if cpu:
                command.extend(['-cpu', cpu])
            result = subprocess.run(command, timeout=15, capture_output=True,
                                    text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{binary.name} {cpu}: exit='
                                   f'{result.returncode}\n{result.stderr}')
            print(f'{binary.name} {cpu or "(default)"}: LM={lm} passed')


if __name__ == '__main__':
    main()
