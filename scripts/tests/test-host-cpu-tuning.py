#!/usr/bin/env python3
import importlib.util
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
TOOL = ROOT / 'scripts' / 'whp-build' / 'host-cpu-tuning.py'
CONFIG_DIR = ROOT / 'scripts' / 'whp-config'
CONFIG_TOOL = CONFIG_DIR / 'config.py'
MENU_TOOL = CONFIG_DIR / 'menuconfig.py'
sys.path.insert(0, str(CONFIG_DIR))

spec = importlib.util.spec_from_file_location('host_cpu_tuning', TOOL)
mod = importlib.util.module_from_spec(spec)
assert spec.loader is not None
spec.loader.exec_module(mod)


def load_module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


# Stand-in for the object a real compile must produce, but not for -###.
WRITE_OBJECT = ('while [ "$#" -gt 1 ]; do\n'
                '  if [ "$1" = -o ] && [ "$2" != /dev/null ]; then\n'
                '    printf object > "$2" || exit 1\n'
                '    break\n'
                '  fi\n'
                '  shift\n'
                'done\n')


class HostCpuTuningTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.compiler = pathlib.Path(self.tmp.name) / 'fake-cc'
        self.compiler.write_text(
            '#!/bin/sh\n'
            'probe=0\n'
            'native=0\n'
            'for arg in "$@"; do\n'
            '  case "$arg" in\n'
            '    -mcpu=reject|-march=reject|-mtune=reject) exit 1 ;;\n'
            '    -###) probe=1 ;;\n'
            '    -mcpu=native) native=1 ;;\n'
            '  esac\n'
            'done\n'
            'if [ "$probe" = 1 ] && [ "$native" = 1 ]; then\n'
            '  printf \'"-cc1" "-target-cpu" "apple-m4"\\n\' >&2\n'
            'fi\n'
            + WRITE_OBJECT,
            encoding='utf-8',
        )
        self.compiler.chmod(0o755)
        self.cc = str(self.compiler)

    def resolve(self, value, arch):
        return mod.resolve_cpu_tuning(value, arch, self.cc, self.cc, self.cc)

    def test_arm64_native_resolves_tune_cpu_without_raising_isa(self):
        self.assertEqual(self.resolve('native', 'arm64'), ['-mtune=apple-m4'])

    def test_arm64_a18_pro_uses_native_tuning_without_raising_isa(self):
        # Darwin identifies the A18 Pro family as apple-a18-pro. Preserve
        # its distinct tuning model without implicitly enabling optional
        # ARMv9.2-A instructions in every QEMU host translation unit.
        self.compiler.write_text(
            self.compiler.read_text(encoding='utf-8').replace(
                'apple-m4', 'apple-a18-pro'
            ),
            encoding='utf-8',
        )
        for arch in ('arm64', 'arm64e', 'aarch64'):
            with self.subTest(arch=arch):
                self.assertEqual(self.resolve('native', arch),
                                 ['-mtune=apple-a18-pro'])

    def test_arm64_native_falls_back_to_mtune_native_when_cpu_name_is_hidden(self):
        hidden = pathlib.Path(self.tmp.name) / 'hidden-native-cc'
        hidden.write_text('#!/bin/sh\n' + WRITE_OBJECT, encoding='utf-8')
        hidden.chmod(0o755)
        compiler = str(hidden)
        for arch in ('arm64', 'arm64e', 'aarch64'):
            with self.subTest(arch=arch):
                self.assertEqual(
                    mod.resolve_cpu_tuning(
                        'native', arch, compiler, compiler, compiler
                    ),
                    ['-mtune=native'],
                )

    def test_arm64e_darwin_tuning_uses_selected_abi_for_both_compilers(self):
        # A Clang++ accepting flags under its default arm64 target is not
        # evidence those flags work with the selected arm64e target.
        guarded = pathlib.Path(self.tmp.name) / 'darwin-cc'
        guarded.write_text(
            '#!/bin/sh\n'
            'case " $* " in\n'
            '  *" -arch arm64e -isysroot /fake/MacOSX.sdk '
            '-mmacosx-version-min=15.0 "*) ;;\n'
            '  *) exit 1 ;;\n'
            'esac\n'
            'case " $* " in\n'
            '  *" -### "*) printf \'"-cc1" "-target-cpu" '
            '"apple-a18-pro"\\n\' >&2 ;;\n'
            'esac\n'
            + WRITE_OBJECT,
            encoding='utf-8',
        )
        guarded.chmod(0o755)
        target = ('-arch', 'arm64e', '-isysroot', '/fake/MacOSX.sdk',
                  '-mmacosx-version-min=15.0')
        for host in ('arm64', 'arm64e'):
            with self.subTest(host=host):
                self.assertEqual(
                    mod.resolve_cpu_tuning('native', host, str(guarded),
                                           str(guarded), str(guarded), target),
                    ['-mtune=apple-a18-pro'],
                )
        self.assertEqual(
            mod.resolve_cpu_tuning('native', 'arm64', str(guarded),
                                   str(guarded), str(guarded)),
            [],
        )

    def test_arm64e_never_falls_back_to_native_isa(self):
        from unittest.mock import patch

        with patch.object(mod, 'compiler_native_cpu', return_value='apple-a18-pro'), \
                patch.object(mod, 'compilers_accept', return_value=False) as accepts:
            self.assertEqual(self.resolve('native', 'arm64e'), [])
        self.assertEqual([call.args[0] for call in accepts.call_args_list],
                         [('-mtune=apple-a18-pro',), ('-mtune=native',)])

    def test_arm64e_tuning_must_keep_pointer_authentication(self):
        # A PAuth-less -mcpu replaces arm64e's CPU: an empty main() still
        # compiles, but returns lose signing and authenticated indirect
        # calls crash the backend. The untuned arm64e build is the reference.
        pauth = pathlib.Path(self.tmp.name) / 'pauth-cc'
        pauth.write_text(
            '#!/bin/sh\n'
            'asm=0; cpu=\n'
            'for arg in "$@"; do\n'
            '  case "$arg" in\n'
            '    -S) asm=1 ;;\n'
            '    -mcpu=*) cpu=${arg#-mcpu=} ;;\n'
            '  esac\n'
            'done\n'
            'if [ "$asm" = 1 ]; then\n'
            '  case "$cpu" in\n'
            '    no-auth-calls) echo "fatal error: Cannot select AUTH_CALL" >&2\n'
            '                   exit 70 ;;\n'
            '    no-auth-returns) body="\\tadrp x8, _p@PAGE\\n\\tblraaz x8\\n\\tret" ;;\n'
            '    *) body="\\tpacibsp\\n\\tblraaz x8\\n\\tretab" ;;\n'
            '  esac\n'
            '  while [ "$#" -gt 1 ]; do\n'
            '    if [ "$1" = -o ]; then printf "_f:\\n$body\\n" > "$2"; exit 0; fi\n'
            '    shift\n'
            '  done\n'
            '  exit 1\n'
            'fi\n'
            + WRITE_OBJECT,
            encoding='utf-8',
        )
        pauth.chmod(0o755)
        cc = str(pauth)

        def resolve(value, arch):
            target = ('-arch', arch, '-isysroot', '/fake/MacOSX.sdk',
                      '-mmacosx-version-min=15.0')
            return mod.resolve_cpu_tuning(value, arch, cc, cc, cc, target)

        self.assertEqual(resolve('-mcpu=apple-m1', 'arm64e'),
                         ['-mcpu=apple-m1'])
        for cpu in ('no-auth-calls', 'no-auth-returns'):
            with self.subTest(cpu=cpu):
                with self.assertRaisesRegex(ValueError, 'reject CPU tuning'):
                    resolve(f'-mcpu={cpu}', 'arm64e')
                # Plain arm64 has no pointer-authentication ABI to keep.
                self.assertEqual(resolve(f'-mcpu={cpu}', 'arm64'),
                                 [f'-mcpu={cpu}'])

    def test_rejects_malformed_managed_darwin_flags(self):
        import subprocess
        result = subprocess.run(
            [sys.executable, str(TOOL), '--value', 'portable',
             '--host-arch', 'arm64', '--target-flag=-arch',
             '--target-flag=arm64e', '--target-flag=-isysroot',
             '--target-flag=/fake/MacOSX.sdk',
             '--target-flag=-mmacosx-version-min=15.0-extra'],
            text=True, capture_output=True, check=False,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn('invalid managed Darwin target flags', result.stderr)

    def test_x86_native_uses_march_and_mtune(self):
        self.assertEqual(
            self.resolve('native', 'x86_64'),
            ['-march=native', '-mtune=native'],
        )

    def test_portable_adds_no_cpu_flags(self):
        self.assertEqual(self.resolve('portable', 'arm64'), [])

    def test_custom_cpu_flags_preserve_user_order(self):
        self.assertEqual(
            self.resolve('-mcpu=apple-m2 -mtune=apple-m2', 'arm64'),
            ['-mcpu=apple-m2', '-mtune=apple-m2'],
        )

    def test_explicit_march_and_tune_both_reach_compiler(self):
        flags = '-march=armv8.3-a -mtune=apple-a18-pro'
        self.assertEqual(self.resolve(flags, 'arm64e'), flags.split())

    def test_success_without_object_does_not_validate_march_and_tune(self):
        self.compiler.write_text('#!/bin/sh\nexit 0\n', encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'reject CPU tuning'):
            self.resolve('-march=armv8.3-a -mtune=help', 'arm64e')
        self.assertEqual(self.resolve('native', 'arm64e'), [])

    def test_warning_only_ignored_option_does_not_validate(self):
        self.compiler.write_text(
            '#!/bin/sh\n'
            'case " $* " in *" -Werror "*) exit 1 ;; esac\n'
            + WRITE_OBJECT, encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'reject CPU tuning'):
            self.resolve('-march=armv8.3-a -mtune=apple-a18-pro', 'arm64e')

    def test_rejects_non_cpu_codegen_flags(self):
        with self.assertRaisesRegex(ValueError, 'only -march='):
            self.resolve('-O3', 'arm64')

    def test_rejects_flags_the_compiler_does_not_support(self):
        with self.assertRaisesRegex(ValueError, 'reject CPU tuning'):
            self.resolve('-mcpu=reject', 'arm64')


class HostCpuTuningConfigTests(unittest.TestCase):
    def test_menu_default_is_editable_native_string(self):
        config = load_module(CONFIG_TOOL, 'whp_host_cpu_config')
        menu = load_module(MENU_TOOL, 'whp_host_cpu_menu')
        option = config.OPTION_BY_KEY['QEMU_HOST_CPU_TUNING']
        self.assertEqual(option.section, 'Host features')
        self.assertEqual(option.kind, 'string')
        self.assertEqual(option.default, 'native')
        self.assertEqual(menu.display_value(option.kind, option.default), 'native')

    def test_custom_tuning_is_exported_verbatim(self):
        config = load_module(CONFIG_TOOL, 'whp_host_cpu_config_export')
        values = config.default_values()
        values['QEMU_HOST_CPU_TUNING'] = '-mcpu=apple-m2 -mtune=apple-m2'
        assignments = config.shell_assignments(config.ConfigState(values), {})
        self.assertIn(
            "QEMU_HOST_CPU_TUNING='-mcpu=apple-m2 -mtune=apple-m2'",
            assignments,
        )


if __name__ == '__main__':
    unittest.main()
