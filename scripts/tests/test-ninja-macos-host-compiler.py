#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import importlib.util
import os
import pathlib
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOOTSTRAP = ROOT / 'scripts' / 'ensure-ninja.py'


def load_bootstrap_module():
    spec = importlib.util.spec_from_file_location('whp_ensure_ninja_test', BOOTSTRAP)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class NinjaMacOSHostCompilerTests(unittest.TestCase):
    def test_darwin_ignores_target_cxx_when_build_cxx_is_unset(self):
        mod = load_bootstrap_module()

        # The adapter, not an independent xcrun lookup, selects host C++.
        resolved = mock.Mock(returncode=0, stdout='/usr/bin/clang++\n', stderr='')
        with mock.patch.dict(os.environ, {'CXX': '/tmp/target-clang++'}, clear=True), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.subprocess, 'run', return_value=resolved) as run:
            self.assertEqual(mod.select_host_cxx(), '/usr/bin/clang++')
            self.assertEqual(run.call_args.args[0],
                             [str(mod.ROOT / 'seeds' / 'cxx.sh'), '--print-cxx'])

    def test_explicit_build_cxx_remains_authoritative_on_darwin(self):
        mod = load_bootstrap_module()
        with mock.patch.dict(
            os.environ,
            {'CXX_FOR_BUILD': '/opt/host-clang++', 'CXX': '/tmp/target-clang++'},
            clear=True,
        ), mock.patch.object(mod.platform, 'system', return_value='Darwin'):
            self.assertEqual(mod.select_host_cxx(), '/opt/host-clang++')

    def test_darwin_sdkroot_preserves_explicit_selection(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix='whp-ninja-sdk-test-') as tmp:
            developer = pathlib.Path(tmp).resolve()
            active = developer / 'MacOSX26.0.sdk'
            selected = developer / 'MacOSX15.0.sdk'
            active.mkdir()
            selected.mkdir()
            # SDK admission now checks the actual native system header roots.
            # The fixture must model that contract, not just SDK directory names.
            for sdk in (active, selected):
                for header in ('stdio.h', 'stdlib.h', 'unistd.h',
                               'sys/types.h', 'TargetConditionals.h'):
                    path = sdk / 'usr/include' / header
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text('/* SDK header fixture */\n', encoding='utf-8')
            alias = developer / 'selected-sdk'
            alias.symlink_to(selected, target_is_directory=True)
            xcrun = developer / 'xcrun'
            xcrun.write_text(
                '#!/bin/sh\n'
                'test "$*" = "--sdk macosx --show-sdk-path" || exit 1\n'
                'printf "%s\\n" "$TEST_ACTIVE_SDK"\n',
                encoding='utf-8',
            )
            xcrun.chmod(0o755)
            with mock.patch.dict(os.environ, {
                'PATH': f'{developer}{os.pathsep}{os.environ["PATH"]}',
                'DEVELOPER_DIR': str(developer),
                'SDKROOT': str(alias),
                'TEST_ACTIVE_SDK': str(active),
            }), mock.patch.object(mod.platform, 'system', return_value='Darwin'):
                self.assertEqual(mod.select_host_sdkroot(), str(selected.resolve()))
                with mock.patch.dict(os.environ, {'SDKROOT': ''}):
                    self.assertEqual(mod.select_host_sdkroot(), str(active.resolve()))

    def test_arm64_macos_auto_prefers_arm64e_when_link_probe_succeeds(self):
        mod = load_bootstrap_module()
        with mock.patch.dict(os.environ, {}, clear=True), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.platform, 'machine', return_value='arm64'), \
             mock.patch.object(mod, 'compiler_supports_macos_arch', return_value=True) as probe:
            self.assertEqual(
                mod.select_host_macos_arch('/usr/bin/clang++', '/SDKs/MacOSX.sdk'),
                'arm64e',
            )
            probe.assert_called_once_with(
                '/usr/bin/clang++', '/SDKs/MacOSX.sdk', 'arm64e'
            )

    def test_arm64_macos_auto_falls_back_when_arm64e_probe_fails(self):
        mod = load_bootstrap_module()
        with mock.patch.dict(os.environ, {}, clear=True), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.platform, 'machine', return_value='arm64'), \
             mock.patch.object(mod, 'compiler_supports_macos_arch', return_value=False):
            self.assertEqual(
                mod.select_host_macos_arch('/usr/bin/clang++', '/SDKs/MacOSX.sdk'),
                'arm64',
            )

    def test_arm64e_host_uses_the_apple_silicon_selection_policy(self):
        mod = load_bootstrap_module()
        cxx, sdk = '/usr/bin/clang++', '/SDKs/MacOSX.sdk'
        with mock.patch.dict(os.environ, {}, clear=True), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.platform, 'machine', return_value='arm64e'), \
             mock.patch.object(mod, 'compiler_supports_macos_arch', return_value=True) as probe:
            self.assertEqual(mod.select_host_macos_arch(cxx, sdk), 'arm64e')
            probe.assert_called_once_with(cxx, sdk, 'arm64e')

            probe.return_value = False
            self.assertEqual(mod.select_host_macos_arch(cxx, sdk), 'arm64')
            with mock.patch.dict(os.environ, {'NINJA_MACOS_ARCH': 'arm64e'}):
                with self.assertRaisesRegex(RuntimeError, 'cannot be compiled'):
                    mod.select_host_macos_arch(cxx, sdk)
                probe.return_value = True
                self.assertEqual(mod.select_host_macos_arch(cxx, sdk), 'arm64e')
            probe.reset_mock()
            with mock.patch.dict(os.environ, {'NINJA_MACOS_ARCH': 'arm64'}):
                self.assertEqual(mod.select_host_macos_arch(cxx, sdk), 'arm64')
            probe.assert_not_called()

    def test_explicit_arm64e_requires_successful_probe(self):
        mod = load_bootstrap_module()
        with mock.patch.dict(os.environ, {'NINJA_MACOS_ARCH': 'arm64e'}, clear=True), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.platform, 'machine', return_value='arm64'), \
             mock.patch.object(mod, 'compiler_supports_macos_arch', return_value=False):
            with self.assertRaisesRegex(RuntimeError, 'arm64e'):
                mod.select_host_macos_arch('/usr/bin/clang++', '/SDKs/MacOSX.sdk')

    def test_bootstrap_environment_replaces_target_sdk_flags(self):
        mod = load_bootstrap_module()
        with mock.patch.dict(
            os.environ,
            {
                'CXX': '/tmp/target-clang++',
                'CFLAGS': '-DWRONG_C',
                'CPPFLAGS': '-DWRONG_CPP',
                'CXXFLAGS': '--target=aarch64-apple-darwin',
                'LDFLAGS': '--target=aarch64-apple-darwin',
                'SDKROOT': '/wrong-sdk',
                'AR_FOR_BUILD': '/usr/bin/ar',
            },
            clear=True,
        ), mock.patch.object(mod.platform, 'system', return_value='Darwin'):
            env = mod.bootstrap_environment(
                '/usr/bin/clang++', '/SDKs/MacOSX.sdk', macos_arch='arm64e'
            )

        self.assertEqual(env['CXX'], '/usr/bin/clang++')
        self.assertEqual(env['SDKROOT'], '/SDKs/MacOSX.sdk')
        self.assertEqual(
            env['CXXFLAGS'],
            '-arch arm64e -isysroot /SDKs/MacOSX.sdk',
        )
        self.assertEqual(
            env['LDFLAGS'],
            '-Wl,-O2 -Wl,-dead_strip',
        )
        self.assertEqual(env['AR'], '/usr/bin/ar')
        self.assertNotIn('--target=aarch64-apple-darwin', env['CXXFLAGS'])
        self.assertNotIn('--target=aarch64-apple-darwin', env['LDFLAGS'])
        self.assertNotIn('-Wl,-dead_strip', env['CXXFLAGS'])
        self.assertNotIn('CFLAGS', env)
        self.assertNotIn('CPPFLAGS', env)
        driver_flags = shlex.split(env['CXXFLAGS']) + shlex.split(env['LDFLAGS'])
        self.assertEqual(driver_flags.count('-arch'), 1)
        self.assertEqual(driver_flags.count('-isysroot'), 1)

    def test_bootstrap_environment_preserves_native_seed_roles(self):
        mod = load_bootstrap_module()
        native = {
            'CC_FOR_BUILD': '/native/cc', 'CXX_FOR_BUILD': '/native/c++',
            'WHP_GIT_SEED': '/native/git', 'WHP_AWK_SEED': '/native/awk',
            'WHP_SED_SEED': '/native/sed', 'BUILD_SEEDS_DIR': '/native/seeds',
            'JOBS': '2',
        }
        foreign = {
            'CC_LD': '/cross/ld', 'CXX_LD': '/cross/ld',
            'TARGET_TRIPLE': 'powerpc-apple-darwin9', 'CC_FOR_TARGET': '/cross/cc',
            'CCC_OVERRIDE_OPTIONS': '^--target=powerpc-apple-darwin9',
            'CMAKE_TOOLCHAIN_FILE': '/cross/toolchain.cmake',
            'CMAKE_OBJCXX_COMPILER_TARGET': 'powerpc-apple-darwin9',
            'MAKEFLAGS': '--bad', 'LD_PRELOAD': '/cross/lib.so',
            'CARGO_BUILD_TARGET': 'powerpc-apple-darwin9', 'ARCHFLAGS': '-arch ppc',
        }
        with mock.patch.dict(os.environ, {**native, **foreign}, clear=True):
            env = mod.bootstrap_environment('/native/c++', '')
            for key, value in native.items():
                self.assertEqual(env[key], value, key)
            for key in foreign:
                self.assertNotIn(key, env)
                self.assertEqual(os.environ[key], foreign[key])

    def test_ninja_source_uses_selected_git_seed(self):
        mod = load_bootstrap_module()
        git = '/native/git'
        with mock.patch.dict(os.environ, {'WHP_GIT_SEED': git}, clear=True), \
             mock.patch.object(mod.shutil, 'which', return_value=git), \
             mock.patch.object(mod, 'git_checkout_available', return_value=True), \
             mock.patch.object(mod, 'reconcile_submodule', return_value='revision') as reconcile, \
             mock.patch.object(mod, 'run_text', return_value='') as run:
            self.assertEqual(mod.ensure_ninja_source(), 'revision')
            reconcile.assert_called_once_with(mod.ROOT, mod.SUBMODULE_REL, git=git)
            self.assertEqual(run.call_args.args[0][0], git)
        with mock.patch.dict(os.environ, {'WHP_GIT_SEED': git}, clear=True), \
             mock.patch.object(mod.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(RuntimeError, 'Git seed is not executable'):
                mod.ensure_ninja_source()

    def test_ninja_source_prefers_promoted_git(self):
        mod = load_bootstrap_module()
        managed = '/managed/git'
        env = {'GIT': managed, 'WHP_GIT_SEED': '/native/git'}
        with mock.patch.dict(os.environ, env, clear=True), \
             mock.patch.object(mod.shutil, 'which', return_value=managed) as which, \
             mock.patch.object(mod, 'git_checkout_available', return_value=True), \
             mock.patch.object(mod, 'reconcile_submodule', return_value='revision') as reconcile, \
             mock.patch.object(mod, 'run_text', return_value='') as run:
            self.assertEqual(mod.ensure_ninja_source(), 'revision')
            which.assert_called_once_with(managed)
            reconcile.assert_called_once_with(mod.ROOT, mod.SUBMODULE_REL, git=managed)
            self.assertEqual(run.call_args.args[0][0], managed)
        with mock.patch.dict(os.environ, env, clear=True), \
             mock.patch.object(mod.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(RuntimeError, 'Git seed is not executable'):
                mod.ensure_ninja_source()

    def test_ninja_configure_flag_channels(self):
        configure = ROOT / 'toolchains/ninja-builder/configure.py'
        if not configure.is_file():
            self.skipTest('pinned Ninja source is not initialized')
        for cxxflags in (None, '', '-DWHPCXX -DREPEATED -DREPEATED'):
            with self.subTest(cxxflags=cxxflags), tempfile.TemporaryDirectory() as tmp:
                env = os.environ.copy()
                for key in ('CFLAGS', 'CPPFLAGS', 'CXXFLAGS', 'LDFLAGS',
                            'GTEST_SOURCE_DIR'):
                    env.pop(key, None)
                env.update(CFLAGS='-DWHPC', CPPFLAGS='-DWHPCPP',
                           LDFLAGS='-Wl,--as-needed')
                if cxxflags is not None:
                    env['CXXFLAGS'] = cxxflags
                subprocess.run([sys.executable, str(configure), '--platform=linux',
                                '--host=linux'], cwd=tmp, env=env, check=True,
                               capture_output=True, text=True)
                manifest = (pathlib.Path(tmp) / 'build.ninja').read_text()
                lines = manifest.replace('$\n', '').splitlines()
                compile_flags = next(line for line in lines if line.startswith('cflags = ')).split()
                link_flags = next(line for line in lines if line.startswith('ldflags = ')).split()
                self.assertEqual(compile_flags.count('-DWHPCPP'), 1)
                self.assertNotIn('-DWHPCPP', link_flags)
                for flags in (compile_flags, link_flags):
                    self.assertEqual(flags.count('-DWHPC'), int(cxxflags is None))
                    self.assertEqual(flags.count('-DWHPCXX'), int(bool(cxxflags)))
                    self.assertEqual(flags.count('-DREPEATED'), 2 if cxxflags else 0)
                self.assertNotIn('-Wl,--as-needed', compile_flags)
                self.assertEqual(link_flags.count('-Wl,--as-needed'), 1)

    def test_marker_records_selected_macos_architecture(self):
        mod = load_bootstrap_module()
        with mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.platform, 'machine', return_value='arm64'), \
             mock.patch.object(mod.sys, 'executable', '/usr/bin/python3'):
            marker = mod.marker_text(
                'revision', '/usr/bin/clang++', 'clang version',
                '/SDKs/MacOSX.sdk', 'arm64e', producer='producer-id'
            )
        self.assertIn('NINJA_MACOS_ARCH=arm64e\n', marker)
        self.assertIn('PRODUCER_ID=producer-id\n', marker)


    def test_arm64e_probe_requires_pointer_auth_and_executable_slice(self):
        mod = load_bootstrap_module()
        source_seen = []

        def compile_probe(command, **kwargs):
            source_seen.append(kwargs['input'])
            env = kwargs['env']
            self.assertNotIn('CPATH', env)
            self.assertEqual(env['MACOSX_DEPLOYMENT_TARGET'], '15.2')
            self.assertEqual(command[1:5], ['-arch', 'arm64e', '-isysroot', sdk])
            self.assertIn('-Wl,-dead_strip', command)
            self.assertNotIn('-Wl,-wrong', command)
            pathlib.Path(command[command.index('-o') + 1]).write_bytes(b'probe')
            return mock.Mock(returncode=0)

        sdk = '/SDKs/Native macOS.sdk'
        with mock.patch.dict(os.environ, {'CPATH': '/target/include',
                                          'LDFLAGS': '-Wl,-wrong',
                                          'MACOSX_DEPLOYMENT_TARGET': '15.2'}, clear=True), \
             mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
             mock.patch.object(mod.subprocess, 'run', side_effect=compile_probe), \
             mock.patch.object(mod, 'binary_has_macos_arch', return_value=True) as check_slice, \
             mock.patch.object(mod, 'binary_is_usable', return_value=True) as run:
            self.assertTrue(mod.compiler_supports_macos_arch(
                '/usr/bin/clang++', sdk, 'arm64e'))
            check_slice.assert_called_once()
            self.assertEqual(check_slice.call_args.args[1], 'arm64e')
            run.assert_called_once()
            self.assertIn('__arm64e__', source_seen[0])
            self.assertIn('__PTRAUTH__', source_seen[0])
            self.assertIn('__has_feature(ptrauth_calls)', source_seen[0])
            self.assertIn('int (*volatile callback)(void)', source_seen[0])

            # A successful link is not sufficient if lipo sees an arm64
            # slice or if macOS cannot launch this exact binary.
            with mock.patch.object(mod, 'binary_has_macos_arch',
                                   return_value=False):
                self.assertFalse(mod.compiler_supports_macos_arch(
                    '/usr/bin/clang++', sdk, 'arm64e'))
            with mock.patch.object(mod, 'binary_is_usable', return_value=False):
                self.assertFalse(mod.compiler_supports_macos_arch(
                    '/usr/bin/clang++', sdk, 'arm64e'))

    def test_cached_auto_arm64e_requires_current_marker_slice_and_runtime(self):
        import tempfile

        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix='whp-ninja-cache-test-') as tmp:
            binary = pathlib.Path(tmp) / 'ninja'
            marker = pathlib.Path(tmp) / '.whp-ninja-tool'
            binary.write_bytes(b'cached')
            marker.write_text('expected', encoding='utf-8')

            with mock.patch.dict(os.environ, {}, clear=True), \
                 mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
                 mock.patch.object(mod.platform, 'machine', return_value='arm64e'), \
                 mock.patch.object(mod, 'binary_has_macos_arch', return_value=True) as arch, \
                 mock.patch.object(mod, 'binary_is_usable', return_value=True) as run:
                self.assertTrue(mod.cached_auto_arm64e_ninja(
                    binary, marker, 'expected'))
                arch.assert_called_once_with(binary, 'arm64e')
                run.assert_called_once_with(binary)

                marker.write_text('stale', encoding='utf-8')
                self.assertFalse(mod.cached_auto_arm64e_ninja(
                    binary, marker, 'expected'))
                marker.write_text('expected', encoding='utf-8')

                with mock.patch.object(mod, 'binary_has_macos_arch',
                                       return_value=False):
                    self.assertFalse(mod.cached_auto_arm64e_ninja(
                        binary, marker, 'expected'))
                with mock.patch.object(mod, 'binary_is_usable',
                                       return_value=False):
                    self.assertFalse(mod.cached_auto_arm64e_ninja(
                        binary, marker, 'expected'))
                with mock.patch.dict(os.environ, {'NINJA_MACOS_ARCH': 'arm64'}):
                    self.assertFalse(mod.cached_auto_arm64e_ninja(
                        binary, marker, 'expected'))
                with mock.patch.dict(os.environ, {'NINJA_MACOS_ARCH': 'arm64e'}):
                    self.assertFalse(mod.cached_auto_arm64e_ninja(
                        binary, marker, 'expected'))
                with mock.patch.object(mod.platform, 'machine', return_value='x86_64'):
                    self.assertFalse(mod.cached_auto_arm64e_ninja(
                        binary, marker, 'expected'))

    def test_valid_cached_arm64e_skips_compiler_link_probe(self):
        import tempfile

        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix='whp-ninja-cache-test-') as tmp:
            build = pathlib.Path(tmp) / 'qemu-build'
            installation = pathlib.Path(tmp) / '.whp-host-tools' / 'ninja-darwin-arm64'
            installation.mkdir(parents=True)
            binary = installation / 'ninja'
            binary.write_bytes(b'cached')

            with mock.patch.dict(os.environ, {}, clear=True), \
                 mock.patch.object(mod.platform, 'system', return_value='Darwin'), \
                 mock.patch.object(mod.platform, 'machine', return_value='arm64'), \
                 mock.patch.object(mod, 'ensure_ninja_source', return_value='revision'), \
                 mock.patch.object(mod, 'select_host_cxx', return_value='/usr/bin/clang++'), \
                 mock.patch.object(mod, 'select_host_sdkroot', return_value='/SDKs/MacOSX.sdk'), \
                 mock.patch.object(mod, 'select_compiler_cache', return_value=''), \
                 mock.patch.object(mod, 'compiler_version', return_value='clang version'), \
                 mock.patch.object(mod, 'producer_identity', return_value='producer-id'), \
                 mock.patch.object(mod, 'host_environment_identity', return_value='env-id'), \
                 mock.patch.object(mod, 'binary_has_macos_arch', return_value=True), \
                 mock.patch.object(mod, 'binary_is_usable', return_value=True), \
                 mock.patch.object(mod, 'select_host_macos_arch') as arch_probe:
                expected = mod.marker_text(
                    'revision', '/usr/bin/clang++', 'clang version',
                    '/SDKs/MacOSX.sdk', 'arm64e', producer='producer-id')
                (installation / '.whp-ninja-tool').write_text(
                    expected, encoding='utf-8')
                self.assertEqual(mod.ensure_bundled_ninja(build), binary.resolve())
                arch_probe.assert_not_called()


