#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import importlib.util
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIG_TOOL = ROOT / 'scripts' / 'whp-config' / 'config.py'


def load_module():
    spec = importlib.util.spec_from_file_location('whp_config', CONFIG_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class SeaBiosConfigTests(unittest.TestCase):
    def test_gnu_x86_bootstrap_target_routing(self):
        import os

        with tempfile.TemporaryDirectory(prefix='whp-gnu-x86-') as tmp:
            root = pathlib.Path(tmp)
            scripts = root / 'scripts'
            scripts.mkdir()
            shutil.copyfile(ROOT / 'scripts/bootstrap-i386-gnu.bash',
                            scripts / 'bootstrap-i386-gnu.bash')
            (scripts / 'bootstrap-powerpc-toolchain.bash').write_text(
                '#!/bin/bash\n'
                'printf "%s\\n" "$POWERPC_TOOLCHAIN_TARGET" '
                '"$POWERPC_TOOLCHAIN_DIR" "$POWERPC_TOOLCHAIN_SOURCE_MODE" '
                '"$SCCACHE_BYPASS" "$POWERPC_TOOLCHAIN_FORCE_REBUILD"\n')
            env = dict(os.environ, POWERPC_TOOLCHAIN_TARGET='powerpc-none-elf',
                       POWERPC_TOOLCHAIN_DIR='/unrelated-powerpc',
                       I386_TOOLCHAIN_FORCE_REBUILD='1')
            env.pop('I386_GNU_TOOLCHAIN_DIR', None)
            cmd = ['bash', str(scripts / 'bootstrap-i386-gnu.bash')]
            for cpu in ('i386', 'i486', 'i586', 'i686'):
                target = cpu + '-none-elf'
                env['I386_GNU_TOOLCHAIN_TARGET'] = target
                result = subprocess.check_output(cmd, env=env, text=True)
                self.assertEqual(result.splitlines(), [
                    target, str(root / 'build/toolchains' / ('gnu-' + target)),
                    'fork', '1', '1'])
            for invalid in ('i286-none-elf', 'x86_64-none-elf', 'i686-linux-gnu'):
                env['I386_GNU_TOOLCHAIN_TARGET'] = invalid
                self.assertNotEqual(subprocess.run(
                    cmd, env=env, capture_output=True).returncode, 0)

    def test_gnu_x86_bootstrap_configure_handoff(self):
        import os

        with tempfile.TemporaryDirectory(prefix='whp-gnu-x86-config-') as tmp:
            root = pathlib.Path(tmp)
            firmware = root / 'roms' / 'seabios'
            firmware.mkdir(parents=True)
            (firmware / 'Makefile').touch()
            scripts = root / 'scripts'
            helpers = scripts / 'whp-build'
            helpers.mkdir(parents=True)
            configure = helpers / 'configure-seabios.bash'
            shutil.copyfile(ROOT / 'scripts/whp-build/configure-seabios.bash',
                            configure)
            (scripts / 'bootstrap-i386-gnu.sh').write_text(
                '#!/bin/bash\nset -eu\n'
                'mkdir -p "$I386_GNU_TOOLCHAIN_DIR/bin"\n'
                'for tool in gcc cpp as ld objcopy objdump strip nm; do\n'
                '  output="$I386_GNU_TOOLCHAIN_DIR/bin/$I386_GNU_TOOLCHAIN_TARGET-$tool"\n'
                '  printf "#!/bin/sh\\nexit 0\\n" > "$output"\n'
                '  chmod +x "$output"\n'
                'done\n')
            (helpers / 'find-seabios-gnu.bash').write_text(
                '#!/bin/bash\nset -eu\n'
                'test "$#" = 1 && test -x "${1}gcc"\n'
                'printf "%s\\n" "$1"\n')
            build = root / 'build'
            env = dict(os.environ, SOURCE_DIR=str(root), BUILD_DIR=str(build),
                       MAKE_CMD='make', BOOTSTRAP_I386_GNU_TOOLCHAIN='1',
                       BOOTSTRAP_I386_TOOLCHAIN='0', SEABIOS_CROSS_COMPILE='',
                       BIOS_IRQ_ASM='gas', SEABIOS_LINKER='toolchain')
            for key in ('I386_GNU_TOOLCHAIN_DIR', 'SEABIOS_DIR',
                        'SEABIOS_BUILD_ROOT'):
                env.pop(key, None)
            cmd = ['bash', str(configure)]
            for cpu in ('i386', 'i486', 'i586', 'i686'):
                target = cpu + '-none-elf'
                env['I386_GNU_TOOLCHAIN_TARGET'] = target
                subprocess.run(cmd, env=env, check=True, capture_output=True)
                config = (build / '.whp-seabios-meson.env').read_text()
                prefix = build / 'firmware-tools' / ('gnu-' + target) / 'bin' / (target + '-')
                self.assertIn('SEABIOS_CROSS_COMPILE=' + str(prefix),
                              config.splitlines())
            for conflict in ({'BOOTSTRAP_I386_TOOLCHAIN': '1'},
                             {'SEABIOS_CROSS_COMPILE': 'external-'}):
                self.assertNotEqual(subprocess.run(
                    cmd, env=dict(env, **conflict),
                    capture_output=True).returncode, 0)

    def test_saved_firmware_debug_policy_and_host_flag_isolation(self):
        import os

        builder = ROOT / 'scripts/meson-build-seabios.bash'
        configure = ROOT / 'scripts/whp-build/configure-seabios.bash'
        with tempfile.TemporaryDirectory(prefix='whp-seabios-flags-') as tmp:
            root = pathlib.Path(tmp)
            firmware = root / 'firmware'
            firmware.mkdir()
            (firmware / 'Makefile').touch()
            prefix = str(root / 'test-')
            for tool in ('gcc', 'cpp', 'as', 'ld', 'objcopy', 'objdump', 'strip'):
                executable = pathlib.Path(prefix + tool)
                executable.write_text('#!/bin/sh\nexit 0\n')
                executable.chmod(0o755)
            maker = root / 'make'
            maker.write_text(
                '#!/bin/sh\n'
                'test -z "${CFLAGS+x}${CFLAGSWHOLE+x}${LDFLAGS+x}" || exit 7\n'
                'test "$SCCACHE_BYPASS:$SCCACHE_NO_CACHE:$SCCACHE_DIRECT" = 1:1:false || exit 9\n'
                'test -z "${SCCACHE_RECACHE+x}" || exit 10\n'
                'for arg; do case "$arg" in\n'
                'SEABIOS_OUTPUT_DIR=*) out=${arg#*=};;\n'
                'BIOS_DEBUG_INFO=*) debug=${arg#*=};;\n'
                'esac; done\n'
                'test "$debug" = "$BIOS_DEBUG_INFO" || exit 8\n'
                'for name in bios.bin bios-256k.bin bios-microvm.bin '
                'ide-isa.rom; do printf "%s\\n" "$debug" > "$out/$name"; done\n')
            maker.chmod(0o755)
            build = root / 'build'
            env = dict(os.environ, SOURCE_DIR=str(ROOT), BUILD_DIR=str(build),
                       SEABIOS_DIR=str(firmware), SEABIOS_CROSS_COMPILE=prefix,
                       MAKE_CMD=str(maker), BOOTSTRAP_I386_TOOLCHAIN='0',
                       BIOS_IRQ_ASM='gas', SEABIOS_LINKER='toolchain',
                       BIOS_DEBUG_INFO='1')
            subprocess.run(['bash', str(configure)], env=env, check=True,
                           capture_output=True)
            config = build / '.whp-seabios-meson.env'
            self.assertIn('BIOS_DEBUG_INFO=1', config.read_text())
            output = root / 'output'
            names = ('bios.bin', 'bios-256k.bin', 'bios-microvm.bin', 'ide-isa.rom')
            command = ['bash', str(builder), str(config),
                       *(str(output / name) for name in names)]
            # A saved choice must win over unrelated build-time environment.
            env.update(BIOS_DEBUG_INFO='0', CFLAGS='-g3',
                       CFLAGSWHOLE='-g3 -funwind-tables', LDFLAGS='-g',
                       SCCACHE_DIRECT='true', SCCACHE_RECACHE='1')
            subprocess.run(command, env=env, check=True, capture_output=True)
            self.assertEqual((output / names[0]).read_text(), '1\n')
            config.write_text(''.join(
                line + '\n' for line in config.read_text().splitlines()
                if not line.startswith('BIOS_DEBUG_INFO=')))
            env['BIOS_DEBUG_INFO'] = '1'
            subprocess.run(command, env=env, check=True, capture_output=True)
            self.assertEqual((output / names[0]).read_text(), '0\n')
            env['BIOS_DEBUG_INFO'] = 'invalid'
            self.assertNotEqual(subprocess.run(
                ['bash', str(configure)], env=env, capture_output=True).returncode, 0)
        prepare = (ROOT / 'scripts/whp-build/prepare-sources.bash').read_text()
        self.assertIn('"${BIOS_DEBUG_INFO:-0}" != 0 ||', prepare)

    def test_gnu_toolchain_requires_working_i386_nm(self):
        helper = ROOT / 'scripts/whp-build/find-seabios-gnu.bash'
        tools = ('gcc', 'cpp', 'as', 'ld', 'objcopy', 'objdump', 'strip', 'nm')
        paths = {tool: shutil.which(tool) for tool in tools}
        if not all(paths.values()):
            self.skipTest('GNU toolchain required')
        with tempfile.TemporaryDirectory() as tmp:
            prefix = str(pathlib.Path(tmp) / 'test-')
            for tool, path in paths.items():
                pathlib.Path(prefix + tool).symlink_to(path)
            command = ['bash', str(helper), prefix]
            result = subprocess.run(command, capture_output=True, text=True)
            if result.returncode != 0:
                self.skipTest('Native tools cannot generate GNU ELF32/i386')
            self.assertEqual(result.stdout.strip(), prefix)
            nm = pathlib.Path(prefix + 'nm')
            nm.unlink()
            self.assertNotEqual(subprocess.run(command, capture_output=True)
                                .returncode, 0)
            # A tool reporting GNU provenance but no usable symbol must fail.
            nm.write_text('#!/bin/sh\n'
                          'if [ "$1" = --version ]; then echo "GNU nm"; fi\n')
            nm.chmod(0o755)
            self.assertNotEqual(subprocess.run(command, capture_output=True)
                                .returncode, 0)

    def test_wrapped_host_compiler_identity_invalidates_firmware_cache(self):
        import shlex

        helper = ROOT / 'roms/seabios-toolchain-id.py'
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            launcher = root / 'sccache'
            compiler = root / 'host-cc'
            for tool in (launcher, compiler):
                tool.write_text('#!/bin/sh\nexit 0\n')
                tool.chmod(0o755)
            command = ['python3', str(helper), str(root / 'cross-'),
                       shlex.join([str(launcher), str(compiler), '-O2'])]
            first = subprocess.check_output(command)
            self.assertEqual(first, subprocess.check_output(command))
            compiler.write_text('#!/bin/sh\nexit 1\n')
            self.assertNotEqual(first, subprocess.check_output(command))

    def test_nm_tool_identity_invalidates_firmware_cache(self):
        helper = ROOT / 'roms/seabios-toolchain-id.py'
        with tempfile.TemporaryDirectory() as tmp:
            prefix = str(pathlib.Path(tmp) / 'test-')
            nm = pathlib.Path(prefix + 'nm')
            command = ['python3', str(helper), prefix, 'cc']
            missing = subprocess.check_output(command)
            nm.write_text('#!/bin/sh\nexit 0\n')
            nm.chmod(0o755)
            first = subprocess.check_output(command)
            self.assertNotEqual(first, missing)
            nm.write_text('#!/bin/sh\nexit 1\n')
            self.assertNotEqual(subprocess.check_output(command), first)

    def test_managed_gnu_pin_and_cc1_cache_identity(self):
        helper = ROOT / 'roms/seabios-toolchain-id.py'
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            roms = root / 'roms'
            roms.mkdir()
            script = roms / helper.name
            shutil.copyfile(helper, script)
            subprocess.run(['git', 'init', '-q', str(root)], check=True)

            def pin(gcc, binutils):
                for module, revision in (('toolchains/gcc', gcc),
                                         ('toolchains/binutils-gdb', binutils)):
                    subprocess.run(
                        ['git', '-C', str(root), 'update-index', '--add',
                         '--cacheinfo', '160000,' + revision + ',' + module],
                        check=True)
                subprocess.run(
                    ['git', '-C', str(root), '-c', 'user.name=WHP Test',
                     '-c', 'user.email=whp@example.invalid', 'commit',
                     '-qm', 'pin update'], check=True)

            gcc_rev, binutils_rev, next_gcc = '1' * 40, '2' * 40, '3' * 40
            pin(gcc_rev, binutils_rev)
            prefix = root / 'suite'
            bindir = prefix / 'bin'
            bindir.mkdir(parents=True)
            cc1 = prefix / 'cc1'
            cc1.write_text('#!/bin/sh\nexit 0\n')
            cc1.chmod(0o755)
            cross = str(bindir / 'i386-none-elf-')
            driver = pathlib.Path(cross + 'gcc')
            driver.write_text('#!/bin/sh\nprintf "%s\\n" "' + str(cc1) + '"\n')
            driver.chmod(0o755)
            marker = prefix / '.whp-i386-gnu-toolchain'

            def mark(gcc, binutils):
                marker.write_text('GCC_SOURCE_MODE=fork\n'
                                  'GCC_SOURCE_REVISION=' + gcc + '\n'
                                  'BINUTILS_SOURCE_REVISION=' + binutils + '\n')

            mark(gcc_rev, binutils_rev)
            command = ['python3', str(script), cross, 'cc']
            first = subprocess.check_output(command)
            self.assertEqual(first, subprocess.check_output(command))
            cc1.write_text('#!/bin/sh\nexit 1\n')
            changed = subprocess.check_output(command)
            self.assertNotEqual(first, changed)
            pin(next_gcc, binutils_rev)
            stale = subprocess.run(command, capture_output=True, text=True)
            self.assertNotEqual(stale.returncode, 0)
            self.assertIn('toolchains/gcc pin changed', stale.stderr)
            mark(next_gcc, binutils_rev)
            current = subprocess.check_output(command)
            self.assertNotEqual(changed, current)
            self.assertEqual(current, subprocess.check_output(command))
            pin(next_gcc, '4' * 40)
            stale = subprocess.run(command, capture_output=True, text=True)
            self.assertNotEqual(stale.returncode, 0)
            self.assertIn('toolchains/binutils-gdb pin changed', stale.stderr)
            mark(next_gcc, '4' * 40)
            subprocess.check_output(command)
            env = dict(os.environ, SEABIOS_MANAGED_GNU='1')
            marker.unlink()
            missing_marker = subprocess.run(command, env=env, capture_output=True,
                                            text=True)
            self.assertNotEqual(missing_marker.returncode, 0)
            self.assertIn('marker is missing', missing_marker.stderr)
            mark(next_gcc, '4' * 40)
            cc1.unlink()
            self.assertNotEqual(subprocess.run(command, capture_output=True)
                                .returncode, 0)

    def test_seabios_options_are_firmware_tristates(self):
        mod = load_module()
        build = mod.OPTION_BY_KEY['BUILD_SEABIOS']
        bootstrap = mod.OPTION_BY_KEY['BOOTSTRAP_I386_TOOLCHAIN']
        self.assertEqual(build.section, 'Firmware')
        self.assertEqual(build.kind, 'choice')
        self.assertEqual(build.default, 'auto')
        self.assertEqual(build.choices, ('auto', 'y', 'n'))
        self.assertEqual(bootstrap.section, 'Firmware')
        self.assertEqual(bootstrap.kind, 'choice')
        self.assertEqual(bootstrap.default, 'auto')
        self.assertEqual(bootstrap.choices, ('auto', 'y', 'n'))
        self.assertIn('auto uses GNU', bootstrap.label)
        prepare = (ROOT / 'scripts/whp-build/prepare-sources.bash').read_text()
        self.assertIn('auto) BOOTSTRAP_I386_TOOLCHAIN=0 ;;', prepare)

    def test_firmware_assembler_and_linker_menu(self):
        mod = load_module()
        schema = (ROOT / 'scripts/whp-config/menu-options.def').read_text()
        values = mod.default_values()
        for key, default, choices, selected in (
            ('BIOS_IRQ_ASM', 'gas', ('gas', 'nasm'), 'nasm'),
            ('SEABIOS_LINKER', 'toolchain', ('toolchain', 'lld', 'gnu'), 'gnu'),
        ):
            option = mod.OPTION_BY_KEY[key]
            self.assertEqual((option.section, option.default, option.choices),
                             ('Firmware', default, choices))
            fields = next(line.split('|') for line in schema.splitlines()
                          if line.startswith(key + '|'))
            self.assertEqual(fields[1:6], ['Firmware', option.label,
                                           'choice', default, ','.join(choices)])
            values[key] = selected
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BIOS_IRQ_ASM='nasm'", assignments)
        self.assertIn("SEABIOS_LINKER='gnu'", assignments)
        self.assertIn("export BIOS_IRQ_ASM", assignments)
        self.assertIn("export SEABIOS_LINKER", assignments)

    def test_firmware_linker_selection_and_make_handoff(self):
        helper = ROOT / 'scripts/whp-build/seabios-linker.bash'
        providers = {
            'gnu': shutil.which('ld.bfd') or shutil.which('gld'),
            'lld': shutil.which('ld.lld') or shutil.which('ld.lld-18'),
        }
        if not all(providers.values()):
            self.skipTest('GNU ld and ELF LLD are required for this test')
        for provider, path in providers.items():
            selected = subprocess.check_output(
                ['bash', str(helper), provider, '', path], text=True).strip()
            self.assertTrue(pathlib.Path(selected).is_file())
            wrong = 'gnu' if provider == 'lld' else 'lld'
            rejected = subprocess.run(
                ['bash', str(helper), wrong, '', path],
                capture_output=True, text=True)
            self.assertNotEqual(rejected.returncode, 0)

        with tempfile.TemporaryDirectory(prefix='whp-seabios-linker-') as tmp:
            root = pathlib.Path(tmp)
            roms = root / 'roms'
            firmware = roms / 'seabios'
            firmware.mkdir(parents=True)
            scripts = root / 'scripts/whp-build'
            scripts.mkdir(parents=True)
            shutil.copyfile(helper, scripts / helper.name)
            for name in ('Makefile', 'seabios-toolchain-id.py'):
                shutil.copyfile(ROOT / 'roms' / name, roms / name)
            (roms / 'config.seabios-256k').write_text('CONFIG_ROM_SIZE=256\n')
            (firmware / 'Makefile').write_text(
                'all: $(OUT)handoff\n'
                'oldnoconfig:\n\t@:\n'
                '$(OUT)handoff:\n'
                '\t@printf "%s\\n" "$(BIOS_IRQ_ASM)" "$(LD)" '
                '"$(SEABIOS_LINKER_PATH)" > $@\n')
            output = root / 'build/firmware/seabios/seabios-256k/handoff'
            stamp = output.parent / '.whp-seabios-source'

            def build(provider, assembler):
                path = providers.get(provider, '')
                command = ['make', '-C', str(roms),
                           'build-seabios-config-seabios-256k',
                           'SEABIOS_CROSS_PREFIX=', 'BIOS_IRQ_ASM=' + assembler,
                           'SEABIOS_LINKER=' + provider,
                           'SEABIOS_LINKER_PATH=' + path]
                result = subprocess.run(command, text=True, capture_output=True)
                self.assertEqual(result.returncode, 0,
                                 result.stdout + result.stderr)
                return output.read_text().splitlines()

            self.assertEqual(build('toolchain', 'gas'), ['gas', 'ld', ''])
            for provider in ('lld', 'gnu'):
                selected = subprocess.check_output(
                    ['bash', str(helper), provider, '', providers[provider]],
                    text=True).strip()
                self.assertEqual(build(provider, 'nasm'),
                                 ['nasm', selected, selected])
                self.assertIn('build_ld=' + selected, stamp.read_text())
                self.assertIn('linker=' + provider, stamp.read_text())
                output.write_text('preserve current link\n')
                self.assertEqual(build(provider, 'nasm'), ['preserve current link'])
                self.assertEqual(build(provider, 'gas'),
                                 ['gas', selected, selected])

    def test_explicit_seabios_settings_export_as_shell_booleans(self):
        mod = load_module()
        values = mod.default_values()
        values['BUILD_SEABIOS'] = 'y'
        values['BOOTSTRAP_I386_TOOLCHAIN'] = 'n'
        assignments = mod.shell_assignments(mod.ConfigState(values), {})
        self.assertIn("BUILD_SEABIOS='1'", assignments)
        self.assertIn("BOOTSTRAP_I386_TOOLCHAIN='0'", assignments)

    def test_auto_seabios_settings_are_not_exported(self):
        mod = load_module()
        assignments = mod.shell_assignments(mod.ConfigState(mod.default_values()), {})
        self.assertNotIn('BUILD_SEABIOS=', assignments)
        self.assertNotIn('BOOTSTRAP_I386_TOOLCHAIN=', assignments)

    def test_seabios_auto_selects_i386_and_x86_64_but_not_8086_target(self):
        # Build-selection contract: an x86_64-only (including deduplicated
        # i386 alias) build must not fall back to QEMU's shipped stock ROM.
        sources = (ROOT / 'scripts/whp-build/prepare-sources.bash').read_text(
            encoding='utf-8')
        self.assertIn(
            '*,i386-softmmu,*|*,x86_64-softmmu,*) BUILD_SEABIOS=1 ;;',
            sources)
        self.assertNotIn('*,x86-softmmu,*) BUILD_SEABIOS=1 ;;', sources)

        meson = (ROOT / 'pc-bios/meson.build').read_text(encoding='utf-8')
        self.assertIn(
            "build_by_default: 'i386-softmmu' in target_dirs or "
            "'x86_64-softmmu' in target_dirs,",
            meson)
        self.assertNotIn("'x86-softmmu' in target_dirs", meson)

        grub = (ROOT / 'scripts/whp-build/prepare-seabios-grub.bash').read_text(
            encoding='utf-8')
        self.assertIn('*,i386-softmmu,*|*,x86_64-softmmu,*)', grub)

        # The 8086 and 8088 boards require a user-specified <=64KiB BIOS.
        original_x86 = (ROOT / 'hw/i386/x86-16bit.c').read_text(
            encoding='utf-8')
        self.assertIn('if (!machine->firmware)', original_x86)
        self.assertIn('X86_16BIT_ROM_SIZE (64 * KiB)', original_x86)

    def test_ct1741_provider_is_a_separate_optional_output(self):
        meson = (ROOT / 'pc-bios/meson.build').read_text(encoding='utf-8')
        self.assertIn("find_program('sdcc', required: false)", meson)
        self.assertIn("find_program('makebin', required: false)", meson)
        self.assertIn("output: 'seabios-ct1741.bin'", meson)
        self.assertIn("alias_target('whp-seabios-ct1741'", meson)
        self.assertIn("output: ['bios.bin', 'bios-256k.bin', "
                      "'bios-microvm.bin', 'ide-isa.rom',", meson)
        self.assertIn("'bios-440bx.bin']", meson)
        driver = (ROOT / 'hw/audio/ct1741-firmware.c').read_text(
            encoding='utf-8')
        self.assertIn('qemu_find_file(QEMU_FILE_TYPE_BIOS,', driver)
        self.assertIn('"seabios-ct1741.bin"', driver)

    def test_vga_provider_publishes_all_variants_out_of_tree(self):
        import shlex

        variants = ('isavga', 'cirrus', 'stdvga', 'vmware', 'qxl',
                    'virtio', 'ramfb', 'bochs-display', 'ati')
        names = ['vgabios.bin'] + [f'vgabios-{v}.bin' for v in variants[1:]]
        meson = (ROOT / 'pc-bios/meson.build').read_text()
        self.assertIn("output: whp_seabios_vga_names", meson)
        self.assertIn("alias_target('whp-seabios-vga'", meson)
        self.assertIn("blobs += whp_seabios_vga_names", meson)
        with tempfile.TemporaryDirectory(prefix='whp-seabios-vga-') as tmp:
            root = pathlib.Path(tmp)
            roms = root / 'roms'
            roms.mkdir()
            scripts = root / 'scripts'
            scripts.mkdir()
            source_blobs = root / 'pc-bios'
            source_blobs.mkdir()
            firmware = root / 'selected-firmware'
            firmware.mkdir()
            output = root / 'generated'
            cache = root / 'cache'
            for path in ('Makefile', 'seabios-toolchain-id.py'):
                shutil.copyfile(ROOT / 'roms' / path, roms / path)
            for variant in variants:
                path = f'config.vga-{variant}'
                shutil.copyfile(ROOT / 'roms' / path, roms / path)
            builder = scripts / 'meson-build-seabios.bash'
            shutil.copyfile(ROOT / 'scripts' / builder.name, builder)
            for name in names:
                (source_blobs / name).write_text('prebuilt ROM\n')
            # Build only the requested video target, not the system BIOS.
            (firmware / 'Makefile').write_text(
                'all:\n\t@exit 1\n'
                'oldnoconfig:\n\t@:\n'
                '$(OUT)vgabios.bin:\n'
                '\t@printf "%s\\n" "$(notdir $(patsubst %/,%,$(OUT)))" > "$@"\n')
            config = root / 'firmware.env'
            settings = {
                'SEABIOS_DIR': str(firmware),
                'SEABIOS_BUILD_ROOT': str(cache),
                'SEABIOS_CROSS_COMPILE': 'test-',
                'MAKE_CMD': shutil.which('make') or 'make',
            }
            config.write_text(''.join(f'{k}={shlex.quote(v)}\n'
                                      for k, v in settings.items()))
            command = ['bash', str(builder), str(config), '--vgabios',
                       *(str(output / name) for name in names)]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(sorted(p.name for p in output.iterdir()),
                             sorted(names))
            for variant, name in zip(variants, names):
                self.assertEqual((output / name).read_text(), f'vga-{variant}\n')
                self.assertEqual((source_blobs / name).read_text(), 'prebuilt ROM\n')
            before = [(output / name).stat().st_mtime_ns for name in names]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(before,
                             [(output / name).stat().st_mtime_ns for name in names])

    def test_clean_seabios_build_skips_recursive_make(self):
        import os
        import shlex

        if not shutil.which('git'):
            self.skipTest('Git required')
        with tempfile.TemporaryDirectory(prefix='whp-seabios-cache-') as tmp:
            root = pathlib.Path(tmp)
            firmware = root / 'firmware'
            firmware.mkdir()
            source = firmware / 'Makefile'
            source.write_text('initial source\n')
            subprocess.run(['git', 'init', '-q', str(firmware)], check=True)
            git = ['git', '-C', str(firmware)]
            subprocess.run(git + ['add', 'Makefile'], check=True)
            subprocess.run(git + ['-c', 'user.name=Test',
                                  '-c', 'user.email=test@example.invalid',
                                  'commit', '-qm', 'initial'], check=True)

            calls = root / 'calls'
            maker = root / 'make'
            maker.write_text(
                '#!/bin/sh\n'
                'for arg; do case "$arg" in SEABIOS_OUTPUT_DIR=*) '
                'out=${arg#*=};; esac; done\n'
                'printf "build\\n" >> "$WHP_TEST_CALLS"\n'
                'test "${WHP_TEST_FAIL:-0}" = 0 || exit 1\n'
                'for name in bios.bin bios-256k.bin bios-microvm.bin '
                'ide-isa.rom; do printf "ROM\\n" > "$out/$name"; done\n')
            maker.chmod(0o755)
            output = root / 'output'
            config = root / 'firmware.env'
            settings = {
                'SEABIOS_DIR': str(firmware),
                'SEABIOS_BUILD_ROOT': str(root / 'cache'),
                'SEABIOS_CROSS_COMPILE': 'test-',
                'MAKE_CMD': str(maker),
            }
            config.write_text(''.join(f'{k}={shlex.quote(v)}\n'
                                      for k, v in settings.items()))
            names = ('bios.bin', 'bios-256k.bin', 'bios-microvm.bin',
                     'ide-isa.rom')
            cmd = ['bash', str(ROOT / 'scripts/meson-build-seabios.bash'),
                   str(config), *(str(output / name) for name in names)]
            env = dict(os.environ, WHP_TEST_CALLS=str(calls),
                       WHP_SEABIOS_FORCE_REBUILD='0')

            def run(count):
                result = subprocess.run(cmd, env=env, check=True,
                                        capture_output=True, text=True)
                self.assertEqual(len(calls.read_text().splitlines()), count,
                                 result.stdout + result.stderr)
                return result.stdout

            self.assertIn('no previous successful cache record', run(1))
            before = [(output / name).stat().st_mtime_ns for name in names]
            self.assertIn('unchanged; reusing', run(1))
            # Outer QEMU scheduling changes must not invoke firmware Make.
            unrelated = {
                'NINJA_STATUS': '[%f/%t] ',
                'NINJA_STATUS_INTERVAL_MS': '900',
                'WHP_OPENBIOS_EDGE_JOBS': '1',
                'JOBS': '8',
                'BUILD_TARGETS': 'qemu-system-x86_64',
                'QEMU_TARGET_LIST': 'x86_64-softmmu',
                'QEMU_X86_FAMILY_LINK': '1',
                'QEMU_HOST_MODULES': 'auto',
            }
            original = env.copy()
            env.update(unrelated)
            self.assertIn('unchanged; reusing', run(1))
            env.clear()
            env.update(original)
            self.assertEqual(before, [(output / name).stat().st_mtime_ns
                                      for name in names])
            (output / names[0]).write_text('corrupt')
            self.assertIn('ROM output checksum changed', run(2))
            self.assertEqual((output / names[0]).read_text(), 'ROM\n')
            (output / names[1]).unlink()
            self.assertIn('missing or unreadable ROM output', run(3))

            source.write_text('local edit\n')
            self.assertIn('input signature unavailable', run(4))
            run(5)
            subprocess.run(git + ['checkout', '--', 'Makefile'], check=True)
            run(6)
            run(6)
            config.write_text(config.read_text() + '# changed config\n')
            self.assertIn('firmware inputs or toolchain changed', run(7))
            maker.write_text(maker.read_text() + '# changed tool\n')
            run(8)
            env['WHP_SEABIOS_FORCE_REBUILD'] = '1'
            self.assertIn('forced rebuild', run(9))
            env['WHP_TEST_FAIL'] = '1'
            self.assertNotEqual(subprocess.run(cmd, env=env,
                                              capture_output=True).returncode, 0)
            del env['WHP_TEST_FAIL']
            env['WHP_SEABIOS_FORCE_REBUILD'] = '0'
            run(11)
            run(11)

            # Firmware compiler/layout overrides must still invalidate.
            env['SEABIOS_CLANG_INLINE_PROFILE'] = 'CompactFlat'
            self.assertIn('firmware inputs or toolchain changed', run(12))
            run(12)

    def test_upi41_rom_staging(self):
        import os

        make = shutil.which('gmake') or shutil.which('make')
        if not make:
            self.skipTest('GNU Make required')
        source = (ROOT / 'roms' / 'Makefile').read_text()
        start = source.index('SEABIOS_UPI41_OUTPUT_DIR ?=')
        end = source.index('.PHONY: bios', start)
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / 'Makefile').write_text(source[start:end])
            image = root / 'local controller.bin'
            image.write_bytes(bytes(1024))
            cache = root / 'cache'
            command = [make, '-C', str(root),
                       f'SEABIOS_BUILD_ROOT={cache}',
                       f'UPI41_ROM={image}']
            for chip in ('8041', '8741'):
                target = f'seabios-upi41-{chip}'
                output = cache / 'upi41' / f'{target}.bin'
                subprocess.run(command + [target], check=True,
                               capture_output=True)
                self.assertEqual(output.read_bytes(), image.read_bytes())
                os.utime(output, ns=(1_000_000_000, 1_000_000_000))
                subprocess.run(command + [target], check=True,
                               capture_output=True)
                self.assertEqual(output.stat().st_mtime_ns, 1_000_000_000)
                for size in (1023, 1025):
                    image.write_bytes(bytes(size))
                    result = subprocess.run(command + [target],
                                            capture_output=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(output.stat().st_size, 1024)
                    self.assertEqual(output.stat().st_mtime_ns, 1_000_000_000)
                image.write_bytes(bytes([1]) * 1024)
                subprocess.run(command + [target], check=True,
                               capture_output=True)
                self.assertEqual(output.read_bytes(), image.read_bytes())

    def test_bios_publication_preserves_unchanged_outputs(self):
        import os

        make = shutil.which('gmake') or shutil.which('make')
        if not make:
            self.skipTest('GNU Make required')
        source = (ROOT / 'roms' / 'Makefile').read_text()
        start = source.index('seabios_publish =')
        end = source.index('# CPU variants', start)
        grub_start = source.index('SEABIOS_GRUB_OUTPUT ?=')
        grub_end = source.index('.PHONY: vgabios', grub_start)
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            cache = root / 'cache'
            output = root / 'output'
            variants = {'seabios-128k': 'bios.bin',
                        'seabios-256k': 'bios-256k.bin',
                        'seabios-microvm': 'bios-microvm.bin',
                        'seabios-grub': 'seabios-grub.ELF'}
            for variant in variants:
                directory = cache / variant
                directory.mkdir(parents=True)
                name = 'bios.bin.elf' if variant == 'seabios-grub' else 'bios.bin'
                (directory / name).write_text(variant)
            (root / 'Makefile').write_text(
                source[start:end] + source[grub_start:grub_end] +
                '\n.PHONY: ide-option-rom\nide-option-rom: ; @:\n'
                'build-seabios-config-%: ; @:\n')
            command = [make, '-C', str(root),
                       f'SEABIOS_BUILD_ROOT={cache}',
                       f'SEABIOS_OUTPUT_DIR={output}',
                       'SEABIOS_GRUB_OUTPUT=seabios-grub.ELF', 'bios',
                       'seabios-grub']
            subprocess.run(command, check=True, capture_output=True)
            for name in variants.values():
                os.utime(output / name, ns=(1_000_000_000, 1_000_000_000))
            subprocess.run(command, check=True, capture_output=True)
            for name in variants.values():
                self.assertEqual((output / name).stat().st_mtime_ns,
                                 1_000_000_000)
            (cache / 'seabios-256k/bios.bin').write_text('changed')
            subprocess.run(command, check=True, capture_output=True)
            self.assertEqual((output / 'bios-256k.bin').read_text(), 'changed')
            self.assertNotEqual((output / 'bios-256k.bin').stat().st_mtime_ns,
                                1_000_000_000)
            self.assertEqual((output / 'bios.bin').stat().st_mtime_ns,
                             1_000_000_000)

    def test_440bx_reuses_generated_256k_bios(self):
        import os
        import shlex

        with tempfile.TemporaryDirectory(prefix='whp-440bx-') as tmp:
            root = pathlib.Path(tmp)
            firmware = root / 'firmware'
            firmware.mkdir()
            (firmware / 'Makefile').touch()
            output = root / 'output'
            maker = root / 'make'
            maker.write_text(
                '#!/bin/sh\n'
                'for arg; do case "$arg" in SEABIOS_OUTPUT_DIR=*) '
                'out=${arg#*=};; esac; done\n'
                'for name in bios.bin bios-microvm.bin ide-isa.rom; do '
                'touch "$out/$name"; done\n'
                'cp "$WHP_TEST_ROM" "$out/bios-256k.bin"\n')
            maker.chmod(0o755)
            source = root / 'rom'
            source.write_bytes(b'A' * 262144)
            config = root / 'firmware.env'
            settings = {
                'SEABIOS_DIR': str(firmware),
                'SEABIOS_BUILD_ROOT': str(root / 'cache'),
                'SEABIOS_CROSS_COMPILE': 'test-',
                'MAKE_CMD': str(maker),
            }
            config.write_text(''.join(f'{k}={shlex.quote(v)}\n'
                                      for k, v in settings.items()))
            names = ('bios.bin', 'bios-256k.bin', 'bios-microvm.bin',
                     'ide-isa.rom', 'bios-440bx.bin')
            cmd = ['bash', str(ROOT / 'scripts/meson-build-seabios.bash'),
                   str(config), *(str(output / name) for name in names)]
            env = dict(os.environ, WHP_TEST_ROM=str(source))
            subprocess.run(cmd, env=env, check=True, capture_output=True)
            bx = output / 'bios-440bx.bin'
            self.assertEqual(bx.read_bytes(), source.read_bytes())
            os.utime(bx, ns=(1_000_000_000, 1_000_000_000))
            subprocess.run(cmd, env=env, check=True, capture_output=True)
            self.assertEqual(bx.stat().st_mtime_ns, 1_000_000_000)
            source.write_bytes(b'B' * 262144)
            subprocess.run(cmd, env=env, check=True, capture_output=True)
            self.assertEqual(bx.read_bytes(), source.read_bytes())
            source.write_bytes(b'invalid')
            result = subprocess.run(cmd, env=env, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'440BX requires a generated 256 KiB', result.stderr)
            self.assertEqual(bx.read_bytes(), b'B' * 262144)

    def test_firmware_bundle_links_follow_provider_switch(self):
        import json
        import os
        import shlex
        import sys

        with tempfile.TemporaryDirectory(prefix='whp-firmware-links-') as tmp:
            root = pathlib.Path(tmp)
            prebuilt = root / 'prebuilt' / 'vgabios.bin'
            generated = root / 'generated' / 'vgabios.bin'
            dest = '/share/qemu/vgabios.bin'
            manifest = root / 'installed.json'
            introspect = root / 'introspect.py'
            introspect.write_text(
                'from pathlib import Path\n'
                'print(Path("installed.json").read_text())\n')
            env = dict(os.environ, MESONINTROSPECT=shlex.join(
                [sys.executable, str(introspect)]))
            script = ROOT / 'scripts/symlink-install-tree.py'
            link = root / 'qemu-bundle/share/qemu/vgabios.bin'
            for source in (prebuilt, generated, prebuilt):
                manifest.write_text(json.dumps({str(source): dest}))
                subprocess.run([sys.executable, str(script)], cwd=root,
                               env=env, check=True, capture_output=True)
                self.assertTrue(link.is_symlink())
                self.assertEqual(os.readlink(link), str(source))
                inode = link.lstat().st_ino
                subprocess.run([sys.executable, str(script)], cwd=root,
                               env=env, check=True, capture_output=True)
                self.assertEqual(link.lstat().st_ino, inode)
            self.assertEqual(list(link.parent.glob('.qemu-link-*')), [])

    def test_seabios_cross_toolchain_remains_i386_not_x86_64(self):
        build = (ROOT / 'scripts/whp-build/configure-seabios.bash').read_text(
            encoding='utf-8')
        self.assertIn('i386-none-elf', build)
        self.assertIn('SEABIOS_CROSS_COMPILE', build)
        firmware = (ROOT / 'roms/config.seabios-256k').read_text(
            encoding='utf-8')
        self.assertIn('CONFIG_ROM_SIZE=256', firmware)

    def test_128k_clang_size_profile_is_target_scoped(self):
        makefile = (ROOT / 'roms' / 'Makefile').read_text(encoding='utf-8')
        self.assertIn(
            'build-seabios-config-seabios-128k: export '
            'SEABIOS_CLANG_SIZE_OPT ?= OzSegmented',
            makefile,
        )
        self.assertNotIn(
            'build-seabios-config-seabios-256k: export '
            'SEABIOS_CLANG_SIZE_OPT',
            makefile,
        )
        self.assertNotIn(
            'build-seabios-config-seabios-microvm: export '
            'SEABIOS_CLANG_SIZE_OPT',
            makefile,
        )

    def test_seabios_cross_prefix_preference(self):
        import os

        make = shutil.which('gmake') or shutil.which('make')
        if not make:
            self.skipTest('GNU Make required')
        with tempfile.TemporaryDirectory(prefix='whp-firmware-prefix-') as tmp:
            root = pathlib.Path(tmp)
            partial, complete = root / 'partial', root / 'complete'
            partial.mkdir()
            complete.mkdir()
            tools = ('gcc', 'cpp', 'as', 'ld', 'objcopy', 'objdump', 'strip', 'nm')

            def install(directory, prefix, names):
                for name in names:
                    path = directory / (prefix + name)
                    # Simulate the compiler identity and ELF probe, not a real ROM.
                    path.write_text('#!/bin/sh\n'
                                    'case "$*" in\n'
                                    '  --version) echo GNU tool ;;\n'
                                    '  *-dM*) printf "#define __GNUC__ 14\\n#define __i386__ 1\\n" ;;\n'
                                    '  -f*) echo elf32-i386 ;;\n'
                                    '  -P*) echo "whp_seabios_probe T 0 4" ;;\n'
                                    'esac\nexit 0\n')
                    path.chmod(0o755)

            install(partial, 'i386-none-elf-', ('gcc',))
            install(complete, 'i386-none-elf-', tools)
            install(complete, 'i586-none-elf-', ('gcc',))
            i386 = str(complete / 'i386-none-elf-')
            i586 = str(complete / 'i586-none-elf-')
            env = dict(os.environ, PATH=os.pathsep.join(
                (str(partial), str(complete), os.environ['PATH'])))
            for key in ('SEABIOS_CROSS_PREFIX', 'SEABIOS_I586_CROSS_PREFIX',
                        'SEABIOS_CPU_PROFILE', 'MAKEFLAGS', 'MFLAGS',
                        'GNUMAKEFLAGS', 'MAKEOVERRIDES', 'MAKEFILES'):
                env.pop(key, None)
            probe = root / 'probe.mk'
            probe.write_text(
                '.PHONY: probe\nprobe:\n'
                '\t@printf "%s\\n" "$(SEABIOS_BUILD_CROSS_PREFIX)"\n')

            def select(*args):
                return subprocess.check_output(
                    [make, '--no-print-directory', '-f',
                     str(ROOT / 'roms' / 'Makefile'), '-f', str(probe),
                     'probe', *args], cwd=root, env=env, text=True).strip()

            self.assertEqual(select(), i386)
            self.assertEqual(select('SEABIOS_CPU_PROFILE=pentium'), i386)
            install(complete, 'i586-none-elf-', tools)
            self.assertEqual(select(), i386)
            for profile in ('pentium', 'pentium-mmx'):
                self.assertEqual(select('SEABIOS_CPU_PROFILE=' + profile), i586)
            (complete / 'i586-none-elf-ld').chmod(0o644)
            self.assertEqual(select('SEABIOS_CPU_PROFILE=pentium'), i386)
            self.assertEqual(select('SEABIOS_CROSS_PREFIX='), '')
            self.assertEqual(select('SEABIOS_CROSS_PREFIX=external-'),
                             'external-')
            self.assertEqual(select('SEABIOS_CPU_PROFILE=pentium',
                                    'SEABIOS_I586_CROSS_PREFIX=custom-'),
                             'custom-')

    def test_pc_bios_uses_ata_dma_but_isapc_stays_conservative(self):
        normal = (ROOT / 'roms' / 'config.seabios-256k').read_text(encoding='utf-8')
        isapc = (ROOT / 'roms' / 'config.seabios-128k').read_text(encoding='utf-8')
        self.assertIn('CONFIG_ATA_DMA=y', normal)
        self.assertIn('CONFIG_ATA_DMA=n', isapc)
        self.assertIn('CONFIG_ATA_PIO32=y', normal)
        self.assertIn('CONFIG_ATA_PIO32=n', isapc)

    def test_external_ide_core_is_explicit_only(self):
        def options(name):
            return dict(line.split('=', 1) for line in
                        (ROOT / 'roms' / name).read_text().splitlines()
                        if line.startswith('CONFIG_'))
        normal = options('config.seabios-128k')
        external = options('config.seabios-128k-external-ide')
        expected = dict(normal, CONFIG_ATA='n', CONFIG_OPTIONROMS='y',
                        CONFIG_DRIVES='y', CONFIG_FLOPPY='y')
        self.assertEqual(external, expected)
        self.assertEqual(normal.get('CONFIG_ATA'), 'y')
        makefile = (ROOT / 'roms' / 'Makefile').read_text()
        default_rule = makefile.split('\nbios: ', 1)[1].split('\n\n', 1)[0]
        self.assertNotIn('seabios-external-ide', default_rule)
        self.assertIn('seabios-128k/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios.bin',
                      default_rule)
        self.assertNotIn('seabios-128k-external-ide/bios.bin', default_rule)
        self.assertIn('bios-128k-external-ide.bin', makefile)

    def test_clang_profile_change_invalidates_cached_firmware(self):
        with tempfile.TemporaryDirectory(prefix='whp-seabios-profile-') as tmp:
            root = pathlib.Path(tmp)
            roms = root / 'roms'
            firmware = roms / 'seabios'
            firmware.mkdir(parents=True)
            shutil.copyfile(ROOT / 'roms' / 'Makefile', roms / 'Makefile')
            shutil.copyfile(ROOT / 'roms' / 'seabios-toolchain-id.py',
                            roms / 'seabios-toolchain-id.py')
            (roms / 'config.seabios-128k').write_text(
                'CONFIG_ROM_SIZE=128\n', encoding='utf-8')

            (firmware / 'Makefile').write_text(
                'all: $(OUT)bios.bin\n'
                'oldnoconfig:\n\t@:\n'
                '$(OUT)bios.bin: payload\n'
                '\t@mkdir -p $(dir $@)\n'
                '\t@printf "%s\\n%s\\n" '
                '"$(SEABIOS_CLANG_SIZE_OPT)" "$(CROSS_PREFIX)" > $@\n'
                '\t@printf "%s\\n" "$(ROM_FLAT_SIZE_PROFILE)" '
                '> "$(OUT)flat-profile"\n',
                encoding='utf-8')
            (firmware / 'payload').write_text('source\n', encoding='utf-8')
            for cmd in (
                ('init', '-q'),
                ('config', 'user.name', 'WHP Test'),
                ('config', 'user.email', 'whp@example.invalid'),
                ('add', '.'),
                ('commit', '-qm', 'fake firmware'),
            ):
                subprocess.run(['git', *cmd], cwd=firmware, check=True)

            output = root / 'build/firmware/seabios/seabios-128k/bios.bin'

            def build(profile, cross_prefix='', elf_split='0',
                      inline_profile='Default', padding_profile='Default',
                      *extra):
                result = subprocess.run(
                    ['make', 'build-seabios-config-seabios-128k',
                     'SEABIOS_CLANG_SIZE_OPT=' + profile,
                     'SEABIOS_CROSS_PREFIX=' + cross_prefix,
                     'SEABIOS_CLANG_ELF_SPLIT=' + elf_split,
                     'SEABIOS_CLANG_INLINE_PROFILE=' + inline_profile,
                     'SEABIOS_CLANG_PADDING_PROFILE=' + padding_profile,
                     *extra],
                    cwd=roms, capture_output=True, text=True,
                )
                self.assertEqual(result.returncode, 0,
                                 result.stdout + result.stderr)

            build('OzSegmented')
            self.assertEqual(output.read_text(), 'OzSegmented\n\n')
            stamp = output.parent / '.whp-seabios-source'
            self.assertIn('clang_elf_split=0', stamp.read_text().splitlines())
            self.assertEqual(list(output.parent.glob('.whp-seabios-source.new.*')), [])
            self.assertFalse((roms / 'mp').exists())
            output.write_text('preserve incremental build\n')
            build('OzSegmented')
            self.assertEqual(output.read_text(), 'preserve incremental build\n')
            build('Oz16Only')
            self.assertEqual(output.read_text(), 'Oz16Only\n\n')
            build('Os')
            self.assertEqual(output.read_text(), 'Os\n\n')
            build('Os', 'alternate-')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            output.write_text('stale before ELF split\n')
            build('Os', 'alternate-', '1')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            self.assertIn('clang_elf_split=1', stamp.read_text().splitlines())
            output.write_text('preserve ELF split incremental build\n')
            build('Os', 'alternate-', '1')
            self.assertEqual(output.read_text(), 'preserve ELF split incremental build\n')
            build('Os', 'alternate-', '1', 'CompactFlat')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            self.assertIn('clang_inline_profile=CompactFlat', stamp.read_text().splitlines())
            output.write_text('stale before padding profile\n')
            build('Os', 'alternate-', '1', 'CompactFlat', 'CompactCode')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            self.assertIn('clang_padding_profile=CompactCode', stamp.read_text().splitlines())
            output.write_text('stale before required-only profile\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            self.assertIn('clang_inline_profile=RequiredOnlyFlat', stamp.read_text().splitlines())

            # Changing the flat-code size experiment must invalidate the
            # outer variant cache and reach the nested firmware make.
            flat = output.parent / 'flat-profile'
            self.assertEqual(flat.read_text(), 'default\n')
            output.write_text('stale before flat size profile\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode',
                  'SEABIOS_FLAT_SIZE_PROFILE=stringops')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            self.assertEqual(flat.read_text(), 'stringops\n')
            self.assertIn('flat_size_profile=stringops', stamp.read_text().splitlines())
            output.write_text('preserve flat experiment\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode',
                  'SEABIOS_FLAT_SIZE_PROFILE=stringops')
            self.assertEqual(output.read_text(), 'preserve flat experiment\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode')
            self.assertEqual(flat.read_text(), 'default\n')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')

            # Debug-policy changes and explicit force rebuilds must reach
            # the variant object cache, not just the Meson output cache.
            output.write_text('stale before debug change\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode',
                  'BIOS_DEBUG_INFO=1')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            self.assertIn('debug_info=1', stamp.read_text().splitlines())
            output.write_text('unchanged debug profile\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode',
                  'BIOS_DEBUG_INFO=1')
            self.assertEqual(output.read_text(), 'unchanged debug profile\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode',
                  'BIOS_DEBUG_INFO=1', 'WHP_SEABIOS_FORCE_REBUILD=1')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')
            output.write_text('stale after build rule change\n')
            with (roms / 'Makefile').open('a') as rules:
                rules.write('\n# changed build rules\n')
            build('Os', 'alternate-', '1', 'RequiredOnlyFlat', 'CompactCode',
                  'BIOS_DEBUG_INFO=1')
            self.assertEqual(output.read_text(), 'Os\nalternate-\n')

            # A compiler update in place must invalidate the firmware even
            # when the path and profile have not changed.
            tools = root / 'tools'
            tools.mkdir()
            prefix = str(tools / 'i386-none-elf-')
            compiler = pathlib.Path(prefix + 'gcc')
            compiler.write_text('#!/bin/sh\nexit 0\n')
            compiler.chmod(0o700)
            build('Os', prefix)
            first = stamp.read_text()
            output.write_text('preserve current toolchain\n')
            build('Os', prefix)
            self.assertEqual(output.read_text(), 'preserve current toolchain\n')
            compiler.write_text('#!/bin/sh\nexit 1\n')
            build('Os', prefix)
            self.assertEqual(output.read_text(), 'Os\n' + prefix + '\n')
            self.assertNotEqual(first, stamp.read_text())
            self.assertIn('toolchain_id=', stamp.read_text())

            self.assertEqual(list(output.parent.glob('.whp-seabios-source.new.*')), [])

    def test_explicit_source_and_tool_handoff(self):
        with tempfile.TemporaryDirectory(prefix='whp-seabios-handoff-') as tmp:
            root = pathlib.Path(tmp)
            roms = root / 'roms'
            roms.mkdir()
            firmware = root / 'selected-firmware'
            firmware.mkdir()
            shutil.copyfile(ROOT / 'roms' / 'Makefile', roms / 'Makefile')
            shutil.copyfile(ROOT / 'roms' / 'seabios-toolchain-id.py',
                            roms / 'seabios-toolchain-id.py')
            (roms / 'config.seabios-128k').write_text('CONFIG_ROM_SIZE=128\n')
            (firmware / 'Makefile').write_text(
                'all:\n\t@printf "%s\\n" "$(CC)" "$(HOSTCC)" "$(LD)" '
                '"$(ROM_LAYOUT_VARIANT)" > "$(OUT)handoff"\n'
                'oldnoconfig:\n\t@:\n')
            result = subprocess.run([
                'make', '-C', str(roms), 'build-seabios-config-seabios-128k',
                'SEABIOS_SOURCE_DIR=' + str(firmware),
                'SEABIOS_CROSS_PREFIX=i386-none-elf-',
                'SEABIOS_HOSTCC=host-cc', 'CC=wrong-cc', 'LD=wrong-ld',
            ], text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            handoff = root / 'build/firmware/seabios/seabios-128k/handoff'
            self.assertEqual(handoff.read_text().splitlines(), [
                'i386-none-elf-gcc', 'host-cc', 'i386-none-elf-ld', 'seabios-128k',
            ])

    def test_new_firmware_revision_replaces_stale_make_dependencies(self):
        with tempfile.TemporaryDirectory(prefix='whp-seabios-revision-') as tmp:
            root = pathlib.Path(tmp)
            roms = root / 'roms'
            firmware = roms / 'seabios'
            firmware.mkdir(parents=True)
            (root / 'pc-bios').mkdir()
            shutil.copyfile(ROOT / 'roms' / 'Makefile', roms / 'Makefile')
            shutil.copyfile(ROOT / 'roms' / 'seabios-toolchain-id.py',
                            roms / 'seabios-toolchain-id.py')
            (roms / 'config.vga-cirrus').write_text('CONFIG_VGA_CIRRUS=y\n')

            def git(*args):
                subprocess.run(['git', *args], cwd=firmware, check=True)

            def build():
                result = subprocess.run(
                    ['make', 'seavgabios-cirrus', 'SEABIOS_CROSS_PREFIX='],
                    cwd=roms, capture_output=True, text=True,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            git('init', '-q')
            git('config', 'user.name', 'WHP Test')
            git('config', 'user.email', 'whp@example.invalid')
            (firmware / 'Makefile').write_text(
                'all: $(OUT)vgabios.bin\n'
                'oldnoconfig:\n\t@:\n'
                '$(OUT)vgabios.bin: payload\n'
                '\tcp payload $@\n'
                '\t@if test -f old.h; then printf "%s: old.h\\n" "$@" > $(OUT)pin.d; fi\n'
                '-include $(OUT)pin.d\n'
            )
            (firmware / 'old.h').touch()
            (firmware / 'payload').write_text('old firmware\n')
            git('add', '.')
            git('commit', '-qm', 'old firmware')
            build()
            output = root / 'pc-bios' / 'vgabios-cirrus.bin'
            cache = root / 'build' / 'firmware' / 'seabios' / 'vga-cirrus'
            self.assertEqual(output.read_text(), 'old firmware\n')
            dependency = cache / 'pin.d'
            self.assertIn('old.h', dependency.read_text())
            before = dependency.read_text() + '# Retained when the cache is reused.\n'
            dependency.write_text(before)
            build()
            self.assertEqual(dependency.read_text(), before)

            other_variant = cache.parent / 'seabios-128k'
            other_variant.mkdir()
            other_output = other_variant / 'bios.bin'
            other_output.write_text('other variant\n')
            git('rm', '-q', 'old.h')
            (firmware / 'payload').write_text('new firmware\n')
            git('commit', '-qam', 'new firmware')
            build()
            self.assertEqual(output.read_text(), 'new firmware\n')
            self.assertFalse(dependency.exists())
            self.assertEqual(other_output.read_text(), 'other variant\n')


if __name__ == '__main__':
    unittest.main()
