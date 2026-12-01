#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import importlib.util
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIG_TOOL = ROOT / 'scripts' / 'whp-config' / 'config.py'
PORTABLE_ENTRY = ROOT / 'scripts' / 'whp-build' / 'portable-build-entry.py'
BUILDER = ROOT / 'builder.bash'


def load_config_module():
    spec = importlib.util.spec_from_file_location('whp_config', CONFIG_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class SparcMenuTargetTests(unittest.TestCase):
    def test_sparc_is_an_opt_in_build_output(self):
        mod = load_config_module()
        option = mod.OPTION_BY_KEY['BUILD_QEMU_SYSTEM_SPARC']
        self.assertEqual(option.section, 'Build outputs')
        self.assertEqual(option.label, 'qemu-system-sparc')
        self.assertEqual(option.kind, 'choice')
        self.assertEqual(option.default, 'auto')
        self.assertEqual(option.choices, ('auto', 'y', 'n'))

        values = mod.default_values()
        self.assertEqual(values['BUILD_QEMU_SYSTEM_SPARC'], 'auto')
        values['BUILD_QEMU_SYSTEM_SPARC'] = 'y'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BUILD_QEMU_SYSTEM_SPARC='1'", assignments)

    def test_legacy_sparc_target_list_migrates_to_output_toggle(self):
        mod = load_config_module()
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            path.write_text(
                'WHP_CONFIG_VERSION=1\nQEMU_TARGET_LIST=sparc-softmmu\n',
                encoding='utf-8',
            )
            loaded = mod.load_config(path)
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_SPARC'], 'y')
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_I386'], 'n')
            self.assertEqual(loaded.values['BUILD_QEMU_SYSTEM_PPC'], 'n')

    def test_portable_entry_adds_sparc_to_qemu_target_list(self):
        env = os.environ.copy()
        env.update({
            'WHP_PORTABLE_PROBE_ONLY': '1',
            'BUILD_QEMU_IMG': '0',
            'BUILD_QEMU_SYSTEM_I386': '0',
            'BUILD_QEMU_SYSTEM_PPC': '0',
            'BUILD_QEMU_SYSTEM_SPARC': '1',
            'BUILD_OPENBIOS': '0',
            'BOOTSTRAP_POWERPC_TOOLCHAIN': '0',
        })
        result = subprocess.run(
            ['python3', str(PORTABLE_ENTRY)],
            text=True,
            capture_output=True,
            check=True,
            env=env,
        )
        self.assertIn(
            'CONFIGURE_ARG=--target-list=sparc-softmmu',
            result.stdout,
        )

    def test_bash_runner_registers_sparc_before_diagnostics(self):
        text = BUILDER.read_text(encoding='utf-8')
        prepare = text.index('whp_prepare_build "$@"')
        stage = text.index('source "$BUILD_SYSTEM_DIR/target-policy.bash"')
        source = ROOT / 'scripts/whp-build/prepare-build.bash'
        policy = source.read_text(encoding='utf-8')
        defaults = policy.index('whp_prepare_build_defaults()')
        add_sparc = policy.index('whp_qemu_target_list_add sparc-softmmu')
        self.assertLess(prepare, stage)
        self.assertLess(defaults, add_sparc)

    def test_auto_target_policy_matches_bash_and_portable(self):
        source = ROOT / 'scripts' / 'whp-build'
        script = r"""
set -e
SOURCE_DIR="$1"
HOST_OS=Linux
source "$2/shell-functions.sh"
source "$2/common.bash"
source "$2/prepare-build.bash"
shift 2
whp_prepare_build_defaults "$@"
whp_apply_requested_build_targets "$@"
printf 'QEMU_TARGET_LIST=%s\n' "$QEMU_TARGET_LIST"
"""
        with tempfile.TemporaryDirectory() as td:
            env = os.environ.copy()
            env.update({
                'BUILD_DIR': td,
                'WHP_PORTABLE_PROBE_ONLY': '1',
                'WHP_INCREMENTAL_BUILD': '0',
                'BUILD_TARGETS': 'all',
                'BUILD_QEMU_SYSTEM_ALL': '0',
                'BUILD_QEMU_SYSTEM_I386': 'auto',
                'BUILD_QEMU_SYSTEM_PPC': 'auto',
                'BUILD_QEMU_SYSTEM_SPARC': 'auto',
                'QEMU_X86_FAMILY_LINK': '0',
                'BUILD_OPENBIOS': '0',
                'BOOTSTRAP_POWERPC_TOOLCHAIN': '0',
                'BOOTSTRAP_NATIVE_LLVM': '0',
                'COMPILER_CACHE': 'auto',
            })
            cases = (
                ([], 'ppc-softmmu,i386-softmmu'),
                (['all'], 'ppc-softmmu,i386-softmmu'),
                (['qemu-img'], ''),
                (['qemu-system-sparc'], 'sparc-softmmu'),
                (['qemu-system-i386'], 'i386-softmmu'),
                (['qemu-system-ppc', 'qemu-system-sparc'],
                 'ppc-softmmu,sparc-softmmu'),
            )
            for args, expected in cases:
                with self.subTest(args=args):
                    result = subprocess.run(
                        [sys.executable, str(PORTABLE_ENTRY), *args],
                        text=True, capture_output=True, check=True, env=env,
                    )
                    configure = ('--target-list=' + expected if expected
                                 else '--disable-system')
                    self.assertIn('CONFIGURE_ARG=' + configure + '\n',
                                  result.stdout)
                    if sys.platform != 'win32':
                        shell = subprocess.run(
                            ['bash', '-c', script, 'bash', str(ROOT),
                             str(source), *args],
                            text=True, capture_output=True, check=True, env=env,
                        )
                        self.assertIn('QEMU_TARGET_LIST=' + expected + '\n',
                                      shell.stdout)

    def test_all_selector_preserves_individual_target_configuration(self):
        mod = load_config_module()
        values = mod.default_values()
        self.assertEqual(values['BUILD_QEMU_SYSTEM_ALL'], 'n')
        saved = {key: values[key] for key in mod.SYSTEM_EMULATOR_KEYS}
        values['BUILD_QEMU_SYSTEM_ALL'] = 'y'
        self.assertEqual(
            {key: values[key] for key in mod.SYSTEM_EMULATOR_KEYS},
            saved,
        )
        self.assertTrue(all(
            key not in {option.key for option in mod.visible_options(values)}
            for key in mod.SYSTEM_EMULATOR_KEYS
        ))
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BUILD_QEMU_SYSTEM_ALL='1'", assignments)
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            mod.save_config(path, mod.ConfigState(values))
            restored = mod.load_config(path)
            self.assertEqual(restored.values['BUILD_QEMU_SYSTEM_ALL'], 'y')
            self.assertEqual(
                {key: restored.values[key] for key in saved}, saved,
            )
            restored.values['BUILD_QEMU_SYSTEM_ALL'] = 'n'
            self.assertTrue(all(
                key in {option.key for option in mod.visible_options(restored.values)}
                for key in saved
            ))

    def test_portable_all_targets_mode_and_individual_fallback(self):
        with tempfile.TemporaryDirectory() as td:
            env = os.environ.copy()
            env.update({
                'BUILD_DIR': str(pathlib.Path(td) / 'build'),
                'WHP_PORTABLE_PROBE_ONLY': '1',
                'WHP_INCREMENTAL_BUILD': '0',
                'BUILD_QEMU_SYSTEM_ALL': '1',
                'BUILD_QEMU_SYSTEM_I386': '0',
                'BUILD_QEMU_SYSTEM_PPC': '0',
                'BUILD_QEMU_SYSTEM_SPARC': '0',
                'QEMU_X86_FAMILY_LINK': '0',
                'BUILD_OPENBIOS': '0',
                'BOOTSTRAP_POWERPC_TOOLCHAIN': '0',
            })
            result = subprocess.run(
                [sys.executable, str(PORTABLE_ENTRY)],
                text=True, capture_output=True, check=True, env=env,
            )
            self.assertIn(
                'CONFIGURE_ARG=--target-list=ppc-softmmu,i386-softmmu,sparc-softmmu',
                result.stdout,
            )
            env['BUILD_QEMU_SYSTEM_ALL'] = '0'
            fallback = subprocess.run(
                [sys.executable, str(PORTABLE_ENTRY)],
                text=True, capture_output=True, check=True, env=env,
            )
            self.assertIn('CONFIGURE_ARG=--disable-system', fallback.stdout)
            self.assertNotIn('CONFIGURE_ARG=--target-list=', fallback.stdout)

    def test_bash_all_targets_mode_does_not_mutate_individual_flags(self):
        source = ROOT / 'scripts' / 'whp-build'
        script = r"""
set -e
SOURCE_DIR="$2"
BUILD_DIR="$3"
HOST_OS=Linux
source "$1/shell-functions.sh"
source "$1/common.bash"
source "$1/prepare-build.bash"
BUILD_QEMU_SYSTEM_I386=0
BUILD_QEMU_SYSTEM_PPC=0
BUILD_QEMU_SYSTEM_SPARC=0
BUILD_QEMU_SYSTEM_ALL=1
QEMU_X86_FAMILY_LINK=0
whp_prepare_build_defaults
printf 'all=%s\n' "$QEMU_TARGET_LIST"
printf 'individual=%s:%s:%s\n' "$BUILD_QEMU_SYSTEM_I386" \
    "$BUILD_QEMU_SYSTEM_PPC" "$BUILD_QEMU_SYSTEM_SPARC"
BUILD_QEMU_SYSTEM_ALL=0
whp_prepare_build_defaults
printf 'off=%s\n' "$QEMU_TARGET_LIST"
"""
        with tempfile.TemporaryDirectory() as td:
            result = subprocess.run(
                ['bash', '-c', script, 'bash', str(source), str(ROOT), td],
                text=True, capture_output=True, check=False,
            )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('all=ppc-softmmu,i386-softmmu,sparc-softmmu\n', result.stdout)
        self.assertIn('individual=0:0:0', result.stdout)
        self.assertIn('off=\n', result.stdout)


if __name__ == '__main__':
    unittest.main()
