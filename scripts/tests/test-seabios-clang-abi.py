#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import os
import pathlib
import re
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
HELPER = ROOT / 'scripts' / 'whp-build' / 'seabios-clang-gcc.bash'
SHF_MERGE = 0x10


def elf32_sections(path: pathlib.Path) -> dict[str, int]:
    data = path.read_bytes()
    if data[:6] != b'\x7fELF\x01\x01':
        raise AssertionError(f'expected little-endian ELF32: {path}')
    if struct.unpack_from('<H', data, 18)[0] != 3:
        raise AssertionError(f'expected EM_386: {path}')

    shoff = struct.unpack_from('<I', data, 32)[0]
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 46)

    def section(index: int) -> tuple[int, ...]:
        offset = shoff + index * shentsize
        return struct.unpack_from('<IIIIIIIIII', data, offset)

    names_hdr = section(shstrndx)
    names = data[names_hdr[4]:names_hdr[4] + names_hdr[5]]

    def name_at(offset: int) -> str:
        end = names.find(b'\0', offset)
        if end < 0:
            end = len(names)
        return names[offset:end].decode('utf-8')

    result: dict[str, int] = {}
    for index in range(1, shnum):
        hdr = section(index)
        result[name_at(hdr[0])] = hdr[2]
    return result


def elf32_section_bytes(path: pathlib.Path, name: str) -> bytes:
    data = path.read_bytes()
    if data[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<H', data, 18)[0] != 3:
        raise AssertionError(f'expected little-endian ELF32/i386: {path}')
    shoff = struct.unpack_from('<I', data, 32)[0]
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 46)
    headers = [struct.unpack_from('<IIIIIIIIII', data, shoff + i * shentsize)
               for i in range(shnum)]
    names_hdr = headers[shstrndx]
    names = data[names_hdr[4]:names_hdr[4] + names_hdr[5]]
    for hdr in headers:
        if names[hdr[0]:].split(b'\0', 1)[0].decode('utf-8') == name:
            return data[hdr[4]:hdr[4] + hdr[5]]
    raise AssertionError(f'missing ELF section {name}: {path}')


def function_assembly(text: str, symbol: str) -> str:
    match = re.search(
        rf'^{re.escape(symbol)}:.*?^\.Lfunc_end[0-9]+:',
        text,
        flags=re.MULTILINE | re.DOTALL,
    )
    if not match:
        raise AssertionError(f'missing assembly body for {symbol}')
    return match.group(0)


