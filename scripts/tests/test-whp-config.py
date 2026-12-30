#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIG_TOOL = ROOT / 'scripts' / 'whp-config' / 'config.py'
MENU_TOOL = ROOT / 'scripts' / 'whp-config' / 'menuconfig.py'
PORTABLE_BUILD_TOOL = ROOT / 'scripts' / 'whp-build' / 'portable-build.py'
CONFIG_DIR = ROOT / 'scripts' / 'whp-config'
sys.path.insert(0, str(CONFIG_DIR))


def load_module():
    spec = importlib.util.spec_from_file_location('whp_config', CONFIG_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def load_menu_module():
    spec = importlib.util.spec_from_file_location('whp_menuconfig', MENU_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def load_portable_build_module():
    spec = importlib.util.spec_from_file_location('whp_portable_build', PORTABLE_BUILD_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class WhpConfigTests(unittest.TestCase):
    def test_config_tool_has_single_program_body(self):
        source = CONFIG_TOOL.read_text(encoding='utf-8')
        self.assertEqual(source.count('class ConfigState:'), 1)
        self.assertEqual(source.count('_DEVICE_CONFIG_LINE_RE = re.compile('), 1)
        self.assertEqual(source.count("if __name__ == '__main__':"), 1)
        self.assertTrue(source.rstrip().endswith('raise SystemExit(main())'))
    def test_defaults_are_portable_policy(self):
        mod = load_module()
        values = mod.default_values()
        self.assertEqual(values['QEMU_HOST_LTO'], 'auto')
        self.assertEqual(values['QEMU_HOST_LTO_MODE'], 'auto')
        self.assertEqual(values['QEMU_HOST_MODULES'], 'auto')
        self.assertEqual(values['BOOTSTRAP_PYTHON'], 'auto')
        self.assertEqual(values['BOOTSTRAP_MAKE'], 'auto')
        self.assertEqual(values['BOOTSTRAP_SDL'], 'auto')
        self.assertEqual(values['BOOTSTRAP_ZLIB'], 'auto')
        self.assertEqual(values['PREFIX'], 'auto')
        self.assertEqual(values['MACOS_ENABLE_COCOA'], 'auto')
        self.assertEqual(values['MACOS_ENABLE_COREAUDIO'], 'auto')
        self.assertEqual(values['MACOS_ENABLE_GTK'], 'auto')
        self.assertEqual(values['MACOS_ENABLE_PA'], 'auto')
        self.assertEqual(values['BUILD_OPENBIOS'], 'auto')
        self.assertEqual(values['BOOTSTRAP_POWERPC_TOOLCHAIN'], 'auto')
        self.assertEqual(values['BOOTSTRAP_WIN9X_TOOLCHAIN'], 'n')
        self.assertEqual(values['INSTALL_AFTER_BUILD'], 'n')
        self.assertEqual(values['INSTALL_RUNTIME_BASH'], 'n')
        self.assertEqual(values['CONFIG_MAC_NEWWORLD'], 'y')
        self.assertEqual(values['CONFIG_MAC_OLDWORLD'], 'y')

    def test_native_llvm_sanitizer_runtimes_optional(self):
        mod = load_module()
        values = mod.default_values()
        self.assertEqual(values['NATIVE_LLVM_BUILD_SANITIZERS'], 'auto')
        values.update(BOOTSTRAP_NATIVE_LLVM='y',
                      NATIVE_LLVM_BUILD_SANITIZERS='n')
        state = mod.ConfigState(values)
        self.assertIn("NATIVE_LLVM_BUILD_SANITIZERS='0'",
                      mod.shell_assignments(state, {}))
        for key in ('QEMU_ASAN', 'QEMU_UBSAN', 'QEMU_TSAN',
                    'NATIVE_LLVM_VALIDATE_ASAN', 'NATIVE_LLVM_ASAN_AUTO_DEBUG',
                    'NATIVE_LLVM_TSAN_OBJC', 'NATIVE_LLVM_TSAN_OBJCXX',
                    'NATIVE_LLVM_TSAN_LIBFFI'):
            with self.subTest(key=key):
                values[key] = 'y'
                with self.assertRaisesRegex(ValueError, 'NATIVE_LLVM_BUILD_SANITIZERS=n'):
                    mod.shell_assignments(state, {})
                self.assertIn("NATIVE_LLVM_BUILD_SANITIZERS='0'",
                              mod.shell_assignments(state, {key: '0'}))
                values[key] = mod.OPTION_BY_KEY[key].default

    def test_x86_family_link_is_opt_in_and_portable_plan_uses_x86_64(self):
        mod = load_module()
        self.assertEqual(mod.OPTION_BY_KEY['QEMU_X86_FAMILY_LINK'].default, 'n')
        values = mod.default_values()
        values['QEMU_X86_FAMILY_LINK'] = 'y'
        self.assertIn("QEMU_X86_FAMILY_LINK='1'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        if sys.platform == 'win32':
            return
        with tempfile.TemporaryDirectory() as td:
            env = os.environ.copy()
            env.update({
                'BUILD_DIR': str(pathlib.Path(td) / 'fresh'),
                'WHP_PORTABLE_PROBE_ONLY': '1',
                'BUILD_QEMU_SYSTEM_PPC': '0',
                'BUILD_QEMU_SYSTEM_I386': '1',
                'QEMU_X86_FAMILY_LINK': '1',
                'QEMU_HOST_PGO': 'off',
            })
            result = subprocess.run(
                [sys.executable, str(PORTABLE_BUILD_TOOL), 'qemu-system-i386'],
                text=True, capture_output=True, check=True, env=env,
            )
            self.assertIn('--target-list=x86_64-softmmu', result.stdout)
            self.assertNotIn('i386-softmmu', result.stdout)

    def test_x86_family_repeat_build_does_not_reject_own_symlink(self):
        mod = load_portable_build_module()
        if os.name == 'nt':
            self.skipTest('POSIX symlinks required')
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            backend = root / 'qemu-system-x86_64'
            backend.write_bytes(b'not executed by build-plan probe')
            (root / 'qemu-system-i386').symlink_to(backend.name)
            settings = {
                'QEMU_X86_FAMILY_LINK': 'y',
                'QEMU_HOST_PGO': 'off',
                'BUILD_QEMU_SYSTEM_PPC': 'n',
                'BUILD_QEMU_SYSTEM_I386': 'y',
            }
            with mock.patch.object(mod, 'resolved_values') as get_values, \
                 mock.patch.object(mod, 'resolve_build_dir', return_value=root), \
                 mock.patch.object(mod, 'host_is_macos', return_value=False):
                original = mod.load_config_module().default_values()
                original.update(settings)
                get_values.return_value = original
                plan = mod.build_plan(['qemu-system-i386'])
            self.assertTrue(
                any(arg == '--target-list=x86_64-softmmu' for arg in plan[2])
            )

    def test_dtc_and_meson_menu_settings_are_wired(self):
        mod = load_module()
        self.assertEqual(
            mod.OPTION_BY_KEY['QEMU_FDT_MODE'].choices,
            ('auto', 'system', 'internal', 'enabled', 'disabled'),
        )
        self.assertEqual(mod.OPTION_BY_KEY['WHP_MESON_PROVIDER'].choices,
                         ('venv', 'fork'))
        self.assertEqual(mod.OPTION_BY_KEY['WHP_DTC_FETCH_MISSING'].default, 'n')
        values = mod.default_values()
        self.assertEqual(values['QEMU_FDT_MODE'], 'auto')
        self.assertEqual(values['WHP_MESON_PROVIDER'], 'fork')
        self.assertEqual(values['WHP_DTC_FETCH_MISSING'], 'n')
        for mode in ('internal', 'system', 'enabled', 'disabled'):
            values['QEMU_FDT_MODE'] = mode
            with tempfile.TemporaryDirectory() as td:
                config_path = pathlib.Path(td) / '.whpconfig'
                mod.save_config(config_path, mod.ConfigState(values))
                self.assertEqual(mod.load_config(config_path).values['QEMU_FDT_MODE'],
                                 mode)
        values['QEMU_FDT_MODE'] = 'internal'
        values['WHP_MESON_PROVIDER'] = 'fork'
        values['WHP_DTC_FETCH_MISSING'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("QEMU_FDT_MODE='internal'", assignments)
        self.assertIn("WHP_MESON_PROVIDER='fork'", assignments)
        self.assertIn("WHP_DTC_FETCH_MISSING='1'", assignments)
        self.assertNotIn("QEMU_FDT_MODE=", mod.shell_assignments(
            mod.ConfigState(mod.default_values()), {}))
        with self.assertRaises(ValueError):
            mod.validate_value(mod.OPTION_BY_KEY['QEMU_FDT_MODE'], 'dtc')
        with self.assertRaises(ValueError):
            mod.validate_value(mod.OPTION_BY_KEY['WHP_MESON_PROVIDER'], 'system')

    def test_optional_warning_and_dtc_policies_preserve_explicit_auto(self):
        mod = load_module()
        for key, default in (('QEMU_WERROR', 'y'),
                             ('WHP_DTC_FETCH_MISSING', 'n')):
            option = mod.OPTION_BY_KEY[key]
            self.assertEqual(option.kind, 'choice')
            self.assertEqual(option.default, default)
            self.assertEqual(option.choices, ('auto', 'y', 'n'))
            for state, expected in (('auto', 'auto'), ('y', '1'), ('n', '0')):
                values = mod.default_values()
                values[key] = state
                with tempfile.TemporaryDirectory() as td:
                    path = pathlib.Path(td) / '.whpconfig'
                    mod.save_config(path, mod.ConfigState(values))
                    loaded = mod.load_config(path)
                    self.assertEqual(loaded.values[key], state)
                    self.assertIn(f"{key}='{expected}'",
                                  mod.shell_assignments(loaded, {}))
                    self.assertNotIn(f"{key}=",
                                     mod.shell_assignments(loaded, {key: '0'}))

    def test_managed_consumer_auto_policy(self):
        mod = load_module()
        schema = {
            row.split('|')[0]: row.split('|')
            for row in (CONFIG_DIR / 'menu-options.def').read_text().splitlines()
        }
        for key in ('BOOTSTRAP_GTK', 'BOOTSTRAP_PULSEAUDIO'):
            values = mod.default_values()
            self.assertEqual(values[key], 'n')
            self.assertEqual(mod.OPTION_BY_KEY[key].choices, ('auto', 'y', 'n'))
            self.assertEqual(schema[key][3:6], ['choice', 'n', 'auto,y,n'])
            values[key] = 'auto'
            mod.validate_combinations(values)
            self.assertIn(f"{key}='auto'", mod.shell_assignments(
                mod.ConfigState(values), {}))
            self.assertNotIn(f"{key}=", mod.shell_assignments(
                mod.ConfigState(values), {key: '0'}))

        configure = (ROOT / 'configure').read_text()
        start = configure.index('  whp_resolve_consumer_policy() {')
        end = configure.index('  whp_gtk_policy=$(', start)
        function = configure[start:end]
        for host in ('darwin', 'linux'):
            for prefix in ('', '/managed/glib'):
                for feature in ('enabled', 'disabled', 'auto'):
                    for policy in ('0', '1', 'auto'):
                        result = subprocess.check_output(
                            ['sh', '-c', function +
                             '\nhost_os="$1"; whp_glib_prefix="$2"; '
                             'whp_resolve_consumer_policy "$3" "$4"',
                             'test', host, prefix, policy, feature],
                            text=True).strip()
                        expected = (policy if policy != 'auto' else
                                    str(int(host == 'darwin' and bool(prefix)
                                            and feature == 'enabled')))
                        self.assertEqual(result, expected)

    def test_new_bootstrap_and_diagnostic_controls(self):
        mod = load_module()
        for key in ('BOOTSTRAP_GTK', 'BOOTSTRAP_PULSEAUDIO'):
            values = mod.default_values()
            self.assertEqual(values[key], 'n')
            values[key] = 'y'
            with self.assertRaisesRegex(ValueError, 'requires BOOTSTRAP_GLIB=y'):
                mod.validate_combinations(values)
            values['BOOTSTRAP_GLIB'] = 'y'
            values['WHP_CLANG_VERBOSE'] = 'y'
            values['NATIVE_LLVM_SHARED_TOOLCHAIN'] = 'y'
            values['NATIVE_LLVM_CRITICAL_PATH_TIMES'] = 'n'
            text = mod.shell_assignments(mod.ConfigState(values), {})
            self.assertIn(f"{key}='1'", text)
            self.assertIn("WHP_CLANG_VERBOSE='1'", text)
            self.assertIn("NATIVE_LLVM_SHARED_TOOLCHAIN='1'", text)
            self.assertIn("NATIVE_LLVM_CRITICAL_PATH_TIMES='0'", text)
            self.assertNotIn(f"{key}=", mod.shell_assignments(
                mod.ConfigState(values), {key: '0'}))

    def test_qemu_feature_menu_and_build_adapter_parity(self):
        mod = load_module()
        portable = load_portable_build_module()
        keys = (
            'QEMU_ENABLE_SDL',
            'QEMU_ENABLE_GETTEXT',
            'QEMU_ENABLE_CURSES',
            'QEMU_ENABLE_OPENGL',
            'QEMU_ENABLE_SDL_AUDIO',
            'QEMU_ENABLE_JACK',
            'QEMU_ENABLE_SLIRP',
            'QEMU_ENABLE_LIBUSB',
            'QEMU_ENABLE_CURL',
            'QEMU_ENABLE_VMDK',
            'QEMU_ENABLE_VHDX',
            'QEMU_ENABLE_DMG',
        )
        schema = {
            row.split('|')[0]: row.split('|')
            for row in (CONFIG_DIR / 'menu-options.def').read_text().splitlines()
            if row.startswith('QEMU_ENABLE_')
        }
        prepare = ROOT / 'scripts/whp-build/prepare-build.bash'
        common = ROOT / 'scripts/whp-build/common.bash'
        # Exercise the actual helper without invoking dependency bootstraps.
        body = prepare.read_text().split(
            'whp_add_qemu_feature_args()\n', 1
        )[1].split('\nwhp_prepare_configure_args()', 1)[0]
        script = (
            'set -eu\nsource "$1"\nconfigure_args=()\n'
            'whp_add_qemu_feature_args()\n' + body +
            '\nwhp_add_qemu_feature_args\nprintf "%s\\n" "${configure_args[@]}"\n'
        )
        for key in keys:
            option = mod.OPTION_BY_KEY[key]
            self.assertEqual(option.default,
                             'n' if key == 'QEMU_ENABLE_GETTEXT' else 'auto')
            self.assertEqual(option.choices, ('auto', 'y', 'n'))
            self.assertEqual(schema[key][1:],
                             [option.section, option.label, option.kind,
                              option.default, ','.join(option.choices), option.group])
        for state, meson_state, shell_state in (
            ('auto', 'auto', 'auto'), ('y', 'enabled', '1'),
            ('n', 'disabled', '0'),
        ):
            values = mod.default_values()
            values.update(dict.fromkeys(keys, state))
            assignments = mod.shell_assignments(mod.ConfigState(values), {})
            for key in keys:
                if state == 'auto' and key != 'QEMU_ENABLE_GETTEXT':
                    self.assertNotIn(f"{key}=", assignments)
                else:
                    self.assertIn(f"{key}='{shell_state}'", assignments)
                self.assertNotIn(f"{key}=", mod.shell_assignments(
                    mod.ConfigState(values), {key: '0'}))
            expected = [
                f"-D{key.removeprefix('QEMU_ENABLE_').lower()}={meson_state}"
                for key in keys
            ]
            self.assertEqual(portable.qemu_feature_configure_args(values), expected)
            env = dict(os.environ, **dict.fromkeys(keys, shell_state))
            result = subprocess.run(
                ['bash', '-c', script, 'feature-test', str(common)],
                env=env, text=True, capture_output=True, check=True,
            )
            self.assertEqual(result.stdout.splitlines(), expected)
        values = mod.default_values()
        self.assertIn('-Dgettext=disabled', portable.qemu_feature_configure_args(values))
        self.assertIn("QEMU_ENABLE_GETTEXT='0'", mod.shell_assignments(mod.ConfigState(values), {}))
        env = dict(os.environ, **dict.fromkeys(keys, 'auto'))
        env.pop('QEMU_ENABLE_GETTEXT')
        result = subprocess.run(
            ['bash', '-c', script, 'feature-test', str(common)],
            env=env, text=True, capture_output=True, check=True,
        )
        self.assertIn('-Dgettext=disabled', result.stdout.splitlines())
        env[keys[0]] = 'invalid'
        result = subprocess.run(
            ['bash', '-c', script, 'feature-test', str(common)],
            env=env, text=True, capture_output=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(keys[0], result.stderr)

    def test_native_llvm_automatic_diagnostic_options(self):
        mod = load_module()
        values = mod.default_values()
        for key, default in (
            ('NATIVE_LLVM_CRITICAL_PATH_TIMES', 'auto'),
            ('NATIVE_LLVM_ASAN_AUTO_DEBUG', 'n'),
        ):
            option = mod.OPTION_BY_KEY[key]
            self.assertEqual(option.default, default)
            self.assertEqual(option.choices, ('auto', 'y', 'n'))
            for choice, expected in (('auto', 'auto'), ('y', '1'), ('n', '0')):
                values[key] = choice
                values['BOOTSTRAP_NATIVE_LLVM'] = 'y'
                assignments = mod.shell_assignments(mod.ConfigState(values), {})
                if choice == 'auto' and default == 'auto':
                    self.assertNotIn(f"{key}=", assignments)
                else:
                    self.assertIn(f"{key}='{expected}'", assignments)
                self.assertNotIn(f"{key}=", mod.shell_assignments(
                    mod.ConfigState(values), {key: '0'}))

    def test_dependency_download_policy(self):
        mod = load_module()
        values = mod.default_values()
        self.assertEqual(values['QEMU_DOWNLOAD_DEPENDENCIES'], 'y')
        self.assertIn("QEMU_DOWNLOAD_DEPENDENCIES='1'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        values['QEMU_DOWNLOAD_DEPENDENCIES'] = 'n'
        self.assertIn("QEMU_DOWNLOAD_DEPENDENCIES='0'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        env = os.environ.copy()
        env['WHP_PORTABLE_PROBE_ONLY'] = '1'
        for value, expected, rejected in (
            ('1', '--enable-download', '--disable-download'),
            ('0', '--disable-download', '--enable-download'),
        ):
            env['QEMU_DOWNLOAD_DEPENDENCIES'] = value
            result = subprocess.run(
                [sys.executable, str(PORTABLE_BUILD_TOOL), 'qemu-system-i386'],
                text=True, capture_output=True, check=True, env=env,
            )
            self.assertIn(f'CONFIGURE_ARG={expected}', result.stdout)
            self.assertNotIn(f'CONFIGURE_ARG={rejected}', result.stdout)

    def test_configure_wrap_mode_tracks_download_policy(self):
        configure = (ROOT / 'configure').read_text(encoding='utf-8')
        block = configure.split(
            '  # Meson retains built-in options across reconfiguration.', 1
        )[1].split('  test "$default_feature"', 1)[0]
        # Execute the actual configure branch, without downloading anything.
        block = '\n' + block.split('\n', 1)[1]
        for policy, mode in (('disabled', 'nodownload'),
                             ('enabled', 'default')):
            result = subprocess.run(
                ['/bin/sh', '-c',
                 'meson_option_add() { printf "%s\\n" "$1"; }\n' + block],
                env={**os.environ, 'download': policy},
                text=True, capture_output=True, check=True,
            )
            self.assertEqual(result.stdout.strip(), f'--wrap-mode={mode}')

    def test_docs_dependency_group_selection(self):
        configure = (ROOT / 'configure').read_text(encoding='utf-8')
        block = configure.split('# Conditionally ensure Sphinx is installed.', 1)[1]
        block = block.split('# Probe for ninja', 1)[0]
        for docs, download, modern, expected in (
            ('enabled', 'enabled', 'yes', 'docs-modern'),
            ('enabled', 'enabled', 'no', 'docs'),
            ('enabled', 'disabled', 'yes', 'docs'),
            ('auto', 'enabled', 'yes', 'docs'),
            ('disabled', 'enabled', 'yes', ''),
        ):
            result = subprocess.run(
                ['/bin/sh', '-c',
                 'probe() { test "$modern" = yes; }\n'
                 'ensure() { for arg; do last=$arg; done; printf "%s\\n" "$last"; }\n'
                 + block],
                env={**os.environ, 'docs': docs, 'download': download,
                     'modern': modern, 'python': 'probe', 'mkvenv': 'ensure',
                     'mkvenv_online_flag': '--online', 'source_path': str(ROOT)},
                text=True, capture_output=True, check=True,
            )
            self.assertEqual(result.stdout.strip(), expected)

    def test_fork_meson_default_does_not_install_unrelated_venv_meson(self):
        configure = (ROOT / 'configure').read_text(encoding='utf-8')
        selector = 'case "${WHP_MESON_PROVIDER:-fork}" in'
        self.assertIn(selector, configure)
        self.assertNotIn('pythondeps.toml meson || exit 1',
                         configure.split(selector)[0])
        self.assertIn('  venv)\n', configure)
        self.assertLess(configure.index('mkvenv_online_flag=""'),
                        configure.index(selector))
        venv = configure.split(selector, 1)[1].split('  fork)', 1)[0]
        self.assertIn('$mkvenv ensuregroup $mkvenv_online_flag', venv)
        self.assertIn('  fork)\n', configure)
        self.assertIn('meson="$python $source_path/toolchains/meson/meson.py"', configure)
        stage = (ROOT / 'scripts/whp-build/configure.bash').read_text(encoding='utf-8')
        self.assertIn('WHP_MESON_GITLINK=%s', stage)
        self.assertIn('whp_configure_meson_identity', stage)

    def test_portable_dtc_fdt_probe_matches_menu(self):
        env = os.environ.copy()
        env.update({
            'WHP_PORTABLE_PROBE_ONLY': '1',
            'BUILD_QEMU_SYSTEM_PPC': '0',
            'BUILD_QEMU_SYSTEM_I386': '1',
            'QEMU_FDT_MODE': 'internal',
            'WHP_MESON_PROVIDER': 'fork',
            'WHP_DTC_FETCH_MISSING': '1',
        })
        result = subprocess.run(
            [sys.executable, str(PORTABLE_BUILD_TOOL), 'qemu-system-i386'],
            text=True, capture_output=True, check=True, env=env,
        )
        self.assertIn('CONFIGURE_ARG=-Dfdt=internal', result.stdout)
        env['QEMU_FDT_MODE'] = 'auto'
        result = subprocess.run(
            [sys.executable, str(PORTABLE_BUILD_TOOL), 'qemu-system-i386'],
            text=True, capture_output=True, check=True, env=env,
        )
        self.assertNotIn('CONFIGURE_ARG=-Dfdt=', result.stdout)

    def test_lto_mode_menu_shell_and_save_roundtrip(self):
        mod = load_module()
        option = mod.OPTION_BY_KEY['QEMU_HOST_LTO_MODE']
        self.assertEqual(option.kind, 'choice')
        self.assertEqual(option.choices, ('auto', 'thin', 'full'))
        values = mod.default_values()
        values['QEMU_HOST_LTO_MODE'] = 'thin'
        self.assertIn("QEMU_HOST_LTO_MODE='thin'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(mod.render_config(mod.ConfigState(values)),
                            encoding='utf-8')
            self.assertEqual(mod.load_config(path).values['QEMU_HOST_LTO_MODE'],
                             'thin')
        with self.assertRaises(ValueError):
            mod.validate_value(option, 'invalid')

    def test_test_compilation_policy(self):
        mod = load_module()
        values = mod.default_values()
        self.assertEqual(values['BUILD_QEMU_TESTS'], 'y')
        self.assertIn("BUILD_QEMU_TESTS='1'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        values['BUILD_QEMU_TESTS'] = 'n'
        visible = {option.key for option in mod.visible_options(values)}
        self.assertNotIn('RUN_TESTS', visible)
        self.assertNotIn('QEMU_TEST_SCOPE', visible)
        self.assertEqual(values['RUN_TESTS'], 'y')
        self.assertIn("BUILD_QEMU_TESTS='0'",
                      mod.shell_assignments(mod.ConfigState(values), {}))

        # Exercise the Bash adapter's actual option-mapping block.
        prepare = (ROOT / 'scripts/whp-build/prepare-build.bash').read_text()
        block = prepare.split('    case "${BUILD_QEMU_TESTS:-1}" in', 1)[1]
        block = 'case "${BUILD_QEMU_TESTS:-1}" in' + block.split('    esac', 1)[0] + 'esac'
        env = dict(os.environ, WHP_PORTABLE_PROBE_ONLY='1')
        for value, expected, rejected in (
            ('0', '--disable-tests', '--enable-tests'),
            ('1', '--enable-tests', '--disable-tests'),
        ):
            env['BUILD_QEMU_TESTS'] = value
            result = subprocess.run(
                ['bash', '-c', 'configure_args=()\n' + block +
                 '\nprintf "%s\\n" "${configure_args[@]}"'],
                env=env, text=True, capture_output=True, check=True,
            )
            self.assertEqual(result.stdout.strip(), expected)
            result = subprocess.run(
                [sys.executable, str(PORTABLE_BUILD_TOOL), 'qemu-system-i386'],
                text=True, capture_output=True, check=True, env=env,
            )
            self.assertIn(f'CONFIGURE_ARG={expected}', result.stdout)
            self.assertNotIn(f'CONFIGURE_ARG={rejected}', result.stdout)

    def test_run_tests_is_user_controlled_build_behavior(self):
        mod = load_module()
        option = mod.OPTION_BY_KEY['RUN_TESTS']
        scope = mod.OPTION_BY_KEY['QEMU_TEST_SCOPE']
        self.assertEqual(option.section, 'Build behavior')
        self.assertEqual(option.label, 'Run tests after build')
        self.assertEqual(option.kind, 'bool')
        self.assertEqual(option.default, 'y')
        self.assertEqual(scope.kind, 'choice')
        self.assertEqual(scope.default, 'changed')
        self.assertEqual(scope.choices, ('changed', 'full'))

        values = mod.default_values()
        self.assertEqual(values['RUN_TESTS'], 'y')
        self.assertEqual(values['QEMU_TEST_SCOPE'], 'changed')
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("RUN_TESTS='1'", assignments)
        self.assertIn("QEMU_TEST_SCOPE='changed'", assignments)

        values['RUN_TESTS'] = 'n'
        values['QEMU_TEST_SCOPE'] = 'full'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("RUN_TESTS='0'", assignments)
        self.assertIn("QEMU_TEST_SCOPE='full'", assignments)

    def test_portable_test_runner_uses_qemu_make_check(self):
        mod = load_portable_build_module()
        with tempfile.TemporaryDirectory() as td:
            td_path = pathlib.Path(td)
            build_dir = td_path / 'build'
            log = td_path / 'make.log'
            fake_make = td_path / 'gmake'
            fake_make.write_text(
                '#!/bin/sh\n'
                'if [ "${1:-}" = "--version" ]; then\n'
                '  echo "GNU Make 4.4"\n'
                '  exit 0\n'
                'fi\n'
                'printf "%s\\n" "$*" >> "$WHP_TEST_RUNNER_LOG"\n',
                encoding='utf-8',
            )
            fake_make.chmod(0o755)
            with mock.patch.dict(
                os.environ,
                {'MAKE_CMD': str(fake_make), 'WHP_TEST_RUNNER_LOG': str(log)},
                clear=False,
            ):
                mod.run_qemu_tests(build_dir, '3')
            self.assertEqual(
                log.read_text(encoding='utf-8').strip(),
                f'-C {build_dir} -j3 check',
            )

    def test_boolean_defaults_are_valid_and_install_is_opt_in(self):
        mod = load_module()
        values = mod.default_values()
        for option in mod.OPTIONS:
            if option.kind == 'bool':
                self.assertIn(option.default, ('y', 'n'), option.key)
                self.assertEqual(values[option.key], option.default, option.key)
        self.assertEqual(values['INSTALL_AFTER_BUILD'], 'n')
        self.assertEqual(values['INSTALL_RUNTIME_BASH'], 'n')

    def test_output_defaults_select_img_i386_and_ppc(self):
        mod = load_module()
        values = mod.default_values()
        self.assertEqual(values['BUILD_QEMU_IMG'], 'y')
        self.assertEqual(values['BUILD_QEMU_SYSTEM_I386'], 'auto')
        self.assertEqual(values['BUILD_QEMU_SYSTEM_PPC'], 'auto')

        assignments = mod.shell_assignments(
            mod.ConfigState(values),
            {},
        )
        self.assertIn("BUILD_QEMU_IMG='1'", assignments)
        self.assertIn("BUILD_QEMU_SYSTEM_I386='auto'", assignments)
        self.assertIn("BUILD_QEMU_SYSTEM_PPC='auto'", assignments)
        self.assertNotIn('QEMU_TARGET_LIST=', assignments)

    def test_powerpcle_toolchain_menu(self):
        mod = load_module()
        values = mod.default_values()
        key = 'BOOTSTRAP_POWERPCLE_TOOLCHAIN'
        option = mod.OPTION_BY_KEY[key]
        self.assertEqual(option.default, 'n')
        self.assertEqual(option.kind, 'bool')
        self.assertIn("BOOTSTRAP_POWERPCLE_TOOLCHAIN='0'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        values[key] = 'y'
        self.assertIn("BOOTSTRAP_POWERPCLE_TOOLCHAIN='1'",
                      mod.shell_assignments(mod.ConfigState(values), {}))
        self.assertEqual(values['POWERPC_TOOLCHAIN_TARGET'], 'auto')
        self.assertNotIn('powerpcle-none-elf',
                         mod.OPTION_BY_KEY['POWERPC_TOOLCHAIN_TARGET'].choices)
        schema = next(row.split('|') for row in
                      (CONFIG_DIR / 'menu-options.def').read_text().splitlines()
                      if row.startswith(key + '|'))
        self.assertEqual(schema[1:],
                         [option.section, option.label, option.kind,
                          option.default, '', option.group])

    def test_seabios_gnu_toolchain_menu(self):
        mod = load_module()
        values = mod.default_values()
        schema = {
            row.split('|')[0]: row.split('|')
            for row in (CONFIG_DIR / 'menu-options.def').read_text().splitlines()
        }
        keys = ('BOOTSTRAP_I386_GNU_TOOLCHAIN', 'I386_GNU_TOOLCHAIN_TARGET',
                'BOOTSTRAP_I386_TOOLCHAIN')
        for key in keys:
            option = mod.OPTION_BY_KEY[key]
            self.assertEqual(option.group, 'x86 cross-toolchain (SeaBIOS)')
            self.assertEqual(schema[key][1:],
                             [option.section, option.label, option.kind,
                              option.default, ','.join(option.choices), option.group])
        self.assertEqual(values[keys[0]], 'n')
        self.assertEqual(values[keys[1]], 'i386-none-elf')
        self.assertEqual(values[keys[2]], 'auto')
        self.assertEqual(mod.OPTION_BY_KEY[keys[1]].choices,
                         ('i386-none-elf', 'i486-none-elf',
                          'i586-none-elf', 'i686-none-elf'))
        values[keys[0]] = 'y'
        values[keys[1]] = 'i586-none-elf'
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            mod.save_config(path, mod.ConfigState(values))
            state = mod.load_config(path)
            assignments = mod.shell_assignments(state, {})
            self.assertIn("BOOTSTRAP_I386_GNU_TOOLCHAIN='1'", assignments)
            self.assertIn("I386_GNU_TOOLCHAIN_TARGET='i586-none-elf'", assignments)
            self.assertIn("POWERPC_TOOLCHAIN_COMPILER='gcc'", assignments)
            dump = subprocess.check_output(
                ['sh', str(CONFIG_DIR / 'menuconfig.sh'), str(path), '--dump'],
                text=True)
            self.assertIn('x86 cross-toolchain (SeaBIOS)', dump)
            self.assertIn('I386_GNU_TOOLCHAIN_TARGET', dump)
            for key, value in (('BOOTSTRAP_I386_TOOLCHAIN', '1'),
                               ('BUILD_SEABIOS', '0'),
                               ('SEABIOS_PROVIDER', 'github')):
                with self.assertRaisesRegex(ValueError, 'SeaBIOS'):
                    mod.shell_assignments(state, {key: value})
            assignments = mod.shell_assignments(
                state, {'BOOTSTRAP_I386_GNU_TOOLCHAIN': '0',
                        'BOOTSTRAP_I386_TOOLCHAIN': '1'})
            self.assertNotIn('BOOTSTRAP_I386_GNU_TOOLCHAIN=', assignments)
            with self.assertRaisesRegex(ValueError, 'I386_GNU_TOOLCHAIN_TARGET'):
                mod.shell_assignments(state, {'I386_GNU_TOOLCHAIN_TARGET': 'x86_64-none-elf'})

    def test_powerpc_toolchain_menu(self):
        mod = load_module()
        values = mod.default_values()
        schema = {
            row.split('|')[0]: row.split('|')
            for row in (CONFIG_DIR / 'menu-options.def').read_text().splitlines()
            if row.startswith(('POWERPC_TOOLCHAIN_', 'BOOTSTRAP_POWERPC_TOOLCHAIN|'))
        }
        keys = ('BOOTSTRAP_POWERPC_TOOLCHAIN', 'POWERPC_TOOLCHAIN_COMPILER',
                'POWERPC_TOOLCHAIN_TARGET', 'POWERPC_TOOLCHAIN_SOURCE_MODE')
        for key in keys:
            option = mod.OPTION_BY_KEY[key]
            self.assertEqual(option.group, 'PowerPC cross-toolchain (OpenBIOS)')
            self.assertEqual(schema[key][1:],
                             [option.section, option.label, option.kind,
                              option.default, ','.join(option.choices), option.group])
        self.assertEqual(values['POWERPC_TOOLCHAIN_COMPILER'], 'gcc')
        self.assertEqual(values['POWERPC_TOOLCHAIN_SOURCE_MODE'], 'fork')
        self.assertEqual(values['POWERPC_TOOLCHAIN_TARGET'], 'auto')
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("POWERPC_TOOLCHAIN_COMPILER='gcc'", assignments)
        self.assertIn("POWERPC_TOOLCHAIN_SOURCE_MODE='fork'", assignments)
        self.assertNotIn('POWERPC_TOOLCHAIN_TARGET=', assignments)
        values['POWERPC_TOOLCHAIN_TARGET'] = 'powerpc-none-elf'
        values['BOOTSTRAP_POWERPC_TOOLCHAIN'] = 'y'
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            mod.save_config(path, mod.ConfigState(values))
            values = mod.load_config(path).values
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("POWERPC_TOOLCHAIN_TARGET='powerpc-none-elf'", assignments)
        self.assertIn("BOOTSTRAP_POWERPC_TOOLCHAIN='1'", assignments)
        with self.assertRaisesRegex(ValueError, 'LLVM firmware lane'):
            mod.shell_assignments(mod.ConfigState(values),
                                  {'POWERPC_TOOLCHAIN_COMPILER': 'clang'})
        assignments = mod.shell_assignments(
            mod.ConfigState(values),
            {'POWERPC_TOOLCHAIN_COMPILER': 'clang',
             'POWERPC_TOOLCHAIN_TARGET': 'powerpc-elf'})
        self.assertNotIn('POWERPC_TOOLCHAIN_COMPILER=', assignments)
        self.assertNotIn('POWERPC_TOOLCHAIN_TARGET=', assignments)
        for mode in ('release', 'git'):
            values['POWERPC_TOOLCHAIN_SOURCE_MODE'] = mode
            self.assertIn(f"POWERPC_TOOLCHAIN_SOURCE_MODE='{mode}'",
                          mod.shell_assignments(mod.ConfigState(values), {}))

    def test_auto_optional_defaults_are_not_forced_into_shell(self):
        mod = load_module()
        assignments = mod.shell_assignments(mod.ConfigState(mod.default_values()), {})
        for key in (
            'QEMU_HOST_LTO',
            'QEMU_HOST_LTO_MODE',
            'QEMU_HOST_MODULES',
            'BOOTSTRAP_SDL',
            'MACOS_ENABLE_COCOA',
            'MACOS_ENABLE_COREAUDIO',
            'MACOS_ENABLE_GTK',
            'MACOS_ENABLE_PA',
            'BUILD_OPENBIOS',
            'BOOTSTRAP_POWERPC_TOOLCHAIN',
            'PREFIX',
        ):
            self.assertNotIn(f'{key}=', assignments)
        self.assertIn("BOOTSTRAP_WIN9X_TOOLCHAIN='0'", assignments)
        self.assertIn("INSTALL_AFTER_BUILD='0'", assignments)


    def test_saved_qemu_abi_is_independent_of_llvm_and_reaches_launcher(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text('WHP_CONFIG_VERSION=3\nWHP_MACOS_ARCH=arm64e\nNATIVE_LLVM_MACOS_ARCH=arm64\n')
            state = mod.load_config(path)
            self.assertEqual(state.values.get('WHP_MACOS_ARCH'), 'arm64e')
            self.assertIn('WHP_MACOS_ARCH', {o.key for o in mod.visible_options(state.values)})
            assignments = mod.shell_assignments(state, {})
            self.assertIn("WHP_MACOS_ARCH='arm64e'", assignments)
            self.assertIn("NATIVE_LLVM_MACOS_ARCH='arm64'", assignments)
            override = mod.shell_assignments(state, {'WHP_MACOS_ARCH': 'arm64'})
            self.assertNotIn('WHP_MACOS_ARCH=', override)

    def test_portable_runner_rejects_saved_qemu_abi(self):
        portable = load_portable_build_module()
        with tempfile.TemporaryDirectory() as td:
            portable.USER_CONFIG = pathlib.Path(td) / '.whpconfig'
            portable.USER_CONFIG.write_text('WHP_CONFIG_VERSION=3\nWHP_MACOS_ARCH=arm64e\n')
            with mock.patch.dict(os.environ, {'WHP_HOST_KERNEL': 'Darwin'}, clear=True):
                with self.assertRaisesRegex(RuntimeError, 'arm64e requires the macOS Bash'):
                    portable.build_plan(['qemu-img'])

    def test_native_llvm_preferences_are_scoped_and_preserved(self):
        mod = load_module()
        values = mod.default_values()
        original = {key: values[key] for key in mod.NATIVE_LLVM_DETAIL_KEYS}
        self.assertEqual(values['BOOTSTRAP_NATIVE_LLVM'], 'n')
        self.assertFalse(
            set(original).intersection(option.key for option in mod.visible_options(values))
        )
        values['NATIVE_LLVM_CXX_STANDARD'] = '26'
        values['NATIVE_LLVM_MACOS_ARCH'] = 'arm64e'
        values['NATIVE_LLVM_LINK_JOBS'] = '3'
        values['NATIVE_LLVM_PCH'] = 'y'
        modified = {key: values[key] for key in original}
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            mod.save_config(path, mod.ConfigState(values))
            loaded = mod.load_config(path)
            self.assertEqual(
                {key: loaded.values[key] for key in modified}, modified
            )
            loaded.values['BOOTSTRAP_NATIVE_LLVM'] = 'y'
            self.assertTrue(
                set(mod.NATIVE_LLVM_DETAIL_KEYS).issubset(
                    option.key for option in mod.visible_options(loaded.values)
                )
            )
            mod.save_config(path, loaded)
            self.assertEqual(
                {key: mod.load_config(path).values[key] for key in modified},
                modified,
            )
        values['BOOTSTRAP_NATIVE_LLVM'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("NATIVE_LLVM_MACOS_ARCH='arm64e'", assignments)
        self.assertIn("NATIVE_LLVM_CXX_STANDARD='26'", assignments)
        self.assertIn("NATIVE_LLVM_PCH='1'", assignments)
        self.assertIn("NATIVE_LLVM_LINK_JOBS='3'", assignments)

    def test_native_llvm_tri_state_exports_and_auto_inheritance(self):
        mod = load_module()
        values = mod.default_values()
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        for key in (
            'NATIVE_LLVM_MACOS_ARCH',
            'NATIVE_LLVM_PCH',
            'NATIVE_LLVM_ENABLE_LLDB',
            'NATIVE_LLVM_VALIDATE_ASAN',
            'NATIVE_LLVM_LINK_JOBS',
            'NATIVE_LLVM_COMPILE_JOBS',
            'NATIVE_LLVM_TABLEGEN_JOBS',
        ):
            self.assertNotIn(f'{key}=', assignments)

        values.update({
            'BOOTSTRAP_NATIVE_LLVM': 'y',
            'NATIVE_LLVM_ENABLE_LLDB': 'y',
            'NATIVE_LLVM_VALIDATE_ASAN': 'n',
            'NATIVE_LLVM_COMPILE_JOBS': '4',
            'NATIVE_LLVM_TABLEGEN_JOBS': '0',
        })
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("NATIVE_LLVM_ENABLE_LLDB='1'", assignments)
        self.assertIn("NATIVE_LLVM_VALIDATE_ASAN='0'", assignments)
        self.assertIn("NATIVE_LLVM_COMPILE_JOBS='4'", assignments)
        self.assertIn("NATIVE_LLVM_TABLEGEN_JOBS='0'", assignments)

    def test_native_llvm_job_pool_values_are_checked_before_export(self):
        mod = load_module()
        cases = {
            'NATIVE_LLVM_LINK_JOBS': ('0', '-1', '01', 'abc', '1.5'),
            'NATIVE_LLVM_COMPILE_JOBS': ('-1', '01', '1.5', 'unlimited'),
            'NATIVE_LLVM_TABLEGEN_JOBS': ('-1', '01', '1.5', 'unlimited'),
        }
        values = mod.default_values()
        for key in mod.LLVM_JOB_KEYS:
            self.assertEqual(mod.OPTION_BY_KEY[key].default, 'auto')
            for value in ('auto', '1', '12'):
                mod.validate_value(mod.OPTION_BY_KEY[key], value)
            if key != 'NATIVE_LLVM_LINK_JOBS':
                mod.validate_value(mod.OPTION_BY_KEY[key], '0')
            for bad in cases[key]:
                with self.subTest(key=key, value=bad):
                    with self.assertRaises(ValueError):
                        mod.validate_value(mod.OPTION_BY_KEY[key], bad)
                    values[key] = bad
                    with self.assertRaises(ValueError):
                        mod.render_config(mod.ConfigState(values))
                    values[key] = 'auto'

    def test_native_llvm_replay_requirements_are_checked_only_if_enabled(self):
        mod = load_module()
        for incompatible, diagnostic in (
            ({'NATIVE_LLVM_ENABLE_LLDB': 'n'}, 'NATIVE_LLVM_ENABLE_LLDB'),
            ({'NATIVE_LLVM_VALIDATE_ASAN': 'n'}, 'NATIVE_LLVM_VALIDATE_ASAN'),
        ):
            values = mod.default_values()
            values.update(incompatible)
            values['NATIVE_LLVM_ASAN_AUTO_DEBUG'] = 'y'
            mod.validate_combinations(values)
            values['BOOTSTRAP_NATIVE_LLVM'] = 'y'
            with tempfile.TemporaryDirectory() as td:
                path = pathlib.Path(td) / '.whpconfig'
                path.write_text('old profile\n', encoding='utf-8')
                with self.assertRaisesRegex(ValueError, diagnostic):
                    mod.save_config(path, mod.ConfigState(values))
                self.assertEqual(path.read_text(encoding='utf-8'), 'old profile\n')
            with self.assertRaisesRegex(ValueError, diagnostic):
                mod.shell_assignments(mod.ConfigState(values), {})
            # Per-invocation overrides can repair the saved mismatch.
            key = next(iter(incompatible))
            assignments = mod.shell_assignments(
                mod.ConfigState(values), {key: '1'}
            )
            self.assertNotIn(f'{key}=', assignments)

    def test_make_bootstrap_is_tristate_host_policy(self):
        mod = load_module()
        option = mod.OPTION_BY_KEY['BOOTSTRAP_MAKE']
        self.assertEqual(option.section, 'Host features')
        self.assertEqual(option.label, 'Bootstrap/use WHP GNU Make')
        self.assertEqual(option.kind, 'choice')
        self.assertEqual(option.default, 'auto')
        self.assertEqual(option.choices, ('auto', 'y', 'n'))

        values = mod.default_values()
        values['BOOTSTRAP_MAKE'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BOOTSTRAP_MAKE='1'", assignments)

    def test_sdl_bootstrap_is_tristate_host_policy(self):
        mod = load_module()
        option = mod.OPTION_BY_KEY['BOOTSTRAP_SDL']
        self.assertEqual(option.section, 'Host features')
        self.assertEqual(option.label, 'Bootstrap/use WHP SDL3')
        self.assertEqual(option.kind, 'choice')
        self.assertEqual(option.default, 'auto')
        self.assertEqual(option.choices, ('auto', 'y', 'n'))

        values = mod.default_values()
        values['BOOTSTRAP_SDL'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BOOTSTRAP_SDL='1'", assignments)

    def test_zlib_bootstrap_is_tristate_host_policy(self):
        mod = load_module()
        option = mod.OPTION_BY_KEY['BOOTSTRAP_ZLIB']
        self.assertEqual(option.section, 'Host features')
        self.assertEqual(option.label, 'Bootstrap/use WHP zlib')
        self.assertEqual(option.kind, 'choice')
        self.assertEqual(option.default, 'auto')
        self.assertEqual(option.choices, ('auto', 'y', 'n'))

        values = mod.default_values()
        values['BOOTSTRAP_ZLIB'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BOOTSTRAP_ZLIB='1'", assignments)

    def test_win9x_cross_tools_are_separate_and_opt_in(self):
        mod = load_module()
        option = mod.OPTION_BY_KEY['BOOTSTRAP_WIN9X_TOOLCHAIN']
        self.assertEqual(option.section, 'Windows 9x cross-tools')
        self.assertEqual(option.label, 'Bootstrap i386-pc-win9x LLVM toolchain')
        self.assertEqual(option.kind, 'bool')
        self.assertEqual(option.default, 'n')
        self.assertNotEqual(option.section, 'Firmware')
        self.assertIn('Windows 9x cross-tools', [section for section, _ in mod.sections()])

        values = mod.default_values()
        values['BOOTSTRAP_WIN9X_TOOLCHAIN'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BOOTSTRAP_WIN9X_TOOLCHAIN='1'", assignments)

    def test_device_selection_is_exported_without_boolean_reencoding(self):
        mod = load_module()
        values = mod.default_values()
        values['CONFIG_MAC_OLDWORLD'] = 'n'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("CONFIG_MAC_NEWWORLD='y'", assignments)
        self.assertIn("CONFIG_MAC_OLDWORLD='n'", assignments)

    def test_menu_uses_output_toggles_instead_of_a_raw_target_list(self):
        mod = load_module()
        self.assertNotIn('QEMU_TARGET_LIST', mod.OPTION_BY_KEY)
        self.assertNotIn('Build targets', [section for section, _ in mod.sections()])

    def test_host_feature_labels_are_platform_neutral(self):
        mod = load_module()
        labels = {option.key: option.label for option in mod.OPTIONS}
        self.assertEqual(labels['MACOS_ENABLE_COCOA'], 'Cocoa')
        self.assertEqual(labels['MACOS_ENABLE_COREAUDIO'], 'CoreAudio')
        self.assertEqual(labels['MACOS_ENABLE_GTK'], 'GTK')
        self.assertEqual(labels['MACOS_ENABLE_PA'], 'PulseAudio')

    def test_version_one_config_migrates_without_losing_explicit_values(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=1\n'
                'BUILD_OPENBIOS=y\n'
                'MACOS_ENABLE_GTK=n\n'
                'INSTALL=y\n',
                encoding='utf-8',
            )
            loaded = mod.load_config(path)
            self.assertEqual(loaded.values['BUILD_OPENBIOS'], 'y')
            self.assertEqual(loaded.values['MACOS_ENABLE_GTK'], 'n')
            self.assertEqual(loaded.values['INSTALL_AFTER_BUILD'], 'y')
            self.assertEqual(loaded.values['MACOS_ENABLE_PA'], 'auto')
            self.assertEqual(loaded.values['BOOTSTRAP_WIN9X_TOOLCHAIN'], 'n')

    def test_legacy_target_list_migrates_to_output_toggles(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=1\n'
                'QEMU_TARGET_LIST=i386-softmmu\n',
                encoding='utf-8',
            )
            loaded = mod.load_config(path)
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_I386'], 'y')
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_PPC'], 'n')
            self.assertNotIn('QEMU_TARGET_LIST', loaded.unknown)
            self.assertNotIn('QEMU_TARGET_LIST=', mod.render_config(loaded))

    def test_explicit_output_toggles_override_legacy_target_list(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=1\n'
                'QEMU_TARGET_LIST=ppc-softmmu\n'
                'BUILD_QEMU_SYSTEM_I386=y\n'
                'BUILD_QEMU_SYSTEM_PPC=n\n',
                encoding='utf-8',
            )
            loaded = mod.load_config(path)
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_I386'], 'y')
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_PPC'], 'n')

    def test_load_preserves_unknown_entries_but_does_not_apply_them(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text('WHP_CONFIG_VERSION=2\nBUILD_OPENBIOS=n\nFUTURE_SETTING=keep-me\n', encoding='utf-8')
            loaded = mod.load_config(path)
            self.assertEqual(loaded.values['BUILD_OPENBIOS'], 'n')
            self.assertEqual(loaded.unknown['FUTURE_SETTING'], 'keep-me')

    def test_shell_output_maps_portable_values_and_respects_environment_override(self):
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=2\n'
                'PREFIX=/opt/whp-qemu\n'
                'MACOS_ENABLE_COCOA=n\n'
                'MACOS_ENABLE_COREAUDIO=n\n'
                'BUILD_OPENBIOS=n\n'
                'BOOTSTRAP_WIN9X_TOOLCHAIN=y\n'
                'QEMU_HOST_LTO=y\n'
                'WHP_INCREMENTAL_BUILD=n\n',
                encoding='utf-8',
            )
            env = os.environ.copy()
            env['BUILD_OPENBIOS'] = '1'
            result = subprocess.run(
                ['python3', str(CONFIG_TOOL), '--shell', str(path)],
                text=True, capture_output=True, check=True, env=env,
            )
            self.assertNotIn('BUILD_OPENBIOS=', result.stdout)
            self.assertIn("PREFIX='/opt/whp-qemu'", result.stdout)
            self.assertIn("MACOS_ENABLE_COCOA='0'", result.stdout)
            self.assertIn("MACOS_ENABLE_COREAUDIO='0'", result.stdout)
            self.assertIn("BOOTSTRAP_WIN9X_TOOLCHAIN='1'", result.stdout)
            self.assertIn("QEMU_HOST_LTO='1'", result.stdout)
            self.assertIn("WHP_INCREMENTAL_BUILD='0'", result.stdout)

    def test_directory_roles_are_independent(self):
        mod = load_portable_build_module()
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td).resolve()
            source = root / 'source'
            build = source / 'build'
            prefix = root / 'install with spaces'
            source.mkdir()
            with mock.patch.object(mod, 'ROOT', source), \
                 mock.patch.dict(os.environ, {'BUILD_DIR': 'build'}, clear=True):
                self.assertEqual(mod.resolve_build_dir(), build)
                self.assertEqual(mod.resolve_prefix(build, str(prefix)), prefix)
                self.assertEqual(mod.resolve_prefix(build, 'auto'), build / 'install')
                for invalid in (source, build, pathlib.Path('relative')):
                    with self.subTest(prefix=invalid), self.assertRaises(ValueError):
                        mod.resolve_prefix(build, str(invalid))
                with mock.patch.dict(os.environ, {'BUILD_DIR': str(source)}):
                    with self.assertRaises(ValueError):
                        mod.resolve_build_dir()
                with mock.patch.dict(os.environ, {'BUILD_DIR': str(root)}):
                    with self.assertRaises(ValueError):
                        mod.resolve_build_dir()

    def test_managed_prefix_rejects_staging_but_normal_install_allows_it(self):
        mod = load_portable_build_module()
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td).resolve()
            build = root / 'build'
            prefix = root / 'install'
            with mock.patch.dict(os.environ, {'DESTDIR': str(root / 'stage')}):
                self.assertEqual(mod.resolve_prefix(build, str(prefix)), prefix)
                with self.assertRaisesRegex(ValueError, 'DESTDIR'):
                    mod.resolve_prefix(build, str(prefix), managed=True)

    def test_prefix_allows_spaces_and_remains_shell_quoted(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=2\nPREFIX=C:/Program Files/WHP QEMU\n',
                encoding='utf-8',
            )
            loaded = mod.load_config(path)
            self.assertEqual(loaded.values['PREFIX'], 'C:/Program Files/WHP QEMU')
            assignments = mod.shell_assignments(loaded, {})
            self.assertIn("PREFIX='C:/Program Files/WHP QEMU'", assignments)

    def test_auto_value_is_not_exported(self):
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=2\nQEMU_HOST_LTO=auto\nPREFIX=auto\nBUILD_OPENBIOS=auto\n',
                encoding='utf-8',
            )
            result = subprocess.run(
                ['python3', str(CONFIG_TOOL), '--shell', str(path)],
                text=True, capture_output=True, check=True, env={},
            )
            self.assertNotIn('QEMU_HOST_LTO=', result.stdout)
            self.assertNotIn('PREFIX=', result.stdout)
            self.assertNotIn('BUILD_OPENBIOS=', result.stdout)

    def test_device_config_keeps_repository_defaults_before_user_overrides(self):
        mod = load_module()
        values = mod.default_values()
        base = '# repository defaults\nCONFIG_TEST_DEVICES=n\n'
        text = mod.render_ppc_device_config(values, base)
        self.assertTrue(text.startswith(base))
        self.assertLess(text.index('CONFIG_TEST_DEVICES=n'), text.index('CONFIG_MAC_NEWWORLD=y'))

    def test_device_config_replaces_conflicting_repository_machine_assignments(self):
        mod = load_module()
        values = mod.default_values()
        base = 'CONFIG_MAC_NEWWORLD=n\nCONFIG_MAC_OLDWORLD=n\nCONFIG_TEST_DEVICES=n\n'
        text = mod.render_ppc_device_config(values, base)
        self.assertEqual(text.count('CONFIG_MAC_NEWWORLD='), 1)
        self.assertEqual(text.count('CONFIG_MAC_OLDWORLD='), 1)
        self.assertIn('CONFIG_MAC_NEWWORLD=y', text)
        self.assertIn('CONFIG_MAC_OLDWORLD=y', text)
        self.assertIn('CONFIG_TEST_DEVICES=n', text)

    def test_device_config_contains_ppc_machine_overrides(self):
        mod = load_module()
        values = mod.default_values()
        values['CONFIG_MAC_NEWWORLD'] = 'n'
        text = mod.render_ppc_device_config(values, '')
        self.assertIn('CONFIG_MAC_NEWWORLD=n', text)
        self.assertIn('CONFIG_MAC_OLDWORLD=y', text)

    def test_menu_bool_and_choice_cycles(self):
        mod = load_menu_module()
        self.assertEqual(mod.cycle_value('bool', 'y', ()), 'n')
        self.assertEqual(mod.cycle_value('bool', 'n', ()), 'y')
        choices = ('auto', 'y', 'n')
        self.assertEqual(mod.cycle_value('choice', 'auto', choices), 'y')
        self.assertEqual(mod.cycle_value('choice', 'n', choices), 'auto')

    def test_menu_display_values(self):
        mod = load_menu_module()
        self.assertEqual(mod.display_value('bool', 'y'), '[*]')
        self.assertEqual(mod.display_value('bool', 'n'), '[ ]')
        self.assertEqual(mod.display_value('choice', 'auto'), '<auto>')

    def test_conflicting_menu_settings_are_rejected_before_saving_or_exporting(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text('original configuration\n', encoding='utf-8')
            for invalid, diagnostic in (
                ({'QEMU_TSAN': 'y', 'QEMU_ASAN': 'y'}, 'QEMU_TSAN=y'),
                ({'QEMU_TSAN': 'y', 'QEMU_UBSAN': 'y'}, 'QEMU_TSAN=y'),
                ({'QEMU_HOST_LTO': 'n', 'QEMU_HOST_LTO_MODE': 'thin'},
                 'QEMU_HOST_LTO_MODE=thin'),
                ({'QEMU_HOST_LTO': 'n', 'QEMU_HOST_LTO_MODE': 'full'},
                 'QEMU_HOST_LTO_MODE=full'),
            ):
                values = mod.default_values()
                values.update(invalid)
                state = mod.ConfigState(values)
                with self.subTest(invalid=invalid):
                    with self.assertRaisesRegex(ValueError, diagnostic):
                        mod.save_config(path, state)
                    self.assertEqual(path.read_text(encoding='utf-8'),
                                     'original configuration\n')
                    with self.assertRaisesRegex(ValueError, diagnostic):
                        mod.shell_assignments(state, {})

            # A user can repair an invalid saved profile with an environment
            # override, without losing the original settings in that file.
            values = mod.default_values()
            values.update({'QEMU_TSAN': 'y', 'QEMU_ASAN': 'y'})
            state = mod.ConfigState(values)
            assignments = mod.shell_assignments(state, {'QEMU_ASAN': '0'})
            self.assertIn("QEMU_TSAN='1'", assignments)
            self.assertNotIn('QEMU_ASAN=', assignments)

            values = mod.default_values()
            values.update({'QEMU_HOST_LTO': 'n',
                           'QEMU_HOST_LTO_MODE': 'thin'})
            state = mod.ConfigState(values)
            assignments = mod.shell_assignments(
                state, {'QEMU_HOST_LTO_MODE': 'auto'})
            self.assertIn("QEMU_HOST_LTO='0'", assignments)
            self.assertNotIn('QEMU_HOST_LTO_MODE=', assignments)

    def test_shell_export_cli_rejects_invalid_saved_config(self):
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=3\nQEMU_TSAN=y\nQEMU_UBSAN=y\n',
                encoding='utf-8',
            )
            result = subprocess.run(
                [sys.executable, str(CONFIG_TOOL), '--shell', str(path)],
                text=True, capture_output=True, check=False, env={},
            )
            self.assertEqual(result.returncode, 2)
            self.assertIn('QEMU_TSAN=y', result.stderr)
            self.assertEqual(result.stdout, '')

    def test_save_is_atomic_and_preserves_unknown_entries(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            loaded = mod.ConfigState(mod.default_values(), {'REMOVED_SETTING': 'old'})
            loaded.values['BUILD_OPENBIOS'] = 'n'
            mod.save_config(path, loaded)
            text = path.read_text(encoding='utf-8')
            self.assertIn('WHP_CONFIG_VERSION=3\n', text)
            self.assertIn('BUILD_OPENBIOS=n\n', text)
            self.assertIn('BOOTSTRAP_WIN9X_TOOLCHAIN=n\n', text)
            self.assertIn('REMOVED_SETTING=old\n', text)
            self.assertFalse((path.parent / '.whpconfig.tmp').exists())

    def test_portable_core_probe_omits_auto_optional_dependencies(self):
        env = os.environ.copy()
        env.update({
            'WHP_PORTABLE_PROBE_ONLY': '1',
            'BUILD_QEMU_SYSTEM_PPC': '0',
            'BUILD_QEMU_SYSTEM_I386': '1',
            'BUILD_OPENBIOS': 'auto',
            'MACOS_ENABLE_GTK': 'auto',
            'MACOS_ENABLE_PA': 'auto',
        })
        result = subprocess.run(
            ['python3', str(PORTABLE_BUILD_TOOL), 'qemu-system-i386'],
            text=True, capture_output=True, check=True, env=env,
        )
        self.assertIn('CONFIGURE_ARG=--target-list=i386-softmmu', result.stdout)
        self.assertNotIn('--enable-gtk', result.stdout)
        self.assertNotIn('--enable-pa', result.stdout)
        self.assertNotIn('OPTIONAL_DECLINE=OpenBIOS', result.stdout)

    def test_portable_core_records_auto_openbios_decline_for_ppc(self):
        env = os.environ.copy()
        env.update({
            'WHP_PORTABLE_PROBE_ONLY': '1',
            'BUILD_QEMU_SYSTEM_PPC': '1',
            'BUILD_QEMU_SYSTEM_I386': '0',
            'BUILD_OPENBIOS': 'auto',
        })
        result = subprocess.run(
            ['python3', str(PORTABLE_BUILD_TOOL), 'qemu-system-ppc'],
            text=True, capture_output=True, check=True, env=env,
        )
        self.assertIn(
            'OPTIONAL_DECLINE=OpenBIOS:auto:firmware-adapter-unavailable',
            result.stdout,
        )


if __name__ == '__main__':
    unittest.main()
