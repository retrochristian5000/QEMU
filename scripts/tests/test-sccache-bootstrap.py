#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline regression coverage for WHP's managed sccacher bootstrap."""

from __future__ import annotations

import importlib.util
import json
import os
import pathlib
import subprocess
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOOTSTRAP = ROOT / 'scripts' / 'ensure-sccache.py'

spec = importlib.util.spec_from_file_location('whp_ensure_sccache', BOOTSTRAP)
bootstrap = importlib.util.module_from_spec(spec)
assert spec.loader is not None
spec.loader.exec_module(bootstrap)


class ManagedSccacheTests(unittest.TestCase):
    def test_cargo_seed_selection_and_rejection(self):
        seed = ROOT / 'seeds' / 'cargo.sh'
        with tempfile.TemporaryDirectory() as directory:
            base = pathlib.Path(directory)
            cargo = base / 'cargo'
            cargo.write_text(
                '#!/bin/sh\n'
                'case "$1" in\n'
                '  --version) echo "cargo 1.91.0 (fixture)" ;;\n'
                '  --whp-cargo-adapter-probe) exit 2 ;;\n'
                '  *) echo "cargo fixture: $1" ;;\n'
                'esac\n', encoding='utf-8')
            cargo.chmod(0o755)
            env = {**os.environ, 'WHP_CARGO_SEED': str(cargo)}
            chosen = subprocess.run(
                ['/bin/sh', str(seed), '--print-seed'],
                env=env, capture_output=True, text=True, check=True)
            self.assertEqual(chosen.stdout.strip(), str(cargo.resolve()))
            forwarded = subprocess.run(
                ['/bin/sh', str(seed), '--version'],
                env=env, capture_output=True, text=True, check=True)
            self.assertIn('cargo 1.91.0', forwarded.stdout)
            env['WHP_CARGO_SEED'] = str(base / 'missing')
            rejected = subprocess.run(
                ['/bin/sh', str(seed), '--print-seed'],
                env=env, capture_output=True, text=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn('WHP_CARGO_SEED', rejected.stderr)
            env['WHP_CARGO_SEED'] = str(seed)
            recursive = subprocess.run(
                ['/bin/sh', str(seed), '--print-seed'],
                env=env, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(recursive.returncode, 0)

    def test_sccacher_uses_cargo_seed(self):
        source = BOOTSTRAP.read_text(encoding='utf-8')
        self.assertIn("str(seed_directory(ROOT) / 'cargo.sh')", source)
        self.assertIn("str(seed_directory(ROOT) / 'rustc.sh')", source)
        self.assertNotIn("shutil.which('cargo')", source)
        self.assertNotIn("shutil.which('rustc')", source)

    def test_rustc_seed_selection_and_rejection(self):
        seed = ROOT / 'seeds' / 'rustc.sh'
        with tempfile.TemporaryDirectory() as directory:
            base = pathlib.Path(directory)
            physical = base / 'physical-rust'
            physical.mkdir()
            alias = base / 'rust-alias'
            alias.symlink_to(physical, target_is_directory=True)
            rustc = alias / 'rustc'
            rustc.write_text(
                '#!/bin/sh\n'
                'case "$1" in\n'
                '  --version) echo "rustc 1.91.0 (fixture)" ;;\n'
                '  --whp-rustc-adapter-probe) exit 2 ;;\n'
                '  *) echo "rustc fixture: $1" ;;\n'
                'esac\n', encoding='utf-8')
            rustc.chmod(0o755)
            env = {**os.environ, 'WHP_RUSTC_SEED': str(rustc)}
            chosen = subprocess.run(
                ['/bin/sh', str(seed), '--print-seed'],
                env=env, capture_output=True, text=True, check=True)
            # An absolute explicit rustc override retains its spelling.
            self.assertEqual(chosen.stdout.strip(), str(rustc))
            forwarded = subprocess.run(
                ['/bin/sh', str(seed), '--version'],
                env=env, capture_output=True, text=True, check=True)
            self.assertIn('rustc 1.91.0', forwarded.stdout)
            for invalid in (base / 'missing', seed):
                env['WHP_RUSTC_SEED'] = str(invalid)
                rejected = subprocess.run(
                    ['/bin/sh', str(seed), '--print-seed'],
                    env=env, capture_output=True, text=True, timeout=10)
                self.assertNotEqual(rejected.returncode, 0)

    def test_rustc_seed_resolves_cargo_from_symlinked_checkout(self):
        seed = ROOT / 'seeds' / 'rustc.sh'
        with tempfile.TemporaryDirectory() as directory:
            base = pathlib.Path(directory)
            alias = base / 'alias-bin' / 'rustc-seed'
            alias.parent.mkdir()
            alias.symlink_to(seed)

            native = base / 'native-rust'
            native.mkdir()
            cargo = native / 'cargo'
            rustc = native / 'rustc'
            cargo.write_text(
                '#!/bin/sh\n'
                'case "$1" in\n'
                '  --version) echo "cargo 1.91.0 (fixture)" ;;\n'
                '  --whp-cargo-adapter-probe) exit 2 ;;\n'
                '  *) exit 0 ;;\n'
                'esac\n', encoding='utf-8')
            rustc.write_text(
                '#!/bin/sh\n'
                'case "$1" in\n'
                '  --version) echo "rustc 1.91.0 (fixture)" ;;\n'
                '  --whp-rustc-adapter-probe) exit 2 ;;\n'
                '  *) exit 0 ;;\n'
                'esac\n', encoding='utf-8')
            cargo.chmod(0o755)
            rustc.chmod(0o755)

            native_alias = base / 'rust-suite'
            native_alias.symlink_to(native, target_is_directory=True)
            env = {**os.environ, 'WHP_CARGO_SEED': str(native_alias / 'cargo')}
            env.pop('WHP_RUSTC_SEED', None)
            # The adapter file is intentionally nonexecutable in Git.
            # Invoke it through sh while preserving the symlink path in $0.
            chosen = subprocess.run(
                ['/bin/sh', str(alias), '--print-seed'], env=env,
                capture_output=True, text=True, timeout=10)
            self.assertEqual(chosen.returncode, 0, chosen.stderr)
            # Cargo discovery returns a physical directory; the rustc
            # selected beside it must come from that same installation.
            self.assertEqual(chosen.stdout.strip(), str(rustc.resolve()))
            forwarded = subprocess.run(
                ['/bin/sh', str(alias), '--version'], env=env,
                capture_output=True, text=True, timeout=10)
            self.assertEqual(forwarded.returncode, 0, forwarded.stderr)
            self.assertIn('rustc 1.91.0', forwarded.stdout)

    def test_darwin_build_profile(self):
        source = {
            'CC_FOR_BUILD': '/native/clang',
            'CXX_FOR_BUILD': '/native/clang++',
            'SDKROOT': '/native/MacOSX.sdk',
            'MACOSX_DEPLOYMENT_TARGET': '27.2',
            'CFLAGS': '-march=guest',
            'CARGO_ENCODED_RUSTFLAGS': '-Ctarget-cpu=guest',
            'CARGO_TARGET_AARCH64_APPLE_DARWIN_LINKER': '/guest/ld',
            'CARGO_PROFILE_RELEASE_OPT_LEVEL': 'z',
        }
        target = 'aarch64-apple-darwin'
        profile = bootstrap.build_profile(source, target)
        self.assertEqual(profile['name'], 'darwin')
        env = bootstrap.cargo_environment(
            source, pathlib.Path('/tmp/sccache-target'), profile=profile)
        self.assertEqual(env['CARGO_PROFILE_RELEASE_LTO'], 'off')
        self.assertEqual(env['CARGO_PROFILE_RELEASE_OPT_LEVEL'], '2')
        self.assertEqual(env['CARGO_PROFILE_RELEASE_STRIP'], 'none')
        self.assertEqual(env['CARGO_ENCODED_RUSTFLAGS'], '-Cforce-frame-pointers=yes')
        self.assertEqual(env['CFLAGS'], '-fno-omit-frame-pointer')
        self.assertEqual(env['CXXFLAGS'], '-fno-omit-frame-pointer')
        self.assertEqual(env['CARGO_TARGET_AARCH64_APPLE_DARWIN_LINKER'],
                         '/native/clang')
        self.assertEqual(env['SDKROOT'], source['SDKROOT'])
        self.assertEqual(env['MACOSX_DEPLOYMENT_TARGET'], '27.2')
        self.assertEqual(source['CFLAGS'], '-march=guest')

    def test_sccache_profile_selection(self):
        source = {'CC_FOR_BUILD': '/native/clang'}
        for target in ('aarch64-apple-darwin', 'x86_64-apple-darwin'):
            self.assertEqual(bootstrap.build_profile(source, target)['name'],
                             'darwin')
            portable = bootstrap.build_profile(
                {**source, 'WHP_SCCACHE_BUILD_PROFILE': 'portable'}, target)
            self.assertEqual(portable['name'], 'portable')
            self.assertNotIn('CARGO_ENCODED_RUSTFLAGS', portable['settings'])
        self.assertEqual(bootstrap.build_profile(source, 'x86_64-unknown-linux-gnu')['name'],
                         'portable')
        with self.assertRaisesRegex(ValueError, 'requires a Darwin'):
            bootstrap.build_profile({'WHP_SCCACHE_BUILD_PROFILE': 'darwin'},
                                    'x86_64-unknown-linux-gnu')
        with self.assertRaisesRegex(ValueError, 'WHP_SCCACHE_BUILD_PROFILE'):
            bootstrap.build_profile({'WHP_SCCACHE_BUILD_PROFILE': 'invalid'},
                                    'aarch64-apple-darwin')

    def test_cargo_build_is_memory_conservative(self):
        env = bootstrap.cargo_environment({
            'RUSTC_WRAPPER': '/old/sccache',
            'CARGO_BUILD_RUSTC_WRAPPER': '/other/cache',
            'CARGO_ENCODED_RUSTFLAGS': '-Copt-level=3',
            'CARGO_PROFILE_RELEASE_OPT_LEVEL': 'z',
            'CARGO_PROFILE_RELEASE_DEBUG_ASSERTIONS': 'true',
            'CARGO_PROFILE_RELEASE_LTO': 'fat',
            'CARGO_PROFILE_DEV_RUSTFLAGS': '-Ctarget-cpu=guest',
            'RUSTC_BOOTSTRAP': '1',
            'SCCACHE_DIR': '/cache',
            'CC_FOR_BUILD': '/native/clang',
        }, pathlib.Path('/tmp/sccache-target'))
        self.assertNotIn('RUSTC_WRAPPER', env)
        self.assertNotIn('CARGO_BUILD_RUSTC_WRAPPER', env)
        self.assertNotIn('CARGO_ENCODED_RUSTFLAGS', env)
        self.assertNotIn('CARGO_PROFILE_RELEASE_OPT_LEVEL', env)
        self.assertNotIn('CARGO_PROFILE_RELEASE_DEBUG_ASSERTIONS', env)
        self.assertNotIn('CARGO_PROFILE_DEV_RUSTFLAGS', env)
        self.assertNotIn('RUSTC_BOOTSTRAP', env)
        self.assertEqual(env['CARGO_PROFILE_RELEASE_LTO'], 'false')
        self.assertEqual(env['CARGO_PROFILE_RELEASE_CODEGEN_UNITS'], '8')
        self.assertEqual(env['CARGO_TARGET_DIR'], '/tmp/sccache-target')
        self.assertEqual(env['SCCACHE_DIR'], '/cache')
        # An outer Rust compiler is target state, not a host seed.
        self.assertNotIn('RUSTC', bootstrap.cargo_environment(
            {'CC_FOR_BUILD': '/native/clang', 'RUSTC': '/guest/rustc'},
            pathlib.Path('/tmp/sccache-target')))
        chosen = bootstrap.cargo_environment(
            {'CC_FOR_BUILD': '/native/clang', 'RUSTC': '/guest/rustc'},
            pathlib.Path('/tmp/sccache-target'), rustc='/native/rustc')
        self.assertEqual(chosen['RUSTC'], '/native/rustc')

    def test_native_compression_and_archive_provider_isolation(self):
        source = {
            'CC_FOR_BUILD': '/native/clang',
            'ZSTD_SYS_USE_PKG_CONFIG': '0',
            'CRATE_CC_NO_DEFAULTS': '1',
            'AR_aarch64_apple_darwin': '/guest/ar',
            'ARFLAGS_aarch64_apple_darwin': 'wrong',
            'HOST_AR': '/guest/ar',
            'HOST_ARFLAGS': 'wrong',
            'TARGET_ARFLAGS': 'wrong',
            'HOST_RANLIB': '/guest/ranlib',
            'PKG_CONFIG_PATH_aarch64_apple_darwin': '/guest/pkgconfig',
            'TARGET_PKG_CONFIG': '/guest/pkg-config',
            'CARGO_NET_OFFLINE': 'true',
            'CARGO_HOME': '/cargo/cache',
        }
        env = bootstrap.cargo_environment(
            source, pathlib.Path('/tmp/sccache-target'))
        for key in source.keys() - {'CC_FOR_BUILD', 'CARGO_NET_OFFLINE',
                                    'CARGO_HOME'}:
            self.assertNotIn(key, env)
        self.assertEqual(env['CARGO_NET_OFFLINE'], 'true')
        self.assertEqual(env['CARGO_HOME'], '/cargo/cache')
        self.assertEqual(source['ZSTD_SYS_USE_PKG_CONFIG'], '0')

    def test_admitted_archive_pair_overrides_target_state(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            ar, ranlib = root / 'ar', root / 'ranlib'
            for tool in (ar, ranlib):
                tool.write_text('#!/bin/sh\nexit 0\n', encoding='utf-8')
                tool.chmod(0o755)
            source = {
                'CC_FOR_BUILD': '/native/clang',
                'CXX_FOR_BUILD': '/native/clang++',
                'WHP_SCCACHE_BUILD_AR': str(ar),
                'WHP_SCCACHE_BUILD_RANLIB': str(ranlib),
                'AR': '/guest/ar',
                'HOST_AR': '/guest/ar',
                'RANLIB': '/guest/ranlib',
                'HOST_RANLIB': '/guest/ranlib',
                'AR_aarch64_apple_darwin': '/guest/ar',
            }
            env = bootstrap.cargo_environment(source, root / 'target')
            for key in ('AR', 'HOST_AR'):
                self.assertEqual(env[key], str(ar))
            for key in ('RANLIB', 'HOST_RANLIB'):
                self.assertEqual(env[key], str(ranlib))
            self.assertNotIn('AR_aarch64_apple_darwin', env)
            self.assertEqual(source['AR'], '/guest/ar')
            with mock.patch.object(bootstrap, 'call', return_value='clang version'):
                first = bootstrap.native_producer_identity(source)
                self.assertEqual(first['archive_tools']['ar']['path'], str(ar))
                ar.write_text('#!/bin/sh\nexit 1 # changed\n', encoding='utf-8')
                self.assertNotEqual(first, bootstrap.native_producer_identity(source))
            with self.assertRaisesRegex(RuntimeError, 'both native'):
                bootstrap.archive_pair({'WHP_SCCACHE_BUILD_AR': str(ar)})
            ranlib.unlink()
            with self.assertRaisesRegex(RuntimeError, 'not executable'):
                bootstrap.cargo_environment(source, root / 'target')

    def test_rust_and_cargo_minimum(self):
        for tool in ('rustc', 'cargo'):
            for version in ('1.91.0', '1.92.1', '2.0.0'):
                bootstrap.require_tool_version(tool, f'{tool} {version} (fixture)')
            for version in ('1.90.9', '1.9.0', '1.91.0-beta.1', 'unknown'):
                with self.subTest(tool=tool, version=version):
                    with self.assertRaisesRegex(RuntimeError, tool):
                        bootstrap.require_tool_version(tool, f'{tool} {version}')

    def test_cargo_locked_local_and_offline_modes(self):
        target = 'aarch64-apple-darwin'
        online = bootstrap.cargo_build_command('/native/cargo', 2, target)
        self.assertEqual(online, [
            '/native/cargo', 'build', '--locked', '--release',
            '--no-default-features', '--bin', 'sccache', '--jobs', '2',
            '--target', target,
        ])
        self.assertEqual(bootstrap.cargo_build_command(
            '/native/cargo', 2, target, offline=True), online + ['--offline'])

    def test_rust_host_target(self):
        with mock.patch.object(bootstrap, 'call',
                               return_value='rustc 1.91.0\nhost: aarch64-apple-darwin'):
            self.assertEqual(bootstrap.rust_host_target('/native/rustc'),
                             'aarch64-apple-darwin')
        for banner in ('rustc 1.91.0', 'host: ../foreign',
                       'host: aarch64-apple-darwin\nhost: x86_64-unknown-linux-gnu'):
            with mock.patch.object(bootstrap, 'call', return_value=banner):
                with self.assertRaisesRegex(RuntimeError, 'native host target'):
                    bootstrap.rust_host_target('/native/rustc')

    def test_cargo_build_uses_native_compiler_environment(self):
        qemu_flags = {
            'CPPFLAGS': '-I/guest/include',
            'CFLAGS': '-include guest-config.h',
            'CXXFLAGS': '-include guest-config.h',
            'LDFLAGS': '-L/guest/lib',
            'CPATH': '/guest/include',
            'C_INCLUDE_PATH': '/guest/c-headers',
            'HOST_CFLAGS': '-I/guest/host-headers',
            'HOST_CC': '/guest/host-cc',
            'HOST_CPPFLAGS': '-DWRONG_HEADER=1',
            'HOSTCFLAGS': '-I/guest/legacy-headers',
            'CC_aarch64_apple_darwin': '/guest/cross-cc',
            'CFLAGS_aarch64_apple_darwin': '-I/guest/target-headers',
            'TARGET_CC': '/guest/target-cc',
            'CXX': '/guest/cross-cxx',
            'CPP': '/guest/cross-cpp',
            'HOST_CXX': '/guest/host-cxx',
            'HOST_CPP': '/guest/host-cpp',
            'HOST_CXXFLAGS': '-std=c++11 -I/guest/cxx',
            'CXXFLAGS_aarch64_apple_darwin': '-I/guest/cxx-target',
            'CPPFLAGS_aarch64_apple_darwin': '-DWRONG_SDK=1',
            'CXX_aarch64_apple_darwin': '/guest/cross-cxx',
            'CPP_aarch64_apple_darwin': '/guest/cross-cpp',
            'HOST_CXXFLAGS_aarch64_apple_darwin': '-I/guest/host',
            'HOST_CPPFLAGS_aarch64_apple_darwin': '-DHOST_WRONG=1',
            'TARGET_CXX': '/guest/target-cxx',
            'TARGET_CPP': '/guest/target-cpp',
            'TARGET_CXXFLAGS': '-I/guest/cxx-target',
            'TARGET_CPPFLAGS': '-DWRONG_CPP=1',
            # Cargo has its own cross-target controls, separate from CFLAGS
            # and QEMU's CC/CXX. None may redirect the native sccache build.
            'CARGO_BUILD_TARGET': 'aarch64-unknown-linux-gnu',
            'CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER': '/guest/ld',
            'CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_RUSTFLAGS': '-Ctarget-cpu=native',
            'CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_RUNNER': '/guest/runner',
            'CARGO_BUILD_RUSTC': '/guest/rustc',
            'CARGO_BUILD_RUSTDOC': '/guest/rustdoc',
            'CARGO_BUILD_RUSTFLAGS': '-Clinker=/guest/ld',
            'RUSTDOCFLAGS': '-L/guest/rustlib',
            'CARGO_ENCODED_RUSTDOCFLAGS': '-L\\x1f/guest/rustlib',
            'IPHONEOS_DEPLOYMENT_TARGET': '18.0',
            'IPHONESIMULATOR_DEPLOYMENT_TARGET': '18.0',
            'TVOS_DEPLOYMENT_TARGET': '18.0',
            'WATCHOS_DEPLOYMENT_TARGET': '11.0',
            'XROS_DEPLOYMENT_TARGET': '2.0',
            'DRIVERKIT_DEPLOYMENT_TARGET': '24.0',
            'PLATFORM_NAME': 'iphoneos',
            'EFFECTIVE_PLATFORM_NAME': '-iphoneos',
            'SDK_NAME': 'iphoneos18.0',
        }
        native = {
            'CC_FOR_BUILD': '/native/clang',
            'CXX_FOR_BUILD': '/native/clang++',
            'CPP_FOR_BUILD': '/native/cpp',
            'SDKROOT': '/native/MacOSX.sdk',
            'DEVELOPER_DIR': '/native/Developer',
            'MACOSX_DEPLOYMENT_TARGET': '15.0',
            'CARGO_HOME': '/cargo',
        }
        env = bootstrap.cargo_environment(
            {
                **qemu_flags, **native,
                'CC': 'sccache /guest/cc',
                'HOST_CC': '/old/clang',
            },
            pathlib.Path('/tmp/sccache-target'),
        )
        self.assertEqual((qemu_flags.keys() - {'HOST_CC', 'HOST_CXX', 'CXX'}) & env.keys(), set())
        self.assertEqual(env['CC'], native['CC_FOR_BUILD'])
        self.assertEqual(env['HOST_CC'], native['CC_FOR_BUILD'])
        self.assertEqual(env['CXX'], native['CXX_FOR_BUILD'])
        self.assertEqual(env['HOST_CXX'], native['CXX_FOR_BUILD'])
        self.assertNotIn('CPP', env)
        self.assertNotIn('CXXFLAGS', env)
        self.assertNotIn('CPPFLAGS', env)
        self.assertEqual({key: env[key] for key in native}, native)
        # Host macOS SDK and deployment identity remain; unrelated Apple
        # platform state must not reach Cargo's native C/Rust dependencies.
        self.assertEqual(env['SDKROOT'], '/native/MacOSX.sdk')
        self.assertEqual(env['MACOSX_DEPLOYMENT_TARGET'], '15.0')
        for platform_key in (
            'IPHONEOS_DEPLOYMENT_TARGET', 'IPHONESIMULATOR_DEPLOYMENT_TARGET',
            'TVOS_DEPLOYMENT_TARGET', 'WATCHOS_DEPLOYMENT_TARGET',
            'XROS_DEPLOYMENT_TARGET', 'DRIVERKIT_DEPLOYMENT_TARGET',
            'PLATFORM_NAME', 'EFFECTIVE_PLATFORM_NAME', 'SDK_NAME',
        ):
            self.assertNotIn(platform_key, env)
        self.assertNotIn('CARGO_BUILD_TARGET', env)
        self.assertNotIn('CARGO_BUILD_RUSTC', env)
        self.assertNotIn('CARGO_BUILD_RUSTDOC', env)
        self.assertNotIn('CARGO_BUILD_RUSTFLAGS', env)
        self.assertNotIn('RUSTDOCFLAGS', env)
        self.assertNotIn('CARGO_ENCODED_RUSTDOCFLAGS', env)
        self.assertFalse(any(key.startswith('CARGO_TARGET_') and key != 'CARGO_TARGET_DIR' for key in env))

    def test_cargo_target_dir_is_native_and_replaces_inherited_override(self):
        env = bootstrap.cargo_environment({
            'CC_FOR_BUILD': '/native/clang',
            'CXX_FOR_BUILD': '/native/clang++',
            'CARGO_BUILD_TARGET': 'x86_64-pc-windows-gnu',
            'CARGO_TARGET_DIR': '/guest/cache',
            'CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER': '/guest/ld',
            'CARGO_TARGET_X86_64_PC_WINDOWS_GNU_RUSTFLAGS': '-Clinker=/guest/ld',
            'CARGO_BUILD_RUSTC': '/guest/rustc',
            'CARGO_BUILD_RUSTFLAGS': '-Ctarget-feature=+unknown',
            'RUSTC': '/guest/rustc',
        }, pathlib.Path('/native/build/work'), rustc='/native/rustc')
        self.assertEqual(env['CC'], '/native/clang')
        self.assertEqual(env['HOST_CC'], '/native/clang')
        self.assertEqual(env['CXX'], '/native/clang++')
        self.assertEqual(env['HOST_CXX'], '/native/clang++')
        self.assertEqual(env['RUSTC'], '/native/rustc')
        self.assertEqual(env['CARGO_TARGET_DIR'], '/native/build/work')
        self.assertNotIn('CARGO_BUILD_TARGET', env)
        self.assertNotIn('CARGO_BUILD_RUSTC', env)
        self.assertNotIn('CARGO_BUILD_RUSTFLAGS', env)
        self.assertNotIn('CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER', env)
        self.assertNotIn('CARGO_TARGET_X86_64_PC_WINDOWS_GNU_RUSTFLAGS', env)

    def test_cargo_requires_explicit_native_compiler(self):
        with self.assertRaisesRegex(RuntimeError, 'CC_FOR_BUILD'):
            bootstrap.cargo_environment(
                {'HOST_CC': '/guest/cc', 'HOST_CFLAGS': '-I/guest/include'},
                pathlib.Path('/tmp/sccache-target'))

    def test_job_override_is_strict(self):
        self.assertEqual(bootstrap.build_jobs({}), 2)
        self.assertEqual(bootstrap.build_jobs({'WHP_SCCACHE_BUILD_JOBS': '1'}), 1)
        for bad in ('', '0', '-1', '1 2', '2x'):
            with self.subTest(value=bad), self.assertRaises(ValueError):
                bootstrap.build_jobs({'WHP_SCCACHE_BUILD_JOBS': bad})

    def test_source_is_pinned_submodule(self):
        modules = (ROOT / '.gitmodules').read_text(encoding='utf-8')
        self.assertIn('[submodule "toolchains/sccacher"]', modules)
        self.assertIn('https://github.com/retrochristian5000/sccacher.git', modules)
        self.assertEqual(bootstrap.SUBMODULE, pathlib.Path('toolchains/sccacher'))
        source = BOOTSTRAP.read_text(encoding='utf-8')
        self.assertIn('reconcile_submodule(ROOT, SUBMODULE, git=git)', source)
        self.assertIn("'--locked'", source)
        self.assertIn("'--no-default-features'", source)

    def test_pinned_source_uses_reconciled_checkout(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            source = root / bootstrap.SUBMODULE
            source.mkdir(parents=True)
            (source / 'Cargo.toml').write_text('[package]\nname = "dummy"\n', encoding='utf-8')
            (source / 'Cargo.lock').write_text('version = 3\n', encoding='utf-8')
            revision = 'a' * 40
            with mock.patch.object(bootstrap, 'ROOT', root), \
                 mock.patch.dict(os.environ, {'GIT': '/native/bin/git'}), \
                 mock.patch.object(bootstrap, 'reconcile_submodule',
                                   return_value=revision) as reconcile, \
                 mock.patch.object(bootstrap, 'call', return_value='') as call:
                self.assertEqual(bootstrap.pinned_source(), (source, revision))
                reconcile.assert_called_once_with(
                    root, bootstrap.SUBMODULE, git='/native/bin/git')
                call.assert_called_once_with(
                    ['/native/bin/git', '-C', str(source), 'status', '--porcelain',
                     '--untracked-files=no'], capture=True)

    def test_native_producer_identity_tracks_sdk_and_compiler_versions(self):
        version = {'/native/clang': 'Apple clang version 19.0',
                   '/native/clang++': 'Apple clang version 19.0'}

        def compiler_version(argv, *, capture=False):
            self.assertTrue(capture)
            self.assertEqual(argv[1], '--version')
            return version[argv[0]]

        env = {
            'CC_FOR_BUILD': '/native/clang',
            'CXX_FOR_BUILD': '/native/clang++',
            'SDKROOT': '/sdk/MacOSX.sdk',
            'MACOSX_DEPLOYMENT_TARGET': '26.0',
            'DEVELOPER_DIR': '/selected/Developer',
        }
        with mock.patch.object(bootstrap, 'call', side_effect=compiler_version):
            original = bootstrap.native_producer_identity(env)
            self.assertEqual(original['cc'], '/native/clang')
            self.assertEqual(original['cxx'], '/native/clang++')
            self.assertEqual(original['sdkroot'], '/sdk/MacOSX.sdk')
            self.assertEqual(original['deployment'], '26.0')
            for key, changed in (
                ('CC_FOR_BUILD', '/new/clang'),
                ('CXX_FOR_BUILD', '/new/clang++'),
                ('SDKROOT', '/new/MacOSX.sdk'),
                ('MACOSX_DEPLOYMENT_TARGET', '27.0'),
                ('DEVELOPER_DIR', '/new/Developer'),
            ):
                with self.subTest(key=key):
                    mutated = env.copy()
                    mutated[key] = changed
                    if key.endswith('_FOR_BUILD'):
                        version[changed] = 'Apple clang version 19.0'
                    self.assertNotEqual(
                        bootstrap.native_producer_identity(mutated), original,
                    )
            version['/native/clang'] = 'Apple clang version 20.0'
            self.assertNotEqual(bootstrap.native_producer_identity(env),
                                original)
        for missing in ('CC_FOR_BUILD', 'CXX_FOR_BUILD'):
            incomplete = env.copy()
            incomplete.pop(missing)
            with self.assertRaisesRegex(RuntimeError, missing):
                bootstrap.native_producer_identity(incomplete)

    def test_cargo_work_key_changes_for_native_producer_not_gitlink(self):
        marker = {
            'schema': bootstrap.SCHEMA,
            'gitlink': 'a' * 40,
            'rustc_path': '/native/rustc',
            'rustc': 'rustc 1.91.0',
            'cargo_path': '/native/cargo',
            'cargo': 'cargo 1.91.0',
            'rust_target': 'aarch64-apple-darwin',
            'profile': 'lto=false,codegen-units=8,debug=0',
            'native_producer': {
                'cc': '/native/clang',
                'cc_version': 'Apple clang version 19.0',
                'cxx': '/native/clang++',
                'cxx_version': 'Apple clang version 19.0',
                'sdkroot': '/sdk/MacOSX.sdk',
                'deployment': '26.0',
            },
        }
        original = bootstrap.native_work_key(marker)
        self.assertEqual(len(original), 16)
        self.assertEqual(original, bootstrap.native_work_key(marker))
        newer_source = {**marker, 'gitlink': 'b' * 40}
        self.assertEqual(bootstrap.native_work_key(newer_source), original)
        for key, changed in (
            ('cc', '/other/clang'),
            ('cc_version', 'Apple clang version 20.0'),
            ('cxx', '/other/clang++'),
            ('sdkroot', '/other/MacOSX.sdk'),
            ('deployment', '27.0'),
        ):
            with self.subTest(key=key):
                another = {
                    **marker,
                    'native_producer': {**marker['native_producer'],
                                        key: changed},
                }
                self.assertNotEqual(bootstrap.native_work_key(another), original)
        for key, changed in (
            ('rustc_path', '/other/rustc'),
            ('rustc', 'rustc 1.92.0'),
            ('cargo_path', '/other/cargo'),
            ('cargo', 'cargo 1.92.0'),
            ('rust_target', 'x86_64-apple-darwin'),
            ('profile', 'lto=true,codegen-units=1,debug=2'),
        ):
            modified = {**marker, key: changed}
            self.assertNotEqual(bootstrap.native_work_key(modified), original)

        code = BOOTSTRAP.read_text(encoding='utf-8')
        self.assertIn('f\'{host}-v{SCHEMA}-{native_work_key(identity)}\'', code)

    def test_managed_pch_cache_requires_pinned_executable_provenance(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            build = root / 'build'
            host = f'{bootstrap.platform.system().lower()}-{bootstrap.platform.machine().lower()}'
            prefix = build / 'toolchains' / 'sccache' / host
            executable = prefix / 'bin' / 'sccache'
            executable.parent.mkdir(parents=True)
            executable.write_text('#!/bin/sh\nexit 0\n', encoding='utf-8')
            executable.chmod(0o755)
            revision = 'a' * 40
            identity = {
                'schema': bootstrap.SCHEMA, 'gitlink': revision,
                'features': 'local-only',
                'rust_target': 'x86_64-unknown-linux-gnu',
                'profile': bootstrap.build_profile({}, 'x86_64-unknown-linux-gnu'),
                'native_producer': {'cc': '/native/clang', 'cxx': '/native/clang++',
                                    'sdkroot': '/sdk/MacOSX.sdk'},
            }
            marker = prefix / '.whp-sccacher.json'
            marker.write_text(json.dumps(identity), encoding='utf-8')
            git_record = f'160000 commit {revision}\ttoolchains/sccacher'
            with mock.patch.object(bootstrap, 'ROOT', root), \
                 mock.patch.dict(os.environ, {'GIT': '/seed/git'}), \
                 mock.patch.object(bootstrap, 'call',
                                   return_value=git_record), \
                 mock.patch.object(bootstrap, 'native_producer_identity',
                                   return_value=identity['native_producer']):
                self.assertTrue(
                    bootstrap.verify_managed_executable(build, executable)
                )
                self.assertFalse(
                    bootstrap.verify_managed_executable(build, pathlib.Path('/usr/bin/sccache'))
                )
                identity['native_producer'] = {'cc': '/changed/clang'}
                marker.write_text(json.dumps(identity), encoding='utf-8')
                self.assertFalse(
                    bootstrap.verify_managed_executable(build, executable)
                )
                identity['native_producer'] = {
                    'cc': '/native/clang', 'cxx': '/native/clang++',
                    'sdkroot': '/sdk/MacOSX.sdk',
                }
                identity['gitlink'] = 'b' * 40
                marker.write_text(json.dumps(identity), encoding='utf-8')
                self.assertFalse(
                    bootstrap.verify_managed_executable(build, executable)
                )
                identity['gitlink'] = revision
                identity['features'] = 'distributed'
                marker.write_text(json.dumps(identity), encoding='utf-8')
                self.assertFalse(
                    bootstrap.verify_managed_executable(build, executable)
                )
                identity['features'] = 'local-only'
                marker.write_text(json.dumps(identity), encoding='utf-8')
                executable.chmod(0o644)
                self.assertFalse(
                    bootstrap.verify_managed_executable(build, executable)
                )
                executable.chmod(0o755)
                marker.unlink()
                self.assertFalse(
                    bootstrap.verify_managed_executable(build, executable)
                )

    def test_cached_binary_skips_cargo_only_for_matching_gitlink(self):
        with tempfile.TemporaryDirectory() as directory:
            build = pathlib.Path(directory)
            host = f'{bootstrap.platform.system().lower()}-{bootstrap.platform.machine().lower()}'
            prefix = build / 'toolchains' / 'sccache' / host
            binary = prefix / 'bin' / 'sccache'
            binary.parent.mkdir(parents=True)
            binary.write_text('#!/bin/sh\necho sccache-0.18.0\n', encoding='utf-8')
            binary.chmod(0o755)
            identity = {
                'schema': bootstrap.SCHEMA, 'gitlink': 'a' * 40,
                'rustc_path': '/native/rustc', 'rustc': 'rustc 1.91.0',
                'cargo_path': 'cargo', 'cargo': 'cargo 1.91.0',
                'rust_target': 'aarch64-apple-darwin',
                'features': 'local-only',
                'profile': bootstrap.build_profile(
                    {'WHP_SCCACHE_BUILD_PROFILE': 'portable'}, 'aarch64-apple-darwin'),
                'native_producer': {'cc': '/native/clang', 'cxx': '/native/clang++'},
            }
            (prefix / '.whp-sccacher.json').write_text(json.dumps(identity))
            with mock.patch.dict(os.environ, {
                    'WHP_SCCACHE_BUILD_PROFILE': 'portable',
                    'CC_FOR_BUILD': '/native/clang',
                    'CXX_FOR_BUILD': '/native/clang++',
                }, clear=True), \
                 mock.patch.object(bootstrap, 'pinned_source', return_value=(build, 'a' * 40)) as source, \
                 mock.patch.object(bootstrap, 'host_tools', return_value=('cargo', '/native/rustc', 'rustc 1.91.0', 'cargo 1.91.0')), \
                 mock.patch.object(bootstrap, 'rust_host_target',
                                   return_value='aarch64-apple-darwin'), \
                 mock.patch.object(bootstrap, 'call', return_value='sccache-0.18.0') as run, \
                 mock.patch.object(bootstrap, 'native_producer_identity',
                                   return_value=identity['native_producer']):
                self.assertEqual(bootstrap.ensure(build), binary)
                run.assert_called_once_with([str(binary), '--version'], capture=True)

                source.return_value = (build, 'b' * 40)
                run.reset_mock()
                run.side_effect = RuntimeError('Cargo build attempted for new pin')
                with self.assertRaisesRegex(RuntimeError, 'Cargo build attempted'):
                    bootstrap.ensure(build)
                self.assertEqual(run.call_args.args[0][:2], ['cargo', 'build'])
                self.assertEqual(
                    json.loads((prefix / '.whp-sccacher.json').read_text(encoding='utf-8')),
                    identity,
                )

    def test_qemu_selects_fork_after_host_dependencies_before_native_llvm(self):
        text = (ROOT / 'build.sh').read_text(encoding='utf-8')
        host_tools = (ROOT / 'scripts/whp-build/host-tools.sh').read_text(
            encoding='utf-8')
        self.assertIn('whp_prepare_git_dependent_cache()', text)
        self.assertLess(text.index('scripts/whp-build/update-submodules.py'),
                        text.index('scripts/ensure-sccache.py'))
        self.assertLess(text.index('scripts/ensure-sccache.py'),
                        text.index('scripts/bootstrap-native-clang.sh'))
        # The function is declared before the host-tool module is sourced,
        # but called only once Git has been promoted and before Ninja.
        # Bash is promoted earlier for the managed configuration shells.
        self.assertLess(text.index('whp_prepare_git_dependent_cache()'),
                        text.index('. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"'))
        self.assertLess(host_tools.index('WHP_GIT_SEED"'),
                        host_tools.index('whp_prepare_git_dependent_cache || exit 1'))
        self.assertLess(host_tools.index('whp_prepare_git_dependent_cache || exit 1'),
                        host_tools.index('BOOTSTRAP_NINJA=$('))
        self.assertLess(host_tools.index('BOOTSTRAP_BASH=$('),
                        host_tools.index('whp_prepare_git_dependent_cache || exit 1'))
        self.assertIn('WHP_COMPILER_CACHE_CMD=$(', text)
        self.assertIn('COMPILER_CACHE=sccache', text)
        self.assertLess(text.index('"$SEEDS_DIR/cxx.sh" --print-cxx'),
                        text.index('scripts/ensure-sccache.py'))
        self.assertIn('export CXX_FOR_BUILD', text)
        ar = text.index('WHP_SCCACHE_BUILD_AR=$(')
        ranlib = text.index('WHP_SCCACHE_BUILD_RANLIB=$(')
        cache = text.index('scripts/ensure-sccache.py')
        self.assertLess(ar, ranlib)
        self.assertLess(ranlib, cache)
        self.assertIn('WHP_AR_SEED="$WHP_SCCACHE_BUILD_AR"', text)


if __name__ == '__main__':
    unittest.main()