class SeaBiosClangAbiTests(unittest.TestCase):
    def setUp(self):
        self.clang = shutil.which('clang')
        if not self.clang:
            self.skipTest('clang is unavailable')
        if not HELPER.is_file():
            self.fail(f'missing SeaBIOS Clang ABI helper: {HELPER}')

    def make_prefix(self, root: pathlib.Path) -> pathlib.Path:
        prefix = root / 'toolchain'
        (prefix / 'bin').mkdir(parents=True)
        (prefix / 'llvm' / 'bin').mkdir(parents=True)
        (prefix / 'bin' / 'i386-none-elf-gcc').write_bytes(HELPER.read_bytes())
        (prefix / 'bin' / 'i386-none-elf-gcc').chmod(0o755)
        (prefix / 'llvm' / 'bin' / 'clang').symlink_to(self.clang)
        return prefix

    def test_legacy_firmware_prefixes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            i386 = prefix / 'bin' / 'i386-none-elf-gcc'
            compilers = [i386]
            for cpu in ('i486', 'i586', 'i686'):
                compiler = prefix / 'bin' / (cpu + '-none-elf-gcc')
                compiler.symlink_to(i386.name)
                compilers.append(compiler)
            source = root / 'cpu.c'
            source.write_text(
                '#if defined(__SSE__) || defined(__SSE2__)\n'
                '#error Unexpected SIMD baseline\n#endif\n'
                '#if defined(__i486__) != defined(EXPECT_I486) || '
                'defined(__i586__) != defined(EXPECT_I586) || '
                'defined(__i686__) != defined(EXPECT_I686)\n'
                '#error Wrong default CPU generation\n#endif\n'
                '_Static_assert(__SIZEOF_POINTER__ == 4, "ELF32 ABI");\n'
                'const char *probe(void) { return "CPU profile"; }\n',
                encoding='utf-8')
            for compiler in compilers:
                for mode in ('-m16', '-m32'):
                    for split in (False, True):
                        with self.subTest(compiler=compiler.name, mode=mode,
                                          split=split):
                            output = root / 'cpu.o'
                            cpu = compiler.name.split('-')[0]
                            extra = ['-DEXPECT_' + cpu.upper()]
                            if split:
                                extra += ['-fno-merge-constants']
                            result = subprocess.run(
                                [str(compiler), mode, '-ffreestanding',
                                 '-fno-pic', '-fno-pie', *extra,
                                 '-c', str(source), '-o', str(output)],
                                capture_output=True, text=True, check=False)
                            self.assertEqual(result.returncode, 0, result.stderr)
                            self.assertIn('.text', elf32_sections(output))
            for flag in ('-m64', '--target=x86_64-none-elf', '-march=native'):
                result = subprocess.run(
                    [str(compilers[-1]), flag, '-c', str(source),
                     '-o', str(root / 'bad.o')],
                    capture_output=True, text=True, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('incompatible firmware target option',
                              result.stderr)

    def compile(self, compiler: pathlib.Path, source: pathlib.Path,
                output: pathlib.Path, *extra: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run([
            str(compiler), '-m32', '-march=i386', '-ffreestanding',
            '-fno-pic', '-fno-pie', *extra,
            '-c', str(source), '-o', str(output),
        ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)

    def test_reassembly_preserves_effective_x86_mode(self):
        # Simulate assembly output that relies on the compiler's initial mode.
        # Explicit mode changes inside the stream must remain authoritative.
        fixture = ('.text\nmovw $0x1234, %ax\nretw\n'
                   '.code32\nmovw $0x1234, %ax\nretw\n'
                   '.code16\nmovw $0x1234, %ax\nretw\n')
        word16 = bytes.fromhex('b83412c3')
        word32 = bytes.fromhex('66b8341266c3')
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            clang = prefix / 'llvm' / 'bin' / 'clang'
            clang.unlink()
            clang.write_text(
                '#!/usr/bin/env python3\n'
                'import os, pathlib, sys\n'
                'args = sys.argv[1:]\n'
                'if "-S" in args:\n'
                f'    pathlib.Path(args[args.index("-o") + 1]).write_text({fixture!r})\n'
                'else:\n'
                f'    os.execv({self.clang!r}, [{self.clang!r}, *args])\n',
                encoding='utf-8',
            )
            clang.chmod(0o755)
            source = root / 'width.c'
            source.write_text('void width(void) {}\n', encoding='utf-8')
            output = root / 'width.o'
            for modes, expected in (
                (['-m32', '-m16'], word16),
                (['-m16', '-m32'], word32),
                ([], word32),
            ):
                with self.subTest(modes=modes):
                    result = subprocess.run([
                        str(compiler), '-fno-merge-constants', *modes,
                        '-c', str(source), '-o', str(output),
                    ], text=True, capture_output=True, check=False)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(elf32_section_bytes(output, '.text'),
                                     expected + word32 + word16)

    def test_explicit_oz_profile_is_forwarded_without_changing_abi(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            source = root / 'size-profile.c'
            output = root / 'size-profile.o'
            source.write_text(
                'int size_profile(int x) { return x * 17 + 3; }\n',
                encoding='utf-8',
            )
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            env = dict(os.environ)
            env['SEABIOS_CLANG_SIZE_OPT'] = 'Oz'
            result = subprocess.run([
                str(compiler), '-Os', '-ffreestanding', '-fno-merge-constants',
                '-c', str(source), '-o', str(output),
            ], text=True, capture_output=True, check=False, env=env)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('.text', elf32_sections(output))
            self.assertEqual(output.read_bytes()[:4], bytes.fromhex('7f454c46'))

            env['SEABIOS_CLANG_SIZE_OPT'] = 'O3'
            rejected = subprocess.run([
                str(compiler), '-Os', '-c', str(source), '-o', str(output),
            ], text=True, capture_output=True, check=False, env=env)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn('SEABIOS_CLANG_SIZE_OPT must be Os, Oz, OzSegmented, or Oz16Only',
                          rejected.stderr)

    def test_segmented_size_profile_leaves_flat_code_at_os(self):
        with tempfile.TemporaryDirectory() as tmp:
            prefix = self.make_prefix(pathlib.Path(tmp))
            clang = prefix / 'llvm' / 'bin' / 'clang'
            clang.unlink()
            clang.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n',
                             encoding='utf-8')
            clang.chmod(0o755)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            env = dict(os.environ)
            env['SEABIOS_CLANG_SIZE_OPT'] = 'OzSegmented'

            for mode_args, expected in (
                (['-DMODE16=1', '-DMODESEGMENT=1'], '-Oz'),
                (['-DMODE16=0', '-DMODESEGMENT=1'], '-Oz'),
                (['-DMODE16=0', '-DMODESEGMENT=0'], '-Os'),
            ):
                result = subprocess.run([
                    str(compiler), '-Os', *mode_args,
                    '-E', '-xc', '/dev/null',
                ], text=True, capture_output=True, check=False, env=env)
                self.assertEqual(result.returncode, 0, result.stderr)
                flags = result.stdout.splitlines()
                self.assertIn(expected, flags)
                self.assertNotIn('-Os' if expected == '-Oz' else '-Oz',
                                 flags)

    def test_16bit_only_size_profile_preserves_32bit_codegen_level(self):
        with tempfile.TemporaryDirectory() as tmp:
            prefix = self.make_prefix(pathlib.Path(tmp))
            clang = prefix / 'llvm' / 'bin' / 'clang'
            clang.unlink()
            clang.write_text('#!/bin/sh\nprintf "%s\n" "$@"\n',
                             encoding='utf-8')
            clang.chmod(0o755)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            env = dict(os.environ)
            env['SEABIOS_CLANG_SIZE_OPT'] = 'Oz16Only'

            for mode_args, expected in (
                (['-DMODE16=1', '-DMODESEGMENT=1'], '-Oz'),
                (['-DMODESEGMENT=1', '-DMODE16=1'], '-Oz'),
                (['-DMODE16=0', '-DMODESEGMENT=1'], '-Os'),
                (['-DMODE16=0', '-DMODESEGMENT=0'], '-Os'),
            ):
                result = subprocess.run([
                    str(compiler), '-Os', *mode_args,
                    '-E', '-xc', '/dev/null',
                ], text=True, capture_output=True, check=False, env=env)
                self.assertEqual(result.returncode, 0, result.stderr)
                flags = result.stdout.splitlines()
                self.assertIn(expected, flags)
                self.assertNotIn('-Os' if expected == '-Oz' else '-Oz',
                                 flags)

    def test_freestanding_elf_triple_keeps_frame_pointer_omission(self):
        # A bare-metal i386 target defaults to frame pointers under Clang.
        # SeaBIOS explicitly omits them: losing the flag bloats every call.
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'firmware-frame.c'
            source.write_text(
                'int firmware_increment(int value) { return value + 1; }\n',
                encoding='utf-8')
            env = dict(os.environ)
            env['SEABIOS_CLANG_SIZE_OPT'] = 'Oz16Only'

            for mode_args, mode16 in (
                (['-DMODE16=0', '-DMODESEGMENT=0'], False),
                (['-DMODE16=0', '-DMODESEGMENT=1'], False),
                (['-DMODE16=1', '-DMODESEGMENT=1', '-m16'], True),
            ):
                suffix = '16' if mode16 else (
                    '32seg' if '-DMODESEGMENT=1' in mode_args else '32flat')
                asm = root / f'firmware-{suffix}.s'
                obj = root / f'firmware-{suffix}.o'
                options = [
                    '-Os', '-m32', '-march=i386', '-mregparm=3',
                    '-mpreferred-stack-boundary=2',
                    '-ffreestanding', '-fno-pic', '-fno-pie',
                    '-fomit-frame-pointer', '-freg-struct-return',
                    '-fno-merge-constants', *mode_args,
                ]
                cmd = [str(compiler), *options]
                result = subprocess.run(
                    [*cmd, '-S', '-c', str(source), '-o', str(asm)],
                    text=True, capture_output=True, check=False, env=env)
                self.assertEqual(result.returncode, 0, result.stderr)
                assembly = asm.read_text(encoding='utf-8')
                body = function_assembly(assembly, 'firmware_increment')
                self.assertNotRegex(body, r'\bpushl\s+%ebp\b')
                self.assertNotRegex(body, r'\bmovl\s+%esp,\s*%ebp\b')
                self.assertEqual('.code16' in assembly, mode16)

                compiled = subprocess.run(
                    [*cmd, '-c', str(source), '-o', str(obj)],
                    text=True, capture_output=True, check=False, env=env)
                self.assertEqual(compiled.returncode, 0, compiled.stderr)
                self.assertIn('.text', elf32_sections(obj))

    def test_compact_flat_inliner_preserves_mandatory_inline(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            clang = prefix / 'llvm' / 'bin' / 'clang'
            clang.unlink()
            log = root / 'arguments'
            clang.write_text(
                '#!/usr/bin/env python3\n'
                'import json, os, sys\n'
                f'with open({str(log)!r}, "a") as f:\n'
                '    f.write(json.dumps(sys.argv[1:]) + "\\n")\n'
                f'os.execv({self.clang!r}, [{self.clang!r}, *sys.argv[1:]])\n',
                encoding='utf-8')
            clang.chmod(0o755)
            source = root / 'inline.c'
            source.write_text(
                'static __attribute__((always_inline)) inline int required(int x) '
                '{ return x + 1; }\n'
                '__attribute__((noinline)) int retained(int x) { return x + 2; }\n'
                'int run(int x) { return retained(required(x)); }\n',
                encoding='utf-8')
            import json
            env = dict(os.environ)
            env['SEABIOS_CLANG_ELF_SPLIT'] = '0'
            for profile, mode, optimize, expected in (
                ('Default', '0', '-Os', False),
                ('CompactFlat', '0', '-Os', True),
                ('CompactFlat', '1', '-Os', False),
                ('CompactFlat', '0', '-O0', False),
            ):
                with self.subTest(profile=profile, mode=mode, optimize=optimize):
                    env['SEABIOS_CLANG_INLINE_PROFILE'] = profile
                    log.write_text('')
                    output = root / 'inline.s'
                    result = subprocess.run([
                        str(compiler), '-m32', '-march=i386', optimize,
                        '-DMODESEGMENT=' + mode, '-ffreestanding',
                        '-fno-pic', '-fno-pie', '-fno-merge-constants',
                        '-S', '-c', str(source), '-o', str(output),
                    ], env=env, text=True, capture_output=True, check=False)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    args = json.loads(log.read_text().splitlines()[0])
                    for flag in ('-inline-threshold=5', '-inlinehint-threshold=5'):
                        self.assertEqual(flag in args, expected)
                    body = function_assembly(output.read_text(), 'run')
                    self.assertNotRegex(body, r'\bcall[l]?\s+required')
                    self.assertRegex(body, r'\b(?:call[l]?|jmp[l]?)\s+retained')

    def test_required_only_flat_distinguishes_inline_attributes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'inline.c'
            source.write_text(
                'static inline __attribute__((always_inline)) int required(int x) '
                '{ return x + 1; }\n'
                'static inline int optional(int x) { return x + 2; }\n'
                '__attribute__((noinline)) int boundary(int x) { return x + 3; }\n'
                'int run(int x) { return boundary(optional(required(x))); }\n',
                encoding='utf-8')
            env = dict(os.environ)
            env['SEABIOS_CLANG_ELF_SPLIT'] = '0'
            env['SEABIOS_CLANG_PADDING_PROFILE'] = 'Default'
            env['SEABIOS_CLANG_SIZE_OPT'] = 'Os'
            for profile, mode, optional_call in (
                ('Default', '0', False),
                ('RequiredOnlyFlat', '0', True),
                ('RequiredOnlyFlat', '1', False),
            ):
                with self.subTest(profile=profile, mode=mode):
                    env['SEABIOS_CLANG_INLINE_PROFILE'] = profile
                    output = root / 'inline.s'
                    result = subprocess.run([
                        str(compiler), '-m32', '-march=i386', '-Os',
                        '-DMODE16=0', '-DMODESEGMENT=' + mode,
                        '-ffreestanding', '-fno-pic', '-fno-pie',
                        '-fno-merge-constants', '-S', str(source), '-o', str(output),
                    ], env=env, text=True, capture_output=True, check=False)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    body = function_assembly(output.read_text(), 'run')
                    self.assertNotRegex(body, r'\b(?:calll?|jmpl?)\s+required\b')
                    self.assertRegex(body, r'\b(?:calll?|jmpl?)\s+boundary\b')
                    self.assertEqual(bool(re.search(
                        r'\b(?:calll?|jmpl?)\s+optional\b', body)), optional_call)

    def test_compact_code_alignment_preserves_explicit_attributes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'alignment.c'
            source.write_text(
                'int normal(int x) { return x + 1; }\n'
                '__attribute__((aligned(16))) int pinned(int x) { return x + 2; }\n',
                encoding='utf-8')
            env = dict(os.environ)
            env['SEABIOS_CLANG_PADDING_PROFILE'] = 'CompactCode'
            env['SEABIOS_CLANG_ELF_SPLIT'] = '0'
            env['SEABIOS_CLANG_INLINE_PROFILE'] = 'Default'
            for name, mode in (('ccode16.o', '-m16'),
                               ('code32seg.o', '-m32'),
                               ('ccode32flat.o', '-m32')):
                with self.subTest(unit=name):
                    output = root / name
                    result = subprocess.run([
                        str(compiler), mode, '-march=i386', '-Os',
                        '-ffreestanding', '-ffunction-sections',
                        '-fno-merge-constants', '-c', str(source),
                        '-o', str(output),
                    ], env=env, text=True, capture_output=True, check=False)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    data = output.read_bytes()
                    self.assertEqual(data[:6], b'\x7fELF\x01\x01')
                    shoff = struct.unpack_from('<I', data, 32)[0]
                    entsize, count, names_idx = struct.unpack_from('<HHH', data, 46)
                    headers = [struct.unpack_from('<IIIIIIIIII', data,
                                                  shoff + i * entsize)
                               for i in range(count)]
                    names_hdr = headers[names_idx]
                    names = data[names_hdr[4]:names_hdr[4] + names_hdr[5]]
                    alignment = {names[h[0]:].split(b'\0', 1)[0]: h[8]
                                 for h in headers}
                    self.assertEqual(alignment[b'.text.normal'], 1)
                    self.assertGreaterEqual(alignment[b'.text.pinned'], 16)

    def test_optional_assembly_audit_does_not_change_firmware_object(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'firmware-audit.c'
            source.write_text(
                'const char *firmware_audit(void) { return "ROM alignment"; }\n',
                encoding='utf-8',
            )
            output = root / 'ccode16.o'
            command = [
                str(compiler), '-m32', '-march=i386', '-Os',
                '-ffreestanding', '-fno-pic', '-fno-pie',
                '-ffunction-sections', '-fno-merge-constants',
                '-c', str(source), '-o', str(output),
            ]
            env = dict(os.environ)
            env.pop('WHP_SEABIOS_SAVE_ASM', None)
            baseline = subprocess.run(
                command, text=True, capture_output=True, check=False, env=env)
            self.assertEqual(baseline.returncode, 0, baseline.stderr)
            original = output.read_bytes()
            raw = root / 'ccode16.o.llvm.s'
            normalized = root / 'ccode16.o.seabios.s'
            self.assertFalse(raw.exists())
            self.assertFalse(normalized.exists())

            env['WHP_SEABIOS_SAVE_ASM'] = '1'
            audited = subprocess.run(
                command, text=True, capture_output=True, check=False, env=env)
            self.assertEqual(audited.returncode, 0, audited.stderr)
            self.assertEqual(output.read_bytes(), original)
            self.assertTrue(raw.is_file())
            self.assertTrue(normalized.is_file())
            self.assertIn('.rodata', raw.read_text(encoding='utf-8'))
            self.assertIn('.nomerge', normalized.read_text(encoding='utf-8'))

            unrelated = root / 'unrelated.o'
            quiet = subprocess.run(
                [*command[:-1], str(unrelated)],
                text=True, capture_output=True, check=False, env=env)
            self.assertEqual(quiet.returncode, 0, quiet.stderr)
            self.assertFalse((root / 'unrelated.o.llvm.s').exists())
            self.assertFalse((root / 'unrelated.o.seabios.s').exists())

    def test_no_merge_constants_removes_elf_merge_semantics(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'constants.c'
            source.write_text(
                'const char *first(void) { return "SeaBIOS ABI"; }\n'
                'const char *second(void) { return "SeaBIOS ABI"; }\n',
                encoding='utf-8',
            )

            unmerged = root / 'unmerged.o'
            result = self.compile(
                compiler, source, unmerged,
                '-Os', '-fdata-sections', '-fno-merge-constants',
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            rodata = {
                name: flags for name, flags in elf32_sections(unmerged).items()
                if name.startswith('.rodata')
            }
            self.assertTrue(rodata)
            self.assertTrue(all(not (flags & SHF_MERGE) for flags in rodata.values()), rodata)

            merged = root / 'merged.o'
            result = self.compile(
                compiler, source, merged,
                '-Os', '-fdata-sections', '-fno-merge-constants',
                '-fmerge-constants',
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            merged_rodata = {
                name: flags for name, flags in elf32_sections(merged).items()
                if name.startswith('.rodata')
            }
            self.assertTrue(any(flags & SHF_MERGE for flags in merged_rodata.values()), merged_rodata)

    def test_no_merge_constants_handles_constant_pool_sections(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'constant-pool.c'
            output = root / 'constant-pool.o'
            source.write_text(
                'static const int values[] = { 8, 8, 64, 512 };\n'
                'int read_value(unsigned int index) { return values[index & 3]; }\n',
                encoding='utf-8',
            )
            result = self.compile(
                compiler, source, output,
                '-Os', '-fdata-sections', '-fno-merge-constants',
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            rodata = {
                name: flags for name, flags in elf32_sections(output).items()
                if name.startswith('.rodata')
            }
            self.assertTrue(rodata)
            self.assertTrue(all(not (flags & SHF_MERGE) for flags in rodata.values()), rodata)

    def test_no_merge_constants_only_rewrites_section_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'named-section.c'
            output = root / 'named-section.o'
            source.write_text(
                '__asm__(".section .rodata.MARK,\\\"aMS\\\",@progbits,1\\n"\n'
                '        ".asciz \\\"marker\\\"\\n"\n'
                '        ".text\\n");\n'
                'int marker(void) { return 0; }\n',
                encoding='utf-8',
            )

            result = self.compile(
                compiler, source, output, '-Os', '-fno-merge-constants',
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            sections = elf32_sections(output)
            self.assertIn('.rodata.MARK.nomerge', sections)
            self.assertFalse(sections['.rodata.MARK.nomerge'] & SHF_MERGE)

    def test_no_merge_constants_preserves_make_dependencies(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'dependency.c'
            output = root / 'dependency.o'
            source.write_text('int dependency(void) { return 1; }\n', encoding='utf-8')
            result = self.compile(
                compiler, source, output,
                '-fno-merge-constants', '-MD', '-MT', str(output),
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            depfile = root / 'dependency.d'
            self.assertTrue(depfile.is_file())
            dependencies = depfile.read_text(encoding='utf-8')
            self.assertIn(str(output), dependencies)
            self.assertIn(str(source), dependencies)

    def test_dependency_only_stage_takes_priority_over_compile(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'dependency-only.c'
            source.write_text('int dependency_only(void) { return 1; }\n', encoding='utf-8')

            result = subprocess.run([
                str(compiler), '-m32', '-march=i386', '-ffreestanding',
                '-fno-pic', '-fno-pie', '-fno-merge-constants',
                '-M', '-c', str(source),
            ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(str(source), result.stdout)

    def test_no_merge_constants_honors_compile_to_assembly_stage(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'assembly-stage.c'
            output = root / 'assembly-stage.s'
            source.write_text(
                'int assembly_stage(void) { return 1; }\n',
                encoding='utf-8',
            )
            result = subprocess.run([
                str(compiler), '-m32', '-march=i386', '-ffreestanding',
                '-fno-pic', '-fno-pie', '-fno-merge-constants',
                '-S', '-c', str(source), '-o', str(output),
            ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            assembly = output.read_bytes()
            self.assertFalse(
                assembly.startswith(b'\x7fELF'),
                'the -S compilation stage must not emit an ELF object',
            )
            self.assertIn('assembly_stage:', assembly.decode('utf-8'))

    def test_compile_to_assembly_preserves_generated_offset_markers(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'generated-offset.c'
            output = root / 'generated-offset.s'
            source.write_text(
                '#define DEFINE(sym, val) '
                'asm volatile("\\n->" #sym " %0 " #val : : "i" (val))\n'
                'void emit_offset(void) { DEFINE(TEST_OFFSET, 4); }\n',
                encoding='utf-8',
            )
            result = subprocess.run([
                str(compiler), '-m32', '-march=i386', '-ffreestanding',
                '-fno-pic', '-fno-pie', '-fno-merge-constants',
                '-S', '-c', str(source), '-o', str(output),
            ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(
                '\n->TEST_OFFSET $4 4\n',
                output.read_text(encoding='utf-8'),
            )

    def test_i386_calling_convention_and_16bit_codegen(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            source = root / 'abi.c'
            asm = root / 'abi.s'
            source.write_text(
                'struct pair { int lo; int hi; };\n'
                '__attribute__((noinline)) struct pair make_pair(int lo, int hi) {\n'
                '  struct pair p = { lo, hi }; return p;\n'
                '}\n'
                'extern int sink4(int, int, int, int);\n'
                '__attribute__((noinline)) int call4(int a, int b, int c, int d) {\n'
                '  return sink4(a, b, c, d);\n'
                '}\n'
                '_Static_assert(sizeof(void *) == 4, "i386 pointers must be 32 bit");\n',
                encoding='utf-8',
            )
            result = subprocess.run([
                str(compiler), '-m32', '-m16', '-march=i386', '-mregparm=3',
                '-mpreferred-stack-boundary=2', '-freg-struct-return',
                '-fno-defer-pop', '-fno-merge-constants',
                '-ffreestanding', '-fno-pic', '-fno-pie',
                '-O0', '-S', str(source), '-o', str(asm),
            ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            text = asm.read_text(encoding='utf-8')
            self.assertIn('.code16', text)

            pair = function_assembly(text, 'make_pair')
            self.assertIn('%eax', pair)
            self.assertIn('%edx', pair)

            call = function_assembly(text, 'call4')
            self.assertIn('%eax', call)
            self.assertIn('%edx', call)
            self.assertIn('%ecx', call)
            self.assertRegex(call, r'(pushl[^\n]+|movl[^\n]+,[ \t]*\(%esp\))')
            self.assertRegex(call, r'calll?[ \t]+sink4[^\n]*\n[ \t]*addl[ \t]+\$[0-9]+,[ \t]*%esp')

    def test_whole_program_probe_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            prefix = self.make_prefix(root)
            compiler = prefix / 'bin' / 'i386-none-elf-gcc'
            result = subprocess.run([
                str(compiler), '-fwhole-program', '-S', '-o', '/dev/null',
                '-xc', '/dev/null',
            ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('whole-program optimization is unsupported', result.stderr)


if __name__ == '__main__':
    unittest.main()
