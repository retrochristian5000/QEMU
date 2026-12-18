#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import importlib.util
import os
import pathlib
import platform
import subprocess
import sys
import tempfile
import unittest
from contextlib import contextmanager
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
PORTABLE_BUILD_TOOL = ROOT / 'scripts' / 'whp-build' / 'portable-build.py'
MACOS_HYGIENE = ROOT / 'scripts' / 'macos-build-hygiene.bash'


def load_portable_build():
    spec = importlib.util.spec_from_file_location('whp_portable_build', PORTABLE_BUILD_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


@contextmanager
def temporary_environment(updates):
    old = os.environ.copy()
    try:
        os.environ.clear()
        os.environ.update(old)
        os.environ.update(updates)
        yield
    finally:
        os.environ.clear()
        os.environ.update(old)


def configured_targets(configure_args):
    for arg in configure_args:
        if arg.startswith('--target-list='):
            value = arg.split('=', 1)[1]
            return {target for target in value.split(',') if target}
    return set()


def configured_target_value(configure_args):
    for arg in configure_args:
        if arg.startswith('--target-list='):
            return arg.split('=', 1)[1]
    return ''


class WhpIncrementalTests(unittest.TestCase):
    def test_makefile_bridge_preserves_previous_includes_on_failure(self):
        source = (ROOT / 'Makefile').read_text(encoding='utf-8')
        rules = []
        for name in ('Makefile.ninja', 'Makefile.mtest'):
            start = source.index(f'{name}: build.ninja')
            rules.append(source[start:source.index(f'-include {name}', start)])
        with tempfile.TemporaryDirectory() as td:
            build = pathlib.Path(td)
            (build / 'Makefile').write_text(
                'SHELL = bash -o pipefail\nquiet-@ = @\n'
                'NINJA = sh ./ninja\nMESON = sh ./meson\n'
                'PYTHON = python3\n' + '\n'.join(rules))
            (build / 'scripts').mkdir()
            (build / 'scripts/mtest2make.py').write_text(
                'import sys\nprint(sys.stdin.read())\n')
            (build / 'build.ninja').touch()
            (build / 'ninja').write_text(
                'case "$2" in\n'
                'targets) echo partial; exit 7;;\n'
                'query) printf "build.ninja:\\n  input:\\n'
                '    meson.build\\n  outputs:\\n";;\nesac\n')
            (build / 'meson').write_text('echo partial; exit 7\n')
            for name in ('Makefile.ninja', 'Makefile.mtest'):
                path = build / name
                path.write_text('previous valid include\n')
                result = subprocess.run(['make', '-B', name], cwd=td,
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertEqual(path.read_text(), 'previous valid include\n')
            (build / 'ninja').write_text(
                (build / 'ninja').read_text().replace(
                    'echo partial; exit 7', 'echo "all: phony"'))
            (build / 'meson').write_text('echo complete\n')
            subprocess.run(['make', '-B', 'Makefile.ninja', 'Makefile.mtest'],
                           cwd=td, check=True, capture_output=True)
            self.assertIn('all', (build / 'Makefile.ninja').read_text())
            self.assertIn('complete', (build / 'Makefile.mtest').read_text())

    def test_optionrom_rebuilds_for_linker_and_checksum_scripts(self):
        source = (ROOT / 'pc-bios/optionrom/Makefile').read_text(encoding='utf-8')
        with tempfile.TemporaryDirectory() as td:
            build = pathlib.Path(td)
            rom = build / 'pc-bios/optionrom'
            rom.mkdir(parents=True)
            (build / 'scripts').mkdir()
            (rom / 'Makefile').write_text(source)
            (rom / 'config.mak').write_text(
                f'TOPSRC_DIR = {build}\n'
                'CC = fake-cc\nOBJCOPY = fake-objcopy\nPYTHON = python3\n')
            (rom / 'config-cc.mak').touch()
            (build / 'scripts/signrom.py').touch()
            for name in ('pvh.o', 'pvh_main.o', 'flat.lds',
                         'pvh.img', 'pvh.raw', 'pvh.bin'):
                (rom / name).touch()
            result = subprocess.check_output(
                ['make', '-n', 'V=1', '-W', str(rom / 'flat.lds'), 'pvh.bin'],
                cwd=rom, text=True)
            link = next(line for line in result.splitlines()
                        if 'fake-cc' in line and '-o pvh.img' in line)
            self.assertIn('pvh.o', link)
            self.assertIn('pvh_main.o', link)
            self.assertEqual(link.count('flat.lds'), 1)
            self.assertIn('signrom.py pvh.raw pvh.bin', result)
            result = subprocess.check_output(
                ['make', '-n', 'V=1', '-W', str(build / 'scripts/signrom.py'),
                 'pvh.bin'], cwd=rom, text=True)
            self.assertIn('signrom.py pvh.raw pvh.bin', result)
            self.assertNotIn('fake-cc', result)

    def test_configure_cppflags_reach_probes_and_meson_compile_args(self):
        source = (ROOT / 'configure').read_text(encoding='utf-8')
        start = source.index('compile_object() {')
        end = source.index('\n}\n', source.index('compile_prog() {', start)) + 3
        probes = source[start:end]
        start = source.index('  meson_quote() {')
        quote = source[start:source.index('\n  }\n', start) + 5]
        lines = [line for line in source.splitlines()
                 if any(f'{key} = [$(meson_quote' in line for key in
                        ('c_args', 'cpp_args', 'objc_args',
                         'c_link_args', 'cpp_link_args', 'objc_link_args'))]
        self.assertEqual(len(lines), 6)
        with tempfile.TemporaryDirectory() as td:
            script = '\n'.join([
                probes, quote,
                'do_cc() { printf "%s\\n" "$*"; }',
                'CFLAGS=-DC_ONLY CXXFLAGS=-DCXX_ONLY OBJCFLAGS=-DOBJC_ONLY',
                'CPPFLAGS=-DCOMMON LDFLAGS=-Wl,--as-needed',
                'EXTRA_CFLAGS=-DEXTRA_C EXTRA_CXXFLAGS=-DEXTRA_CXX',
                'EXTRA_OBJCFLAGS=-DEXTRA_OBJC EXTRA_LDFLAGS=',
                'TMPO=probe.o TMPC=probe.c TMPE=probe objcc=clang',
                'compile_object -DPROBE',
                'compile_prog -DPROBE -lm',
                'cross=machine.txt',
                *lines, 'cat "$cross"',
            ])
            result = subprocess.run(['sh', '-c', script], cwd=td,
                                    check=True, text=True, capture_output=True)
        output = result.stdout.splitlines()
        self.assertIn('-DC_ONLY -DCOMMON -DEXTRA_C -DPROBE', output[0])
        self.assertIn('-DC_ONLY -DCOMMON -DEXTRA_C -DPROBE', output[1])
        self.assertIn('-Wl,--as-needed', output[1])
        for line, lang in zip(output[2:5], ('C', 'CXX', 'OBJC')):
            self.assertIn(f"'-D{lang}_ONLY','-DCOMMON','-DEXTRA_{lang}'", line)
        for line in output[5:]:
            self.assertNotIn('-DCOMMON', line)
            self.assertIn('-Wl,--as-needed', line)

    def test_config_status_preserves_exact_environment(self):
        source = (ROOT / 'configure').read_text(encoding='utf-8')
        start = source.index('preserve_env() {')
        end = source.index('\n}\n', start) + 3
        names = ('CPPFLAGS', 'PKG_CONFIG_LIBDIR', 'PKG_CONFIG_SYSROOT_DIR',
                 'OBJC', 'CCAS', 'READELF')
        for name in names:
            self.assertIn(f'\npreserve_env {name}\n', source)
        env = os.environ.copy()
        env.update(CPPFLAGS="-DNAME=O'Reilly; $(touch sentinel)\n",
                   PKG_CONFIG_LIBDIR='', PKG_CONFIG_SYSROOT_DIR='/sdk root')
        env.pop('OBJC', None)
        with tempfile.TemporaryDirectory() as td:
            with (pathlib.Path(td) / 'config.status').open('w') as status:
                subprocess.run(['sh', '-c', source[start:end] + '\n' +
                                '\n'.join(f'preserve_env {name}' for name in names)],
                               env=env, cwd=td, stdout=status, check=True)
            inherited = dict(env, CPPFLAGS='wrong', OBJC='wrong',
                             PKG_CONFIG_LIBDIR='/foreign',
                             PKG_CONFIG_SYSROOT_DIR='/foreign-sdk')
            result = subprocess.check_output(
                ['sh', '-c', '. ./config.status; '
                 'printf "%s\\0%s\\0%s\\0%s\\0%s\\0" "$CPPFLAGS" '
                 '"${PKG_CONFIG_LIBDIR+x}" "$PKG_CONFIG_LIBDIR" '
                 '"$PKG_CONFIG_SYSROOT_DIR" "${OBJC+x}"'],
                env=inherited, cwd=td)
            self.assertEqual(result.split(b'\0'), [
                env['CPPFLAGS'].encode(), b'x', b'', b'/sdk root', b'', b''])
            self.assertFalse((pathlib.Path(td) / 'sentinel').exists())

    def test_config_status_replaces_only_after_successful_chmod(self):
        source = (ROOT / 'configure').read_text(encoding='utf-8')
        helpers = source[source.index('quote_sh() {'):source.index(
            '\n}\n', source.index('error_exit() {')) + 3]
        start = source.index('# Stage config.status')
        body = source[start:source.index('rm -r "$TMPDIR1"', start)]
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            status = root / 'config.status'
            status.write_text('previous working script\n')
            status.chmod(0o444)
            fake_bin = root / 'bin'
            fake_bin.mkdir()
            chmod = fake_bin / 'chmod'
            chmod.write_text('#!/bin/sh\nexit 1\n')
            chmod.chmod(0o700)

            def publish(env):
                return subprocess.run(
                    ['/bin/sh', '-c', helpers + '\n' + body], env=env, cwd=td,
                    text=True, capture_output=True, timeout=10,
                )

            env = os.environ.copy()
            with status.open() as old:
                failure = publish(dict(env, PATH=str(fake_bin) + os.pathsep + os.defpath))
                self.assertNotEqual(failure.returncode, 0)
                self.assertIn('Could not publish config.status', failure.stderr)
                self.assertEqual(status.read_text(), 'previous working script\n')
                self.assertEqual(status.stat().st_mode & 0o777, 0o444)
                success = publish(env)
                self.assertEqual(success.returncode, 0, success.stderr)
                self.assertEqual(old.read(), 'previous working script\n')
            self.assertTrue(status.read_text().startswith('#!/bin/sh\n'))
            self.assertTrue(status.stat().st_mode & 0o100)
            self.assertEqual(list(root.glob('config.status.*')), [])

            destination = root / 'unrelated'
            destination.write_text('keep this file\n')
            status.unlink()
            status.symlink_to(destination)
            failure = publish(env)
            self.assertNotEqual(failure.returncode, 0)
            self.assertTrue(status.is_symlink())
            self.assertEqual(destination.read_text(), 'keep this file\n')

    @unittest.skipIf(os.name == 'nt', 'POSIX permits unlinking read-only files')
    def test_functional_cache_cleanup_does_not_chmod_link_targets(self):
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            cache = root / 'download'
            cache.mkdir()
            sentinel = root / 'keep'
            sentinel.write_text('outside the cache\n')
            sentinel.chmod(0o444)
            hardlink = cache / ('a' * 64)
            symlink = cache / ('b' * 64)
            hardlink.hardlink_to(sentinel)
            symlink.symlink_to(sentinel)
            for entry in (hardlink, symlink):
                entry.with_suffix('.stamp').write_text('1\n')
            subprocess.run(
                [sys.executable, str(ROOT / 'scripts/clean_functional_cache.py')],
                env=dict(os.environ, QEMU_TEST_CACHE_DIR=td),
                check=True, capture_output=True, text=True, timeout=10,
            )
            self.assertFalse(hardlink.exists())
            self.assertFalse(symlink.is_symlink())
            self.assertEqual(sentinel.read_text(), 'outside the cache\n')
            self.assertEqual(sentinel.stat().st_mode & 0o777, 0o444)

    def test_unchanged_portable_records_keep_mtime(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build = pathlib.Path(td)
            prefix = build / 'install'
            args = ['--target-list=i386-softmmu']
            mod.write_build_tree_owner(build)
            mod.write_portable_config(build, prefix, args)
            records = [build / '.whp-build-owner', build / '.whp-config']
            for record in records:
                os.utime(record, ns=(1_000_000_000, 1_000_000_000))
            mod.write_build_tree_owner(build)
            mod.write_portable_config(build, prefix, args)
            for record in records:
                self.assertEqual(record.stat().st_mtime_ns, 1_000_000_000)
            mod.write_portable_config(build, prefix, ['--target-list=ppc-softmmu'])
            self.assertIn('QEMU_TARGET_LIST=ppc-softmmu',
                          records[1].read_text(encoding='utf-8'))
            self.assertNotEqual(records[1].stat().st_mtime_ns, 1_000_000_000)

    def test_unchanged_openbios_config_keeps_mtime(self):
        script = ROOT / 'scripts/whp-build/configure-openbios.bash'
        with tempfile.TemporaryDirectory() as td:
            with temporary_environment({'BUILD_DIR': td, 'JOBS': '1'}):
                subprocess.run(['bash', str(script)], check=True)
                record = pathlib.Path(td) / '.whp-openbios-meson.env'
                os.utime(record, ns=(1_000_000_000, 1_000_000_000))
                subprocess.run(['bash', str(script)], check=True)
                self.assertEqual(record.stat().st_mtime_ns, 1_000_000_000)
                os.environ['JOBS'] = '2'
                subprocess.run(['bash', str(script)], check=True)
                self.assertIn('JOBS=2', record.read_text(encoding='utf-8'))
                self.assertNotEqual(record.stat().st_mtime_ns, 1_000_000_000)

    def test_ct1741_cache_reuses_valid_rom_and_invalidates_changes(self):
        script = ROOT / 'scripts/meson-build-seabios.bash'
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            seabios = root / 'seabios'
            dsp = seabios / 'firmware/ct1741'
            dsp.mkdir(parents=True)
            (seabios / 'Makefile').touch()
            for name in ('Makefile', 'main.c', 'command.c', 'command.h'):
                (dsp / name).write_text(name, encoding='utf-8')
            calls = root / 'calls'
            fake_make = root / 'make'
            fake_make.write_text(
                '#!/bin/sh\n'
                'for arg; do case "$arg" in BUILD_DIR=*) work=${arg#*=};; esac; done\n'
                'printf "build\\n" >> "$WHP_TEST_CALLS"\n'
                'dd if=/dev/zero of="$work/ct1741.bin" bs=8192 count=1 2>/dev/null\n',
                encoding='utf-8',
            )
            fake_make.chmod(0o755)
            compiler = root / 'sdcc'
            compiler.write_text('compiler identity', encoding='utf-8')
            compiler.chmod(0o755)
            config = root / 'seabios.env'
            config.write_text(
                f'SEABIOS_DIR="{seabios}"\n'
                f'SEABIOS_BUILD_ROOT="{root}"\n'
                'SEABIOS_CROSS_COMPILE=fake-\n'
                f'MAKE_CMD="{fake_make}"\n',
                encoding='utf-8',
            )
            output = root / 'seabios-ct1741.bin'
            cmd = ['bash', str(script), str(config), '--ct1741',
                   str(compiler), str(compiler), str(output)]
            with temporary_environment({
                'WHP_TEST_CALLS': str(calls), 'WHP_CT1741_FORCE_REBUILD': '0',
            }):
                subprocess.run(cmd, check=True)
                self.assertEqual(output.stat().st_size, 8192)
                os.utime(output, ns=(1_000_000_000, 1_000_000_000))
                subprocess.run(cmd, check=True)
                self.assertEqual(calls.read_text().splitlines(), ['build'])
                self.assertEqual(output.stat().st_mtime_ns, 1_000_000_000)
                (dsp / 'command.h').write_text('changed', encoding='utf-8')
                subprocess.run(cmd, check=True)
                self.assertEqual(len(calls.read_text().splitlines()), 2)
                output.write_bytes(b'corrupt')
                subprocess.run(cmd, check=True)
                self.assertEqual(len(calls.read_text().splitlines()), 3)
                compiler.write_text('new compiler', encoding='utf-8')
                subprocess.run(cmd, check=True)
                self.assertEqual(len(calls.read_text().splitlines()), 4)
                os.environ['WHP_CT1741_FORCE_REBUILD'] = '1'
                subprocess.run(cmd, check=True)
                self.assertEqual(len(calls.read_text().splitlines()), 5)

    def test_public_host_snapshot_prevents_portable_abi_drift(self):
        mod = load_portable_build()
        # Python's own platform report can differ under alternate launchers.
        # The public build's host readings must still select the same ABI.
        with temporary_environment({
            'WHP_HOST_KERNEL': 'Darwin',
            'WHP_HOST_ARCH': 'arm64',
        }):
            with mock.patch.object(mod.platform, 'system', return_value='Linux'), \
                    mock.patch.object(mod.platform, 'machine', return_value='x86_64'):
                self.assertEqual(mod.host_build_tag(), 'arm64-apple-darwin')
                self.assertTrue(mod.host_is_macos())
                self.assertTrue(mod.dynamic_modules_enabled({'QEMU_HOST_MODULES': 'auto'}))
                self.assertEqual(mod.canonical_host_os('Linux'), 'linux')
                self.assertEqual(mod.canonical_host_arch('amd64'), 'x86_64')

        with temporary_environment({
            'WHP_HOST_KERNEL': 'MSYS_NT-10.0',
            'WHP_HOST_ARCH': 'AMD64',
            'MSYSTEM': '',
        }):
            with mock.patch.object(mod.platform, 'system', return_value='Darwin'):
                self.assertEqual(mod.host_build_tag(), 'x86_64-windows-msys')
                self.assertFalse(mod.host_is_macos())

    def test_windows_build_environments_have_distinct_owner_tags(self):
        mod = load_portable_build()
        cases = (
            ('Windows', '', 'windows-native'),
            ('CYGWIN_NT-10.0', 'MINGW64', 'windows-cygwin'),
            ('MSYS_NT-10.0', '', 'windows-msys'),
            ('MSYS_NT-10.0', '../../escape', 'windows-msys'),
            ('MINGW32_NT-10.0', '', 'windows-mingw32'),
            ('MINGW64_NT-10.0', 'MINGW64', 'windows-mingw64'),
            ('MINGW64_NT-10.0', 'UCRT64', 'windows-mingw64-ucrt64'),
            ('MINGW64_NT-10.0', 'CLANG64', 'windows-mingw64-clang64'),
        )
        for kernel, environment, tag in cases:
            with self.subTest(kernel=kernel, environment=environment), \
                    temporary_environment({
                        'WHP_HOST_KERNEL': kernel,
                        'WHP_HOST_ARCH': 'AMD64',
                        'MSYSTEM': environment,
                    }), tempfile.TemporaryDirectory() as td:
                build = pathlib.Path(td)
                expected = f'x86_64-{tag}'
                self.assertEqual(mod.canonical_host_os(), 'windows')
                self.assertEqual(mod.host_build_tag(), expected)
                mod.write_build_tree_owner(build)
                mod.write_portable_config(build, build / 'install', [])
                mod.validate_build_tree_owner(build)
                owner = build / '.whp-build-owner'
                config = build / '.whp-config'
                original = owner.read_bytes()
                self.assertIn(f'HOST_TAG={expected}', config.read_text())
                with temporary_environment({'WHP_HOST_KERNEL': 'Linux'}):
                    with self.assertRaisesRegex(RuntimeError, 'host ABI'):
                        mod.validate_build_tree_owner(build)
                self.assertEqual(owner.read_bytes(), original)

                # A generic legacy Windows record cannot prove compatibility.
                for record in (owner, config):
                    record.write_text(
                        record.read_text().replace(expected, 'x86_64-windows'),
                        encoding='utf-8',
                    )
                with self.assertRaisesRegex(RuntimeError, 'host ABI'):
                    mod.validate_build_tree_owner(build)
                self.assertIn('HOST_TAG=x86_64-windows', owner.read_text())

    def test_windows_build_environment_change_preserves_tree(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, temporary_environment({
            'WHP_HOST_KERNEL': 'MINGW64_NT-10.0',
            'WHP_HOST_ARCH': 'AMD64',
            'MSYSTEM': 'MINGW64',
        }):
            build = pathlib.Path(td)
            mod.write_build_tree_owner(build)
            marker = build / '.whp-build-owner'
            original = marker.read_bytes()
            for kernel, environment in (
                ('CYGWIN_NT-10.0', ''),
                ('MSYS_NT-10.0', 'MSYS'),
                ('MINGW64_NT-10.0', 'UCRT64'),
                ('MINGW64_NT-10.0', 'CLANG64'),
            ):
                with self.subTest(kernel=kernel, environment=environment), \
                        temporary_environment({
                            'WHP_HOST_KERNEL': kernel,
                            'MSYSTEM': environment,
                        }):
                    with self.assertRaisesRegex(RuntimeError, 'host ABI'):
                        mod.validate_build_tree_owner(build)
                    self.assertEqual(marker.read_bytes(), original)

    def test_portable_explicit_target_overrides_disabled_saved_output_for_run(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, temporary_environment({
            'BUILD_DIR': td,
            'BUILD_QEMU_IMG': '0',
            'BUILD_QEMU_SYSTEM_I386': '0',
            'BUILD_QEMU_SYSTEM_PPC': '0',
            'BUILD_OPENBIOS': 'n',
            'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
            'WHP_INCREMENTAL_BUILD': '1',
        }):
            _, _, configure_args, _, _ = mod.build_plan(['qemu-system-ppc'])
        self.assertEqual(configured_targets(configure_args), {'ppc-softmmu'})

    def test_portable_explicit_qemu_img_enables_tools_for_run(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, temporary_environment({
            'BUILD_DIR': td,
            'BUILD_QEMU_IMG': '0',
            'BUILD_QEMU_SYSTEM_I386': '0',
            'BUILD_QEMU_SYSTEM_PPC': '0',
            'BUILD_OPENBIOS': 'n',
            'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
            'WHP_INCREMENTAL_BUILD': '1',
        }):
            _, _, configure_args, _, _ = mod.build_plan(['qemu-img'])
        self.assertIn('--enable-tools', configure_args)
        self.assertNotIn('--disable-tools', configure_args)

    def test_portable_incremental_target_expansion_preserves_previous_targets(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-config').write_text(
                'SCHEMA=1\nQEMU_TARGET_LIST=i386-softmmu\n',
                encoding='utf-8',
            )
            with temporary_environment({
                'BUILD_DIR': td,
                'BUILD_QEMU_IMG': '0',
                'BUILD_QEMU_SYSTEM_I386': '0',
                'BUILD_QEMU_SYSTEM_PPC': '1',
                'BUILD_OPENBIOS': 'n',
                'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
                'WHP_INCREMENTAL_BUILD': '1',
            }):
                _, _, configure_args, _, _ = mod.build_plan(['qemu-system-ppc'])
        self.assertEqual(
            configured_targets(configure_args),
            {'i386-softmmu', 'ppc-softmmu'},
        )

    def test_portable_incremental_target_order_stays_previous_first(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-config').write_text(
                'SCHEMA=2\nQEMU_TARGET_LIST=i386-softmmu,ppc-softmmu\n',
                encoding='utf-8',
            )
            with temporary_environment({
                'BUILD_DIR': td,
                'BUILD_QEMU_IMG': '0',
                'BUILD_QEMU_SYSTEM_I386': '0',
                'BUILD_QEMU_SYSTEM_PPC': '1',
                'BUILD_OPENBIOS': 'n',
                'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
                'WHP_INCREMENTAL_BUILD': '1',
            }):
                _, _, configure_args, _, _ = mod.build_plan(['qemu-system-ppc'])
        self.assertEqual(
            configured_target_value(configure_args),
            'i386-softmmu,ppc-softmmu',
        )

    def test_portable_alias_migrates_legacy_i386_target_without_cleanup(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-config').write_text(
                'SCHEMA=2\nQEMU_TARGET_LIST=i386-softmmu,ppc-softmmu\n',
                encoding='utf-8',
            )
            old = build_dir / 'qemu-system-i386'
            old.write_bytes(b'old i386 executable')
            with temporary_environment({
                'BUILD_DIR': td,
                'BUILD_QEMU_IMG': '0',
                'BUILD_QEMU_SYSTEM_I386': '1',
                'BUILD_QEMU_SYSTEM_PPC': '0',
                'BUILD_OPENBIOS': 'n',
                'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
                'QEMU_X86_FAMILY_LINK': 'y',
                'QEMU_HOST_PGO': 'off',
                'WHP_INCREMENTAL_BUILD': '1',
            }):
                _, _, configure_args, _, _ = mod.build_plan(['qemu-system-i386'])
            self.assertEqual(configured_target_value(configure_args),
                             'x86_64-softmmu,ppc-softmmu')
            self.assertEqual(old.read_bytes(), b'old i386 executable')

    def test_bash_alias_migrates_previous_i386_target_without_cleanup(self):
        source = ROOT / 'scripts' / 'whp-build' / 'configure.bash'
        with tempfile.TemporaryDirectory() as td:
            record = pathlib.Path(td) / '.whp-config'
            record.write_text(
                'QEMU_TARGET_LIST=i386-softmmu,ppc-softmmu\n',
                encoding='utf-8',
            )
            script = (
                'source "$1"; QEMU_X86_FAMILY_LINK=1; '
                'WHP_INCREMENTAL_BUILD=1; QEMU_TARGET_LIST=x86_64-softmmu; '
                'whp_configure_merge_previous_targets "$2"; '
                'printf "%s\\n" "$QEMU_TARGET_LIST"'
            )
            run = subprocess.run(
                ['bash', '-c', script, 'bash', str(source), str(record)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertEqual(run.stdout.strip(),
                             'x86_64-softmmu,ppc-softmmu')


    def test_portable_relative_build_dir_is_source_relative(self):
        mod = load_portable_build()
        with temporary_environment({
            'BUILD_DIR': 'out/relative-build',
            'BUILD_QEMU_IMG': '0',
            'BUILD_QEMU_SYSTEM_I386': '0',
            'BUILD_QEMU_SYSTEM_PPC': '0',
            'BUILD_OPENBIOS': 'n',
            'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
        }):
            build_dir, _, _, _, _ = mod.build_plan(['qemu-img'])
        self.assertEqual(build_dir, ROOT / 'out' / 'relative-build')

    def test_portable_default_build_dir_is_host_scoped_and_runner_neutral(self):
        mod = load_portable_build()
        old_build_dir = os.environ.pop('BUILD_DIR', None)
        try:
            with temporary_environment({
                'BUILD_QEMU_IMG': '0',
                'BUILD_QEMU_SYSTEM_I386': '0',
                'BUILD_QEMU_SYSTEM_PPC': '0',
                'BUILD_OPENBIOS': 'n',
                'BOOTSTRAP_POWERPC_TOOLCHAIN': 'n',
            }):
                os.environ.pop('BUILD_DIR', None)
                build_dir, _, _, _, _ = mod.build_plan(['qemu-img'])
        finally:
            if old_build_dir is not None:
                os.environ['BUILD_DIR'] = old_build_dir
        self.assertEqual(build_dir.name, 'qemu')
        self.assertEqual(build_dir.parent.name, mod.host_build_tag())

    def test_component_layout_host_abi_and_cache_fallback(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            mod.ROOT = pathlib.Path(td) / 'source'
            mod.ROOT.mkdir()
            cache = pathlib.Path(td) / 'cache'
            for kernel, arch, expected in (
                ('Darwin', 'arm64', 'arm64-apple-darwin'),
                ('Darwin', 'arm64e', 'arm64e-apple-darwin'),
                ('Linux', 'aarch64', 'arm64-linux'),
                ('Linux', 'amd64', 'x86_64-linux'),
                ('CYGWIN_NT-10.0', 'x86_64', 'x86_64-windows-cygwin'),
            ):
                with self.subTest(kernel=kernel, arch=arch), temporary_environment({
                    'WHP_HOST_KERNEL': kernel, 'WHP_HOST_ARCH': arch,
                    'XDG_CACHE_HOME': str(cache),
                }):
                    root = mod.ROOT / 'build' / expected
                    self.assertEqual(mod.default_build_dir(), root / 'qemu')
                    self.assertEqual(mod.default_component_dir('llvm'), root / 'llvm')
                    with mock.patch.object(mod, '_source_build_root_writable',
                                           return_value=False):
                        fallback = mod.default_build_dir()
                        self.assertEqual(fallback.parts[-2:], (expected, 'qemu'))
                        self.assertEqual(mod.default_component_dir('llvm').parent,
                                         fallback.parent)
                        self.assertIn(cache, fallback.parents)
            with self.assertRaises(ValueError):
                mod.default_component_dir('../llvm')

    def test_component_layout_preserves_legacy_and_explicit_overrides(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            mod.ROOT = pathlib.Path(td)
            legacy = mod.ROOT / 'build' / ('whp-' + mod.host_build_tag())
            legacy.mkdir(parents=True)
            profile = legacy / 'default.profdata'
            profile.write_bytes(b'preserve-profile')
            self.assertNotEqual(mod.default_build_dir(), legacy)
            self.assertEqual(profile.read_bytes(), b'preserve-profile')
            self.assertFalse(mod.default_build_dir().exists())
            with temporary_environment({'BUILD_DIR': 'out/custom'}):
                self.assertEqual(mod.resolve_build_dir(), mod.ROOT / 'out/custom')
                self.assertEqual(mod.default_component_dir('llvm'),
                                 mod.ROOT / 'build' / mod.host_build_tag() / 'llvm')

    def test_component_layout_bootstrap_only_recovery(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            mod.ROOT = pathlib.Path(td)
            build = mod.default_build_dir()
            (build / 'bootstrap' / 'libtool').mkdir(parents=True)
            self.assertTrue(mod._recover_bootstrap_only_tree(build))
            (build / 'foreign.txt').touch()
            self.assertFalse(mod._recover_bootstrap_only_tree(build))

    def test_macos_hygiene_never_recursively_deletes_build_dir(self):
        content = MACOS_HYGIENE.read_text(encoding='utf-8')
        self.assertNotIn('rm -rf "$BUILD_DIR"', content)

    def test_portable_owner_accepts_transferred_checkout_and_retains_profile(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-build-owner').write_text(
                'SCHEMA=2\nSOURCE_DIR=/old/computer/QEMU\nHOST_TAG='
                + mod.host_build_tag() + '\n',
                encoding='utf-8',
            )
            profile = build_dir / 'default.profdata'
            profile.write_bytes(b'old-profile')
            mod.validate_build_tree_owner(build_dir)
            mod.write_build_tree_owner(build_dir)
            self.assertEqual(profile.read_bytes(), b'old-profile')
            owner = (build_dir / '.whp-build-owner').read_text(encoding='utf-8')
            self.assertIn(f'PROJECT_ID={mod.PROJECT_ID}', owner)
            self.assertIn(f'SOURCE_DIR={mod.ROOT}', owner)

    def test_pre_pgo_tree_with_previous_source_is_adopted(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-config').write_text(
                'SCHEMA=1\nSOURCE_DIR=/old/computer/QEMU\n'
                f'HOST_TAG={mod.host_build_tag()}\n'
                'QEMU_TARGET_LIST=ppc-softmmu\n',
                encoding='utf-8',
            )
            data = build_dir / 'default.profdata'
            data.write_bytes(b'pgodata')
            mod.validate_build_tree_owner(build_dir)
            mod.write_build_tree_owner(build_dir)
            self.assertEqual(data.read_bytes(), b'pgodata')

    def test_foreign_project_and_incompatible_host_are_rejected(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            owner = build_dir / '.whp-build-owner'
            owner.write_text(
                'SCHEMA=3\nPROJECT_ID=foreign/QEMU\n'
                f'SOURCE_DIR={mod.ROOT}\nHOST_TAG={mod.host_build_tag()}\n',
                encoding='utf-8',
            )
            with self.assertRaisesRegex(RuntimeError, 'belongs to project'):
                mod.validate_build_tree_owner(build_dir)
            owner.write_text(
                'SCHEMA=2\nSOURCE_DIR=/old/computer/QEMU\n'
                'HOST_TAG=incompatible-host\n',
                encoding='utf-8',
            )
            with self.assertRaisesRegex(RuntimeError, 'host ABI'):
                mod.validate_build_tree_owner(build_dir)

    def test_unknown_host_from_transferred_custom_dir_stays_unowned(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-config').write_text(
                'SCHEMA=1\nSOURCE_DIR=/old/computer/QEMU\n'
                'QEMU_TARGET_LIST=ppc-softmmu\n',
                encoding='utf-8',
            )
            with self.assertRaisesRegex(RuntimeError, 'non-empty unowned'):
                mod.validate_build_tree_owner(build_dir)

    def test_linux_arm64_does_not_relabel_macos_arm64_build(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, \
             mock.patch.object(mod.platform, 'machine', return_value='aarch64'), \
             mock.patch.object(mod.platform, 'system', return_value='Linux'):
            build_dir = pathlib.Path(td)
            owner = build_dir / '.whp-build-owner'
            old = ('SCHEMA=3\nPROJECT_ID=retrochristian5000/QEMU\n'
                   f'SOURCE_DIR={mod.ROOT}\nHOST_TAG=arm64-apple-darwin\n')
            owner.write_text(old, encoding='utf-8')
            (build_dir / 'default.profdata').write_bytes(b'old-macos')
            with self.assertRaisesRegex(
                RuntimeError, r'arm64-apple-darwin, not arm64-linux'
            ):
                mod.validate_build_tree_owner(build_dir)
            self.assertEqual(owner.read_text(encoding='utf-8'), old)
            self.assertEqual(
                (build_dir / 'default.profdata').read_bytes(), b'old-macos'
            )

    def test_incomplete_arm64_tag_preserves_original_tree(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, \
             mock.patch.object(mod.platform, 'machine', return_value='aarch64'), \
             mock.patch.object(mod.platform, 'system', return_value='Linux'):
            build_dir = pathlib.Path(td)
            owner = build_dir / '.whp-build-owner'
            old = ('SCHEMA=3\nPROJECT_ID=retrochristian5000/QEMU\n'
                   f'SOURCE_DIR={mod.ROOT}\nHOST_TAG=arm64-\n')
            owner.write_text(old, encoding='utf-8')
            (build_dir / 'default.profdata').write_bytes(b'preserve')
            with self.assertRaisesRegex(RuntimeError,
                                        r'incomplete host ABI marker'):
                mod.validate_build_tree_owner(build_dir)
            self.assertEqual(owner.read_text(encoding='utf-8'), old)
            self.assertEqual(
                (build_dir / 'default.profdata').read_bytes(), b'preserve'
            )
            self.assertEqual(mod.host_build_tag(), 'arm64-linux')

    def test_legacy_arch_without_os_does_not_claim_linux(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, \
             mock.patch.object(mod.platform, 'machine', return_value='aarch64'), \
             mock.patch.object(mod.platform, 'system', return_value='Linux'):
            build_dir = pathlib.Path(td)
            record = build_dir / '.whp-config'
            record.write_text(
                f'SCHEMA=1\nSOURCE_DIR={mod.ROOT}\nHOST_ARCH=arm64\n'
                'QEMU_TARGET_LIST=ppc-softmmu\n',
                encoding='utf-8',
            )
            self.assertEqual(
                mod._recorded_host_tag(mod._metadata(record), '.whp-config'),
                '',
            )
            with self.assertRaisesRegex(RuntimeError,
                                        r'non-empty unowned BUILD_DIR'):
                mod.validate_build_tree_owner(build_dir)
            self.assertFalse((build_dir / '.whp-build-owner').exists())

    def test_explicit_linux_legacy_record_remains_adoptable(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td, \
             mock.patch.object(mod.platform, 'machine', return_value='aarch64'), \
             mock.patch.object(mod.platform, 'system', return_value='Linux'):
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-config').write_text(
                'SCHEMA=1\nSOURCE_DIR=/moved/QEMU\nHOST_ARCH=aarch64\n'
                'HOST_OS=Linux\nQEMU_TARGET_LIST=ppc-softmmu\n',
                encoding='utf-8',
            )
            profile = build_dir / 'default.profdata'
            profile.write_bytes(b'incremental')
            mod.validate_build_tree_owner(build_dir)
            mod.write_build_tree_owner(build_dir)
            self.assertIn('HOST_TAG=arm64-linux',
                          (build_dir / '.whp-build-owner').read_text())
            self.assertEqual(profile.read_bytes(), b'incremental')

    def test_darwin_host_aliases_preserve_old_arm64_build(self):
        mod = load_portable_build()
        with mock.patch.object(mod.platform, 'machine', return_value='arm64'), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'):
            self.assertEqual(mod.host_build_tag(), 'arm64-apple-darwin')
            self.assertEqual(mod.canonical_host_os('macos'), 'apple-darwin')
            self.assertEqual(
                mod._recorded_host_tag(
                    {'HOST_TAG': 'aarch64-macos'}, '.whp-build-owner'
                ), 'arm64-apple-darwin'
            )

    def test_bash_host_tag_refuses_missing_os(self):
        source = ROOT / 'scripts/whp-build/configure.bash'
        script = (
            'source "$1"; HOST_ARCH=arm64; unset HOST_OS; '
            'whp_configure_host_tag'
        )
        run = subprocess.run(
            ['bash', '-c', script, 'bash', str(source)],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(run.returncode, 0)
        self.assertIn('without HOST_ARCH and HOST_OS', run.stderr)
        self.assertEqual(run.stdout, '')

    def test_public_claim_command_rehomes_owner_without_deleting_profiles(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            build_dir = pathlib.Path(td)
            (build_dir / '.whp-build-owner').write_text(
                'SCHEMA=2\nSOURCE_DIR=/transferred/checkouts/QEMU\n'
                f'HOST_TAG={mod.host_build_tag()}\n',
                encoding='utf-8',
            )
            data = build_dir / 'default.profdata'
            data.write_bytes(b'preserve-profile')
            env = os.environ.copy()
            env['BUILD_DIR'] = str(build_dir)
            result = subprocess.run(
                [os.environ.get('PYTHON', 'python3'),
                 str(PORTABLE_BUILD_TOOL), '--claim-build-dir'],
                env=env, text=True, capture_output=True, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(data.read_bytes(), b'preserve-profile')
            owner = (build_dir / '.whp-build-owner').read_text(encoding='utf-8')
            self.assertIn(f'PROJECT_ID={mod.PROJECT_ID}', owner)
            self.assertIn(f'SOURCE_DIR={mod.ROOT}', owner)

    def test_bash_configure_delegates_owner_migration_to_portable_helper(self):
        source = (ROOT / 'scripts/whp-build/configure.bash').read_text(encoding='utf-8')
        self.assertIn('"$SOURCE_DIR/scripts/whp-build/portable-build.py"', source)
        self.assertIn('--claim-build-dir', source)

    def test_entry_claims_build_directory_before_compiled_dependencies(self):
        launcher = (ROOT / 'build.sh').read_text(encoding='utf-8')
        claim = launcher.index('--claim-build-dir')
        libraries = launcher.index('. "$SOURCE_DIR/scripts/whp-build/host-libraries.sh"')
        native_llvm = launcher.index('if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then')
        self.assertLess(claim, libraries)
        self.assertLess(claim, native_llvm)
        self.assertIn('WHP_PORTABLE_PROBE_ONLY:-0', launcher)

    def test_claim_bootstrap_only_directory_preserves_pgo_data(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            mod.ROOT = pathlib.Path(td) / 'source'
            build_dir = mod.ROOT / 'build' / ('whp-' + mod.host_build_tag())
            (build_dir / 'bootstrap' / 'libtool').mkdir(parents=True)
            (build_dir / 'deps' / 'libisofs').mkdir(parents=True)
            (build_dir / 'pgo-raw').mkdir()
            raw = build_dir / 'pgo-raw' / 'profile.profraw'
            raw.write_bytes(b'profile-data')
            mod.validate_build_tree_owner(build_dir)
            mod.write_build_tree_owner(build_dir)
            self.assertEqual(raw.read_bytes(), b'profile-data')
            self.assertIn(
                f'SOURCE_DIR={mod.ROOT}',
                (build_dir / '.whp-build-owner').read_text(encoding='utf-8')
            )
            mod.validate_build_tree_owner(build_dir)

    def test_bootstrap_adoption_rejects_unrelated_and_wrong_arch(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            mod.ROOT = pathlib.Path(td) / 'source'
            build_dir = mod.ROOT / 'build' / ('whp-' + mod.host_build_tag())
            build_dir.mkdir(parents=True)
            (build_dir / 'not-qemu.txt').write_text('do not modify', encoding='utf-8')
            with self.assertRaisesRegex(RuntimeError, 'non-empty unowned BUILD_DIR'):
                mod.validate_build_tree_owner(build_dir)
            self.assertFalse((build_dir / '.whp-build-owner').exists())
            (build_dir / 'not-qemu.txt').unlink()
            (build_dir / 'bootstrap' / 'libtool').mkdir(parents=True)
            other = mod.ROOT / 'build' / 'whp-other-abi'
            other.mkdir()
            (other / 'bootstrap' / 'libtool').mkdir(parents=True)
            with self.assertRaisesRegex(RuntimeError, 'non-empty unowned BUILD_DIR'):
                mod.validate_build_tree_owner(other)

    def test_legacy_macos_identity_can_be_adopted_without_clean(self):
        mod = load_portable_build()
        with tempfile.TemporaryDirectory() as td:
            mod.ROOT = pathlib.Path(td) / 'source'
            build_dir = pathlib.Path(td) / 'existing'
            build_dir.mkdir()
            identity = build_dir / '.whp-macos-build-identity'
            identity.write_text(
                f'SOURCE_DIR={mod.ROOT}\nHOST_TAG={mod.host_build_tag()}\n',
                encoding='utf-8',
            )
            (build_dir / 'default.profdata').write_bytes(b'indexed')
            mod.validate_build_tree_owner(build_dir)
            mod.write_build_tree_owner(build_dir)
            self.assertEqual((build_dir / 'default.profdata').read_bytes(), b'indexed')

    def test_qemu_configure_reconfigures_existing_meson_without_wiping(self):
        script = (ROOT / 'configure').read_text(encoding='utf-8')
        self.assertIn('if test -f meson-private/coredata.dat; then', script)
        self.assertIn('meson_reconfigure=--reconfigure', script)
        self.assertIn('eval run_meson $meson_reconfigure $meson_options', script)
        self.assertNotIn('rm -rf meson-private meson-info meson-logs', script)

    def test_meson_cache_refresh_policy(self):
        source = (ROOT / 'configure').read_text(encoding='utf-8')
        start = source.index('  meson_reconfigure=\n')
        end = source.index('\n  # Meson retains built-in options', start)
        policy = source[start:end]
        start = source.index('    # Meson otherwise retains dependency objects')
        end = source.index('\n  # Record selection intent', start)
        provider_policy = source[start:end].rsplit('\n  fi', 1)[0]
        script = (policy + '\nif test "$2" = yes; then\n' +
                  provider_policy + '\nfi\nprintf "%s\\n" "$meson_reconfigure"\n')
        with tempfile.TemporaryDirectory() as td:
            build = pathlib.Path(td)
            private = build / 'meson-private'
            private.mkdir()
            sentinel = private / 'coredata.dat'
            for configured in (False, True):
                if configured:
                    sentinel.write_bytes(b'configured')
                for host in ('darwin', 'linux', 'windows'):
                    for managed in ('yes', 'no'):
                        with self.subTest(configured=configured, host=host,
                                          managed=managed):
                            result = subprocess.check_output(
                                ['sh', '-c', 'host_os=$1\n' + script,
                                 'cache-policy', host, managed], cwd=td,
                                text=True).strip()
                            expected = ''
                            if configured:
                                expected = '--reconfigure'
                                if host == 'darwin' or managed == 'yes':
                                    expected += ' --clearcache'
                            self.assertEqual(result, expected)
                if configured:
                    self.assertEqual(sentinel.read_bytes(), b'configured')

    def test_bash_explicit_target_expands_configured_target_list(self):
        script = r'''
set -euo pipefail
SOURCE_DIR="$1"
BUILD_DIR="$2"
HOME="$3"
source "$SOURCE_DIR/scripts/whp-build/common.bash"
source "$SOURCE_DIR/scripts/whp-build/prepare-build.bash"
BUILD_QEMU_IMG=0
BUILD_QEMU_SYSTEM_I386=0
BUILD_QEMU_SYSTEM_PPC=0
BUILD_OPENBIOS=0
BOOTSTRAP_POWERPC_TOOLCHAIN=0
WHP_INCREMENTAL_BUILD=1
PREFIX="$BUILD_DIR/install"
whp_prepare_build qemu-system-ppc
printf '%s\n' "$QEMU_TARGET_LIST"
'''
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            build_dir = root / 'build'
            home = root / 'home'
            build_dir.mkdir()
            home.mkdir()
            result = subprocess.run(
                ['bash', '-c', script, 'bash', str(ROOT), str(build_dir), str(home)],
                text=True,
                capture_output=True,
                check=True,
            )
        self.assertEqual(
            {target for target in result.stdout.strip().split(',') if target},
            {'ppc-softmmu'},
        )

    def test_bash_explicit_qemu_img_enables_tools_for_run(self):
        script = r'''
set -euo pipefail
SOURCE_DIR="$1"
BUILD_DIR="$2"
HOME="$3"
source "$SOURCE_DIR/scripts/whp-build/common.bash"
source "$SOURCE_DIR/scripts/whp-build/prepare-build.bash"
BUILD_QEMU_IMG=0
BUILD_QEMU_SYSTEM_I386=0
BUILD_QEMU_SYSTEM_PPC=0
BUILD_OPENBIOS=0
BOOTSTRAP_POWERPC_TOOLCHAIN=0
WHP_INCREMENTAL_BUILD=1
PREFIX="$BUILD_DIR/install"
whp_prepare_build qemu-img
printf '%s\n' "$BUILD_QEMU_IMG"
'''
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            build_dir = root / 'build'
            home = root / 'home'
            build_dir.mkdir()
            home.mkdir()
            result = subprocess.run(
                ['bash', '-c', script, 'bash', str(ROOT), str(build_dir), str(home)],
                text=True,
                capture_output=True,
                check=True,
            )
        self.assertEqual(result.stdout.strip(), '1')

    def test_bash_reconfigures_after_partial_glib_cache_cleanup(self):
        script = r'''
set -eo pipefail
source "$1"
export SOURCE_DIR="$2" BUILD_DIR="$3" HOST_OS="$4"
export BOOTSTRAP_GLIB=1 WHP_BOOTSTRAP_RUNTIME_PREFIX=0 WHP_MESON_PROVIDER=system
export PYTHON=true GIT=true PKG_CONFIG=true HOST_ARCH=arm64
export WHP_INCREMENTAL_BUILD=1
QEMU_TARGET_LIST=
configure_args=()
# Validate the real incremental decision, not the unrelated owner metadata,
# toolchain probes or the underlying compile/install.
whp_configure_validate_build_tree_owner() { :; }
whp_configure_build
whp_configure_build
test "$(wc -l < "$BUILD_DIR/configure.calls")" -eq 1
for file in "${@:5}"; do
    mv "$file" "$file.saved"
    before=$(wc -l < "$BUILD_DIR/configure.calls")
    whp_configure_build
    test "$(wc -l < "$BUILD_DIR/configure.calls")" -eq "$((before + 1))" ||
        { printf 'Skipped configure after removing %s\n' "$file" >&2; exit 1; }
    mv "$file.saved" "$file"
done
'''
        for host, extension in (('Linux', 'so'), ('Darwin', 'dylib')):
            with self.subTest(host=host), tempfile.TemporaryDirectory() as td:
                root = pathlib.Path(td)
                source = root / 'source'
                build = root / 'build'
                prefix = build / 'deps' / 'glib' / 'key with spaces'
                source.mkdir()
                configure = source / 'configure'
                configure.write_text(
                    '#!/bin/sh\necho configure >> configure.calls\ntouch build.ninja\n')
                configure.chmod(0o755)
                artifacts = [
                    '.whp-glib-bootstrap',
                    *[f'lib/pkgconfig/{name}.pc' for name in (
                        'glib-2.0', 'gobject-2.0', 'gio-2.0', 'gio-unix-2.0',
                        'gmodule-2.0', 'gmodule-export-2.0', 'gmodule-no-export-2.0')],
                    *[f'lib/lib{name}-2.0.{extension}' for name in (
                        'glib', 'gobject', 'gio', 'gmodule')],
                    'include/glib-2.0/glib.h', 'include/glib-2.0/glib-object.h',
                    'include/glib-2.0/gio/gio.h', 'include/glib-2.0/gmodule.h',
                    'lib/glib-2.0/include/glibconfig.h',
                ]
                for artifact in artifacts:
                    path = prefix / artifact
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text('installed\n')
                provider = build / '.whp-glib-provider'
                provider.write_text(f'{prefix}\n')
                result = subprocess.run(
                    ['bash', '-c', script, 'bash',
                     str(ROOT / 'scripts/whp-build/configure.bash'),
                     str(source), str(build), host,
                     str(prefix / f'lib/libgio-2.0.{extension}'),
                     str(prefix / 'lib/pkgconfig/gobject-2.0.pc'),
                     str(prefix / 'lib/glib-2.0/include/glibconfig.h'),
                     str(provider)],
                    text=True, capture_output=True, timeout=20,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_bash_incremental_reconfigure_unions_existing_target_set(self):
        script = r'''
set -euo pipefail
SOURCE_DIR="$1"
BUILD_DIR="$2"
mkdir -p "$SOURCE_DIR/configs/devices/ppc-softmmu" "$BUILD_DIR"
printf 'CONFIG_MAC_NEWWORLD=y\nCONFIG_MAC_OLDWORLD=y\n' > \
    "$SOURCE_DIR/configs/devices/ppc-softmmu/default.mak"
cat > "$SOURCE_DIR/configure" <<'EOF'
#!/bin/sh
printf '%s\n' "$@" > configure-args.txt
touch build.ninja
EOF
chmod +x "$SOURCE_DIR/configure"
printf 'SCHEMA=1\nSOURCE_DIR=%s\nQEMU_TARGET_LIST=i386-softmmu\n' \
    "$SOURCE_DIR" > "$BUILD_DIR/.whp-config"
HOST_OS=Linux
PROCESS_ARCH=x86_64
PHYSICAL_ARCH=x86_64
HOST_ARCH=x86_64
ROSETTA_TRANSLATED=0
MACOS_ALLOW_ROSETTA=0
MACOS_VERIFY_TOOLCHAIN=0
MACOS_ALLOW_NONCLANG=0
MACOS_ALLOW_COMPILER_CONFIG=0
MACOS_COMPILER_MANIFEST=disabled
MACOS_COMPILER_MANIFEST_SIGNATURE=disabled
MACOS_LTO_MANIFEST=disabled
MACOS_LTO_MANIFEST_SIGNATURE=disabled
CC_FOR_BUILD=cc
CXX_FOR_BUILD=c++
OBJC_FOR_BUILD=cc
STRIP_FOR_BUILD=strip
PKG_CONFIG_FOR_BUILD=pkg-config
CFLAGS=
MAKE_CMD=make
NINJA_CMD=ninja
QEMU_HOST_LTO=auto
BUILD_OPENBIOS=0
OPENBIOS_CROSS_COMPILE=
BOOTSTRAP_POWERPC_TOOLCHAIN=0
POWERPC_TOOLCHAIN_DIR="$BUILD_DIR/powerpc"
CONFIG_MAC_NEWWORLD=y
CONFIG_MAC_OLDWORLD=y
QEMU_TARGET_LIST=ppc-softmmu
WHP_INCREMENTAL_BUILD=1
configure_args=(--target-list=ppc-softmmu)
source "$3/scripts/whp-build/configure.bash"
whp_configure_build
cat "$BUILD_DIR/configure-args.txt"
'''
        with tempfile.TemporaryDirectory() as td:
            temp = pathlib.Path(td)
            source = temp / 'source'
            build = temp / 'build'
            result = subprocess.run(
                ['bash', '-c', script, 'bash', str(source), str(build), str(ROOT)],
                text=True,
                capture_output=True,
                check=True,
            )
        target_arg = next(
            line for line in result.stdout.splitlines()
            if line.startswith('--target-list=')
        )
        self.assertEqual(
            {target for target in target_arg.split('=', 1)[1].split(',') if target},
            {'i386-softmmu', 'ppc-softmmu'},
        )

    def test_bash_incremental_target_order_stays_previous_first(self):
        script = r'''
set -euo pipefail
BUILD_DIR="$1"
mkdir -p "$BUILD_DIR"
printf 'QEMU_TARGET_LIST=i386-softmmu,ppc-softmmu\n' > "$BUILD_DIR/.whp-config"
QEMU_TARGET_LIST=ppc-softmmu
WHP_INCREMENTAL_BUILD=1
configure_args=(--target-list=ppc-softmmu)
source "$2/scripts/whp-build/configure.bash"
whp_configure_merge_previous_targets "$BUILD_DIR/.whp-config"
whp_configure_sync_target_args
printf '%s\n' "$QEMU_TARGET_LIST"
'''
        with tempfile.TemporaryDirectory() as td:
            result = subprocess.run(
                ['bash', '-c', script, 'bash', td, str(ROOT)],
                text=True,
                capture_output=True,
                check=True,
            )
        self.assertEqual(result.stdout.strip(), 'i386-softmmu,ppc-softmmu')


if __name__ == '__main__':
    unittest.main()