class NinjaInstalledContractTests(unittest.TestCase):
    def test_seed_change_preserves_validated_contract(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory() as tmp:
            marker = pathlib.Path(tmp) / '.whp-ninja-tool'
            old = mod.marker_text('revision', 'clang++', 'clang',
                                  '/sdk', 'arm64e', producer='old',
                                  environment='sdk-and-runtime')
            marker.write_text(old)
            new = mod.marker_text('revision', 'g++', 'gcc',
                                  '/sdk', 'arm64e', producer='new',
                                  environment='sdk-and-runtime')
            self.assertTrue(mod.installed_marker_matches(marker, new))
            self.assertEqual(marker.read_text(), old)
            for changed in (
                new.replace('NINJA_GIT_COMMIT=revision', 'NINJA_GIT_COMMIT=new'),
                new.replace('NINJA_MACOS_ARCH=arm64e', 'NINJA_MACOS_ARCH=arm64'),
                new.replace('HOST_ENV_ID=sdk-and-runtime', 'HOST_ENV_ID=changed'),
                new.replace('SDKROOT=/sdk', 'SDKROOT=/other-sdk'),
            ):
                self.assertFalse(mod.installed_marker_matches(marker, changed))
            legacy = old.replace('HOST_ENV_ID=sdk-and-runtime\n', '')
            marker.write_text(legacy)
            self.assertFalse(mod.installed_marker_matches(marker, new))
            self.assertTrue(mod.installed_marker_matches(marker, old))


class NinjaProducerIdentityTests(unittest.TestCase):
    def test_same_version_compiler_and_sdk_updates_invalidate_identity(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix='whp-ninja-producer-') as tmp:
            root = pathlib.Path(tmp)
            compiler = root / 'clang++'
            compiler.write_bytes(b'old compiler')
            compiler.chmod(0o755)
            sdk = root / 'MacOSX.sdk'
            sdk.mkdir()
            settings = sdk / 'SDKSettings.json'
            settings.write_text('{"Version":"15.0"}', encoding='utf-8')
            archiver = root / 'ar'
            archiver.write_bytes(b'old ar')
            archiver.chmod(0o755)
            with mock.patch.dict(os.environ, {'AR_FOR_BUILD': str(archiver)},
                                 clear=True), \
                 mock.patch.object(mod.platform, 'system', return_value='Darwin'):
                def identity():
                    return mod.producer_identity(str(compiler), str(sdk))

                initial = identity()
                self.assertEqual(identity(), initial)
                replacement = root / 'replacement'
                replacement.write_bytes(b'new compiler')
                replacement.chmod(0o755)
                replacement.replace(compiler)
                changed_compiler = identity()
                self.assertNotEqual(changed_compiler, initial)
                settings.write_text('{"Version":"15.1"}', encoding='utf-8')
                changed_sdk = identity()
                self.assertNotEqual(changed_sdk, changed_compiler)
                archiver.write_bytes(b'updated archiver')
                changed_ar = identity()
                self.assertNotEqual(changed_ar, changed_sdk)
                with mock.patch.dict(os.environ, {'MACOSX_DEPLOYMENT_TARGET': '15.0'}):
                    self.assertNotEqual(identity(), changed_ar)
                with mock.patch.dict(os.environ, {'DEVELOPER_DIR': '/another/Xcode'}):
                    self.assertNotEqual(identity(), changed_ar)
                with mock.patch.dict(os.environ, {'JOBS': '4'}):
                    self.assertEqual(identity(), changed_ar)

    def test_compiler_cache_launcher_does_not_hide_compiler_replacement(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix='whp-ninja-wrapper-') as tmp:
            root = pathlib.Path(tmp)
            wrapper = root / 'sccache'
            compiler = root / 'clang++'
            for path in (wrapper, compiler):
                path.write_bytes(b'original')
                path.chmod(0o755)
            command = f'{wrapper} {compiler}'
            with mock.patch.object(mod.platform, 'system', return_value='Linux'):
                before = mod.producer_identity(command, '')
                compiler.write_bytes(b'changed compiler')
                self.assertNotEqual(mod.producer_identity(command, ''), before)


class NinjaHostArchiverPathTests(unittest.TestCase):
    def test_relative_build_ar_is_frozen_before_ninja_changes_directory(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix="whp-ninja-ar-path-") as temp:
            # macOS reports the working directory physically: /var/folders is
            # /private/var/folders. Spell the expectation the same way, so it
            # checks the frozen absolute path, not the symlinked spelling.
            root = pathlib.Path(os.path.realpath(temp))
            bin_dir = root / "tools with spaces"
            bin_dir.mkdir()
            actual = bin_dir / "real-ar"
            actual.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            actual.chmod(0o755)
            invoked = bin_dir / "llvm-ar"
            invoked.symlink_to(actual)
            before = pathlib.Path.cwd()
            try:
                os.chdir(root)
                with mock.patch.dict(os.environ, {
                    "AR_FOR_BUILD": "tools with spaces/llvm-ar",
                    "AR": "/unrelated/target-ar",
                }, clear=True):
                    selected = mod.bootstrap_environment("/usr/bin/c++", "")
                    self.assertEqual(selected["AR"], str(invoked))
                    self.assertNotEqual(selected["AR"], str(actual))
                    self.assertEqual(selected["AR_FOR_BUILD"], str(invoked))
                    self.assertNotEqual(selected["AR"], "/unrelated/target-ar")
                os.chdir(before)
                self.assertTrue(pathlib.Path(selected["AR"]).is_file())
            finally:
                os.chdir(before)

    def test_bare_archiver_comes_from_path_not_current_directory(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix="whp-ninja-ar-lookup-") as temp:
            root = pathlib.Path(temp)
            bindir = root / "bin"
            bindir.mkdir()
            tool = bindir / "ar"
            tool.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            tool.chmod(0o755)
            with mock.patch.dict(os.environ, {
                "PATH": str(bindir) + os.pathsep + os.environ.get("PATH", ""),
                "AR_FOR_BUILD": "ar",
            }):
                self.assertEqual(
                    mod.bootstrap_environment("/usr/bin/c++", "")["AR"], str(tool)
                )

    def test_invalid_build_archiver_does_not_fall_back(self):
        mod = load_bootstrap_module()
        with tempfile.TemporaryDirectory(prefix="whp-ninja-ar-bad-") as temp:
            for invalid in (str(pathlib.Path(temp) / "missing-ar"),
                            "ar --plugin=/somewhere/plugin.so"):
                with self.subTest(invalid=invalid):
                    with mock.patch.dict(os.environ, {
                        "AR_FOR_BUILD": invalid,
                        "AR": "/unrelated/target-ar",
                    }, clear=True):
                        with self.assertRaisesRegex(RuntimeError, "AR_FOR_BUILD"):
                            mod.bootstrap_environment("/usr/bin/c++", "")

    def test_unset_build_ar_never_inherits_qemu_artifact_ar(self):
        mod = load_bootstrap_module()
        with mock.patch.dict(os.environ, {
            "AR": "/target/toolchain/ar",
        }, clear=True):
            self.assertNotIn("AR", mod.bootstrap_environment("/usr/bin/c++", ""))


if __name__ == '__main__':
    unittest.main()
