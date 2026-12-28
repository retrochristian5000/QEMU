#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import argparse
import os
import pathlib
import re
import sys
from collections import OrderedDict
from typing import Dict, List, NamedTuple, Optional, Tuple

CONFIG_VERSION = '3'
SUPPORTED_CONFIG_VERSIONS = {'1', '2', '3'}


class Option(NamedTuple):
    key: str
    section: str
    label: str
    kind: str
    default: str
    choices: Tuple[str, ...] = ()
    group: str = ''


AUDIO_HARDWARE = (
    ('GAMEBLASTER', 'Creative Music System / Game Blaster (ISA bus)',
     'CONFIG_GAMEBLASTER', ('CONFIG_ISA_BUS',)),
    ('SB16', 'Creative Sound Blaster 16 and compatible profiles (ISA bus)',
     'CONFIG_SB16', ('CONFIG_ISA_BUS',)),
    ('ADLIB', 'AdLib (ISA bus)', 'CONFIG_ADLIB', ('CONFIG_ISA_BUS',)),
    ('GUS', 'Gravis UltraSound (ISA bus)', 'CONFIG_GUS', ('CONFIG_ISA_BUS',)),
    ('CS4231A', 'Crystal CS4231A (ISA bus)', 'CONFIG_CS4231A', ('CONFIG_ISA_BUS',)),
    # PCSPK depends on I8254, and I8254 itself depends on ISA_BUS.
    ('PCSPK', 'PC speaker', 'CONFIG_PCSPK', ('CONFIG_ISA_BUS', 'CONFIG_I8254')),
    ('ES1370', 'Ensoniq ES1370 (PCI bus)', 'CONFIG_ES1370', ('CONFIG_PCI',)),
    ('AC97', "Intel AC'97 (PCI bus)", 'CONFIG_AC97', ('CONFIG_PCI',)),
    ('CS4630', 'Crystal CS4630 (PCI bus)', 'CONFIG_CS4630', ('CONFIG_PCI',)),
    ('HDA', 'Intel HD Audio (PCI bus)', 'CONFIG_HDA', ('CONFIG_PCI',)),
)


# The WHP launcher exposes these system-emulator toggles. This is not
# a promise to build every target supported by upstream QEMU.
SYSTEM_EMULATOR_KEYS = (
    'BUILD_QEMU_SYSTEM_I386',
    'BUILD_QEMU_SYSTEM_PPC',
    'BUILD_QEMU_SYSTEM_SPARC',
    'BUILD_QEMU_SYSTEM_MIPS',
    'BUILD_QEMU_SYSTEM_MIPSEL',
    'BUILD_QEMU_SYSTEM_MIPS64',
    'BUILD_QEMU_SYSTEM_MIPS64EL',
)

# These settings are active only in the native LLVM bootstrap. Hiding the
# group does not discard existing values in user-owned configuration files.
NATIVE_LLVM_DETAIL_KEYS = (
    'NATIVE_LLVM_CXX_STANDARD',
    'NATIVE_LLVM_BOOTSTRAP_COMPILER',
    'NATIVE_LLVM_PCH',
    'NATIVE_LLVM_MACOS_ARCH',
    'NATIVE_LLVM_ENABLE_LLDB',
    'NATIVE_LLVM_BUILD_SANITIZERS',
    'NATIVE_LLVM_VALIDATE_ASAN',
    'NATIVE_LLVM_ASAN_AUTO_DEBUG',
    'NATIVE_LLVM_LINK_JOBS',
    'NATIVE_LLVM_COMPILE_JOBS',
    'NATIVE_LLVM_TABLEGEN_JOBS',
    'NATIVE_LLVM_CRITICAL_PATH_TIMES',
    'NATIVE_LLVM_SHARED_TOOLCHAIN',
    'NATIVE_LLVM_WINDOWS_MANIFEST',
    'NATIVE_LLVM_TSAN_OBJC',
    'NATIVE_LLVM_TSAN_OBJCXX',
    'NATIVE_LLVM_TSAN_LIBFFI',
)

VISIBILITY_PARENT_KEYS = frozenset({
    'BUILD_QEMU_SYSTEM_ALL', 'BOOTSTRAP_NATIVE_LLVM',
    'QEMU_HOST_PGO', 'BUILD_QEMU_TESTS', 'RUN_TESTS', 'INSTALL_AFTER_BUILD',
    'QEMU_DOWNLOAD_DEPENDENCIES', 'QEMU_FDT_MODE',
})

LLVM_JOB_KEYS = frozenset({
    'NATIVE_LLVM_LINK_JOBS',
    'NATIVE_LLVM_COMPILE_JOBS',
    'NATIVE_LLVM_TABLEGEN_JOBS',
})


OPTIONS = (
    Option('BUILD_QEMU_IMG', 'Build outputs', 'qemu-img', 'bool', 'y'),
    Option('BUILD_QEMU_SYSTEM_ALL', 'Build outputs',
           'Build all WHP-supported system emulators (i386, PPC, SPARC, MIPS32/64 BE/LE)',
           'bool', 'n', group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_I386', 'Build outputs', 'qemu-system-i386',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_PPC', 'Build outputs', 'qemu-system-ppc',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_SPARC', 'Build outputs', 'qemu-system-sparc',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_MIPS', 'Build outputs', 'qemu-system-mips',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_MIPSEL', 'Build outputs', 'qemu-system-mipsel',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_MIPS64', 'Build outputs', 'qemu-system-mips64',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('BUILD_QEMU_SYSTEM_MIPS64EL', 'Build outputs', 'qemu-system-mips64el',
           'choice', 'auto', ('auto', 'y', 'n'), group='System emulators'),
    Option('QEMU_X86_FAMILY_LINK', 'Build outputs',
           'Use x86_64 system binary for i386 alias (POSIX)', 'bool', 'n'),
    Option('QEMU_HOST_LTO', 'Host features', 'Link-time optimization', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('QEMU_HOST_LTO_MODE', 'Host features', 'LTO mode (ThinLTO or full)', 'choice', 'auto', ('auto', 'thin', 'full')),
    Option('QEMU_HOST_PGO', 'Host features', 'QEMU host profile-guided optimization', 'choice', 'off', ('off', 'on')),
    Option('QEMU_PGO_TRAIN_SCRIPT', 'Host features',
           'PGO training script (manual or executable path)', 'string', 'manual'),
    Option('QEMU_HOST_MODULES', 'Host features', 'Dynamic QEMU modules', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('QEMU_HOST_OPTIMIZATION', 'Host features', 'QEMU host optimization level', 'choice', '2', ('auto', '0', '1', '2', '3', 'g', 's')),
    Option('WHP_MACOS_ARCH', 'Host features', 'QEMU executable ABI (macOS)',
           'choice', 'auto', ('auto', 'arm64', 'arm64e', 'x86_64')),
    Option('QEMU_HOST_CPU_TUNING', 'Host features', 'QEMU host CPU tuning flags', 'string', 'native'),
    Option('QEMU_C_STANDARD', 'Host features', 'QEMU C language standard', 'choice', 'gnu11', ('gnu11', 'gnu17', 'gnu23')),
    Option('QEMU_CXX_STANDARD', 'Host features', 'QEMU C++ language standard', 'choice', 'gnu++23', ('gnu++17', 'gnu++20', 'gnu++23', 'c++26')),
    Option('BOOTSTRAP_NATIVE_LLVM', 'Host features',
           'Bootstrap/use WHP native LLVM', 'bool', 'n',
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_CXX_STANDARD', 'Host features',
           'Native LLVM C++ language standard', 'choice', '23',
           ('17', '20', '23', '26'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_BOOTSTRAP_COMPILER', 'Host features',
           'Compiler that builds native LLVM (gcc: self-hosted WHP GCC, Linux)',
           'choice', 'auto', ('auto', 'gcc'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_PCH', 'Host features', 'Native LLVM precompiled headers',
           'choice', 'auto', ('auto', 'y', 'n'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_MACOS_ARCH', 'Host features', 'Native LLVM executable ABI (macOS; not QEMU host)',
           'choice', 'auto', ('auto', 'arm64', 'arm64e', 'x86_64'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_ENABLE_LLDB', 'Host features', 'Build LLVM LLDB debugger',
           'choice', 'auto', ('auto', 'y', 'n'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_BUILD_SANITIZERS', 'Host features',
           'LLVM sanitizer runtimes (macOS; auto when needed)', 'choice', 'auto',
           ('auto', 'y', 'n'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_VALIDATE_ASAN', 'Host features',
           'Validate native LLVM ASan (macOS)', 'choice', 'auto',
           ('auto', 'y', 'n'), 'Native LLVM bootstrap'),
    Option('NATIVE_LLVM_ASAN_AUTO_DEBUG', 'Host features',
           'LLDB replay on LLVM ASan failures (macOS)', 'choice', 'n',
           ('auto', 'y', 'n'),
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_LINK_JOBS', 'Host features',
           'LLVM parallel linker jobs (auto or positive integer)',
           'string', 'auto', group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_COMPILE_JOBS', 'Host features',
           'LLVM compile job pool (auto, 0=unlimited, or positive integer)',
           'string', 'auto', group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_TABLEGEN_JOBS', 'Host features',
           'LLVM TableGen job pool (auto, 0=unlimited, or positive integer)',
           'string', 'auto', group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_CRITICAL_PATH_TIMES', 'Host features',
           'Use LLVM incremental Ninja timing hints (managed Ninja)', 'choice', 'auto',
           ('auto', 'y', 'n'),
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_SHARED_TOOLCHAIN', 'Host features',
           'Shared LLVM/Clang libraries (experimental)', 'bool', 'n',
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_WINDOWS_MANIFEST', 'Host features',
           'Build llvm-mt Windows PE manifest merger (requires libxml2)', 'bool', 'n',
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_TSAN_OBJC', 'Host features',
           'LLVM TSan Objective-C interception (macOS)', 'bool', 'n',
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_TSAN_OBJCXX', 'Host features',
           'LLVM TSan Objective-C++ interception (macOS)', 'bool', 'n',
           group='Native LLVM bootstrap'),
    Option('NATIVE_LLVM_TSAN_LIBFFI', 'Host features',
           'LLVM TSan libffi interception (macOS)', 'bool', 'n',
           group='Native LLVM bootstrap'),
    Option('BOOTSTRAP_PYTHON', 'Host features', 'Bootstrap/use WHP Python', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('WHP_PYTHON_JOBS', 'Host features',
           'Python native compile jobs (auto or positive integer)', 'string', 'auto',
           group='Python bootstrap'),
    Option('WHP_PYTHON_COMPILEALL_JOBS', 'Host features',
           'Python bytecode workers (auto or positive integer)', 'string', 'auto',
           group='Python bootstrap'),
    Option('WHP_PYTHON_TEST_MODULES', 'Host features',
           'Build CPython test modules', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Python bootstrap'),
    Option('WHP_PYTHON_ALLOCATOR', 'Host features',
           'Managed Python allocator', 'choice', 'default', ('default', 'mimalloc'),
           group='Python bootstrap'),
    Option('WHP_PYTHON_READLINE', 'Host features',
           'Managed Python line-editing backend', 'choice', 'auto',
           ('auto', 'default', 'readline', 'editline', 'no'), group='Python bootstrap'),
    Option('WHP_PYTHON_DBM', 'Host features',
           'Managed Python native DBM backends', 'choice', 'auto',
           ('auto', 'default', 'no'), group='Python bootstrap'),
    Option('WHP_PYTHON_SQLITE3', 'Host features',
           'Managed Python SQLite support (POSIX)', 'choice', 'auto',
           ('auto', 'no'), group='Python bootstrap'),
    Option('WHP_PYTHON_ZSTD', 'Host features',
           'Managed Python Zstandard support (POSIX)', 'choice', 'lean',
           ('lean', 'auto', 'yes', 'no'), group='Python bootstrap'),
    Option('WHP_PYTHON_CURSES', 'Host features',
           'Managed Python curses/panel support (POSIX)', 'choice', 'lean',
           ('lean', 'auto', 'ncursesw', 'ncurses', 'curses', 'no'), group='Python bootstrap'),
    Option('WHP_PYTHON_TCLTK', 'Host features',
           'Managed Python Tcl/Tk discovery (POSIX)', 'choice', 'lean',
           ('lean', 'auto', 'no'), group='Python bootstrap'),
    Option('WHP_PYTHON_HOMEBREW_MPDEC', 'Host features',
           'Probe unlinked Homebrew mpdecimal keg', 'bool', 'n',
           group='Python bootstrap'),
    Option('WHP_PYTHON_DARWIN_ARCH', 'Host features',
           'Managed Python executable ABI (macOS)', 'choice', 'native', ('native', 'arm64', 'arm64e'),
           group='Python bootstrap'),
    Option('BOOTSTRAP_BASH', 'Host features', 'Bootstrap/use WHP Bash', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_AUTOMAKE', 'Host features', 'Bootstrap/use WHP Automake', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_AUTOCONF', 'Host features', 'Bootstrap/use WHP Autoconf', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_PERL', 'Host features', 'Bootstrap/use WHP Perl', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_GAWK', 'Host features', 'Bootstrap/use WHP Gawk', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_MAKE', 'Host features', 'Bootstrap/use WHP GNU Make', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_SED', 'Host features', 'Bootstrap/use WHP GNU sed', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_GIT', 'Host features', 'Bootstrap/use WHP Git', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_NINJA', 'Host features', 'Bootstrap/use WHP Ninja', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_CMAKE', 'Host features', 'Bootstrap/use WHP CMake', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_GLIB', 'Host features', 'Bootstrap/use WHP GLib (development)', 'choice', 'n', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_GTK', 'Host features',
           'Bootstrap managed GTK3 (macOS; requires managed GLib)',
           'choice', 'n', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_PULSEAUDIO', 'Host features',
           'Bootstrap managed PulseAudio client (macOS; requires managed GLib)',
           'choice', 'n', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_SDL', 'Host features', 'Bootstrap/use WHP SDL3', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_JACK', 'Host features', 'Bootstrap/use WHP JACK', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_ZLIB', 'Host features', 'Bootstrap/use WHP zlib', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_LIBTOOL', 'Host features', 'Bootstrap/use WHP Libtool', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_LIBISOFS', 'Host features', 'Bootstrap/use WHP libisofs', 'choice', 'auto', ('auto', 'y', 'n')),
    # The managed sccacher bootstrap is a cache provider, not a second
    # independent toggle. Legacy BOOTSTRAP_SCCACHE profiles migrate below.
    Option('COMPILER_CACHE', 'Host features', 'Compiler cache', 'choice',
           'auto', ('auto', 'ccache', 'sccache', 'managed-sccache', 'none')),
    Option('QEMU_HOST_LINKER', 'Host features', 'QEMU host linker (system = compiler default)', 'choice', 'auto', ('auto', 'system', 'lld', 'mold')),
    Option('BOOTSTRAP_MOLD', 'Host features', 'Managed mold bootstrap/use (Bash runner)', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('QEMU_DOWNLOAD_DEPENDENCIES', 'Host features',
           'Allow QEMU configure/Meson dependency downloads', 'bool', 'y'),
    Option('WHP_MESON_PROVIDER', 'Host features', 'QEMU Meson provider', 'choice', 'fork', ('venv', 'fork')),
    Option('QEMU_FDT_MODE', 'Host features', 'QEMU libfdt provider', 'choice', 'auto', ('auto', 'system', 'internal', 'enabled', 'disabled')),
    Option('WHP_DTC_FETCH_MISSING', 'Host features', 'Prefetch missing pinned DTC checkout', 'choice', 'n', ('auto', 'y', 'n')),
    Option('MACOS_ENABLE_COCOA', 'Host features', 'Cocoa', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('MACOS_ENABLE_COREAUDIO', 'Host features', 'CoreAudio', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('MACOS_ENABLE_GTK', 'Host features', 'GTK', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('MACOS_ENABLE_PA', 'Host features', 'PulseAudio', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('QEMU_ENABLE_SDL', 'QEMU features',
           'SDL graphical display', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Display'),
    Option('QEMU_ENABLE_GETTEXT', 'QEMU features',
           'GTK interface translations (NLS)', 'choice', 'n', ('auto', 'y', 'n'),
           group='Display'),
    Option('QEMU_ENABLE_CURSES', 'QEMU features',
           'Terminal (curses) display', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Display'),
    Option('QEMU_ENABLE_OPENGL', 'QEMU features',
           'OpenGL rendering', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Display'),
    Option('QEMU_ENABLE_SDL_AUDIO', 'QEMU features',
           'SDL3 host audio backend', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Host audio'),
    Option('QEMU_ENABLE_JACK', 'QEMU features',
           'JACK host audio backend', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Host audio'),
    Option('QEMU_ENABLE_SLIRP', 'QEMU features',
           'User-mode networking (libslirp)', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Connectivity'),
    Option('QEMU_ENABLE_LIBUSB', 'QEMU features',
           'USB host passthrough (libusb)', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Connectivity'),
    Option('QEMU_ENABLE_CURL', 'QEMU features',
           'Remote block images (libcurl)', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Disk images'),
    Option('QEMU_ENABLE_VMDK', 'QEMU features',
           'VMware VMDK image format', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Disk images'),
    Option('QEMU_ENABLE_VHDX', 'QEMU features',
           'Microsoft VHDX image format', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Disk images'),
    Option('QEMU_ENABLE_DMG', 'QEMU features',
           'Apple DMG image format', 'choice', 'auto', ('auto', 'y', 'n'),
           group='Disk images'),
    Option('QEMU_WERROR', 'Diagnostics', 'Treat compiler warnings as errors', 'choice', 'y', ('auto', 'y', 'n')),
    Option('WHP_CLANG_VERBOSE', 'Diagnostics', 'Verbose Clang driver output (-v)', 'bool', 'n'),
    Option('QEMU_ASAN', 'Diagnostics', 'AddressSanitizer', 'bool', 'n'),
    Option('QEMU_UBSAN', 'Diagnostics', 'UndefinedBehaviorSanitizer', 'bool', 'n'),
    Option('QEMU_TSAN', 'Diagnostics', 'ThreadSanitizer', 'bool', 'n'),
    Option('BUILD_OPENBIOS', 'Firmware', 'Build OpenBIOS', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('BOOTSTRAP_POWERPC_TOOLCHAIN', 'Firmware',
           'Bootstrap PowerPC toolchain',
           'choice', 'auto', ('auto', 'y', 'n'),
           group='PowerPC cross-toolchain (OpenBIOS)'),
    Option('POWERPC_TOOLCHAIN_COMPILER', 'Firmware',
           'Compiler and binary tools (GCC + Binutils or LLVM)',
           'choice', 'gcc', ('gcc', 'clang'),
           group='PowerPC cross-toolchain (OpenBIOS)'),
    Option('POWERPC_TOOLCHAIN_TARGET', 'Firmware',
           'Cross target (auto: GNU powerpc-none-elf, LLVM powerpc-elf)',
           'choice', 'auto', ('auto', 'powerpc-none-elf', 'powerpc-elf'),
           group='PowerPC cross-toolchain (OpenBIOS)'),
    Option('POWERPC_TOOLCHAIN_SOURCE_MODE', 'Firmware',
           'GNU GCC + Binutils source (fork, release, upstream Git)',
           'choice', 'fork', ('fork', 'release', 'git'),
           group='PowerPC cross-toolchain (OpenBIOS)'),
    Option('BOOTSTRAP_POWERPCLE_TOOLCHAIN', 'Firmware',
           'Bootstrap GNU powerpcle-none-elf (little-endian research)',
           'bool', 'n', group='PowerPC cross-toolchain (OpenBIOS)'),
    Option('BUILD_SEABIOS', 'Firmware', 'Build SeaBIOS', 'choice', 'auto', ('auto', 'y', 'n')),
    Option('SEABIOS_PROVIDER', 'Firmware', 'SeaBIOS ROM provider', 'choice', 'auto', ('auto', 'github', 'source')),
    Option('BIOS_IRQ_ASM', 'Firmware',
           'SeaBIOS assembly backend (NASM migrated sources or GAS syntax)',
           'choice', 'gas', ('gas', 'nasm')),
    Option('SEABIOS_LINKER', 'Firmware',
           'SeaBIOS ELF linker (not the QEMU host linker)',
           'choice', 'toolchain', ('toolchain', 'lld', 'gnu')),
    Option('BUILD_SEABIOS_GRUB', 'Firmware', 'Build GRUB-loadable SeaBIOS', 'bool', 'n'),
    Option('BUILD_SEABIOS_HYBRID_ISO', 'Firmware', 'Build hybrid x86 UEFI SeaBIOS ISO', 'bool', 'n'),
    Option('BOOTSTRAP_I386_GNU_TOOLCHAIN', 'Firmware',
           'Bootstrap pinned GCC + Binutils for SeaBIOS', 'bool', 'n',
           group='x86 cross-toolchain (SeaBIOS)'),
    Option('I386_GNU_TOOLCHAIN_TARGET', 'Firmware',
           'GNU bare-metal x86 cross target', 'choice', 'i386-none-elf',
           ('i386-none-elf', 'i486-none-elf', 'i586-none-elf', 'i686-none-elf'),
           group='x86 cross-toolchain (SeaBIOS)'),
    Option('BOOTSTRAP_I386_TOOLCHAIN', 'Firmware',
           'SeaBIOS LLVM bootstrap (auto uses GNU)', 'choice', 'auto', ('auto', 'y', 'n'),
           group='x86 cross-toolchain (SeaBIOS)'),
    Option('BOOTSTRAP_WIN9X_TOOLCHAIN', 'Windows 9x cross-tools', 'Bootstrap i386-pc-win9x LLVM toolchain', 'bool', 'n'),
    Option('PREFIX', 'Build behavior', 'Install prefix', 'string', 'auto'),
    Option('WHP_INCREMENTAL_BUILD', 'Build behavior', 'Incremental builds', 'bool', 'y'),
    Option('BUILD_QEMU_TESTS', 'Build behavior', 'Build QEMU regression tests', 'bool', 'y'),
    Option('RUN_TESTS', 'Build behavior', 'Run tests after build', 'bool', 'y'),
    Option('QEMU_TEST_SCOPE', 'Build behavior', 'QEMU test scope', 'choice', 'changed', ('changed', 'full')),
    Option('INSTALL_AFTER_BUILD', 'Build behavior', 'Install after build', 'bool', 'n'),
    Option('INSTALL_RUNTIME_BASH', 'Build behavior', 'Install managed Bash for host-side scripts', 'bool', 'n'),
    Option('WHP_BOOTSTRAP_RUNTIME_PREFIX', 'Build behavior', 'Install managed runtime dependencies into PREFIX', 'bool', 'n'),
    Option('MACOS_BUILD_POWER', 'Build behavior', 'macOS compile power profile', 'choice', 'balanced', ('auto', 'eco', 'balanced', 'performance')),
    Option('CONFIG_MAC_NEWWORLD', 'QEMU machines', 'New World Macintosh', 'bool', 'y'),
    Option('CONFIG_MAC_OLDWORLD', 'QEMU machines', 'Old World Macintosh', 'bool', 'y'),
    *tuple(
        option
        for suffix, group, _, _ in AUDIO_HARDWARE
        for option in (
            Option(
                f'I386_AUDIO_{suffix}', 'QEMU hardware', 'i386', 'choice',
                'auto', ('auto', 'y', 'n'), group,
            ),
            Option(
                f'PPC_AUDIO_{suffix}', 'QEMU hardware', 'ppc', 'choice',
                'auto', ('auto', 'y', 'n'), group,
            ),
        )
    ),
)

OPTION_BY_KEY = {option.key: option for option in OPTIONS}
PORTABLE_BOOL_KEYS = {option.key for option in OPTIONS if option.kind == 'bool'}
RAW_CONFIG_KEYS = {'CONFIG_MAC_NEWWORLD', 'CONFIG_MAC_OLDWORLD'}
SHELL_BOOL_KEYS = PORTABLE_BOOL_KEYS - RAW_CONFIG_KEYS
# Hardware presets deliberately export y/n, not shell booleans. All other
# auto/y/n choices share one conversion policy derived from their definitions.
SHELL_TRI_STATE_KEYS = {
    option.key for option in OPTIONS
    if option.kind == 'choice' and option.choices == ('auto', 'y', 'n')
    and option.section != 'QEMU hardware'
}
# An explicit auto must reach adapters with non-auto defaults.
EXPLICIT_AUTO_KEYS = {
    option.key for option in OPTIONS
    if option.key in SHELL_TRI_STATE_KEYS and option.default != 'auto'
} | set(SYSTEM_EMULATOR_KEYS) | {'QEMU_HOST_OPTIMIZATION', 'MACOS_BUILD_POWER'}

_TARGET_LIST_RE = re.compile(r'^[A-Za-z0-9_.,+:/-]+$')
_KEY_RE = re.compile(r'[A-Z][A-Z0-9_]*\Z')
_DEVICE_CONFIG_LINE_RE = re.compile(
    r'\s*(CONFIG_[A-Z0-9_]+)\s*=\s*([yn])(?:\s*#.*)?\s*\Z'
)


class ConfigState:
    def __init__(self, values: Dict[str, str], unknown: Optional[Dict[str, str]] = None):
        self.values = values
        self.unknown = OrderedDict(unknown or {})


def default_values() -> Dict[str, str]:
    return {option.key: option.default for option in OPTIONS}


def visible_options(values: Dict[str, str]) -> Tuple[Option, ...]:
    """Hide inactive subordinate controls without discarding saved values."""
    hidden = set()
    if values.get('BUILD_QEMU_SYSTEM_ALL', 'n') == 'y':
        hidden.update(SYSTEM_EMULATOR_KEYS)
    if values.get('BOOTSTRAP_NATIVE_LLVM', 'n') != 'y':
        hidden.update(NATIVE_LLVM_DETAIL_KEYS)
    if values.get('QEMU_HOST_PGO', 'off') == 'off':
        hidden.add('QEMU_PGO_TRAIN_SCRIPT')
    if values.get('BUILD_QEMU_TESTS', 'y') == 'n':
        hidden.update(('RUN_TESTS', 'QEMU_TEST_SCOPE'))
    elif values.get('RUN_TESTS', 'y') == 'n':
        hidden.add('QEMU_TEST_SCOPE')
    if values.get('INSTALL_AFTER_BUILD', 'n') == 'n':
        hidden.add('INSTALL_RUNTIME_BASH')
    if (values.get('QEMU_DOWNLOAD_DEPENDENCIES', 'y') == 'n' or
            values.get('QEMU_FDT_MODE', 'auto') in ('system', 'disabled')):
        hidden.add('WHP_DTC_FETCH_MISSING')
    return tuple(option for option in OPTIONS if option.key not in hidden)


def validate_value(option: Option, value: str) -> None:
    if option.key in ('WHP_PYTHON_JOBS', 'WHP_PYTHON_COMPILEALL_JOBS'):
        if value != 'auto' and not re.fullmatch(r'[1-9][0-9]*', value):
            raise ValueError(f'{option.key} must be auto or a positive integer')
        return
    if option.key in LLVM_JOB_KEYS:
        # auto inherits bootstrap defaults; TableGen/compile allow 0 to
        # disable their pool limit. Link jobs must always be positive.
        if value == 'auto':
            return
        if not re.fullmatch(r'(0|[1-9][0-9]*)', value):
            raise ValueError(f'{option.key} must be auto or a nonnegative integer')
        if option.key == 'NATIVE_LLVM_LINK_JOBS' and value == '0':
            raise ValueError('NATIVE_LLVM_LINK_JOBS must be auto or a positive integer')
        return
    if option.kind == 'bool':
        if value not in ('y', 'n'):
            raise ValueError(f'{option.key} must be y or n')
        return
    if option.kind == 'choice':
        if value not in option.choices:
            raise ValueError(
                f"{option.key} must be one of: {', '.join(option.choices)}"
            )
        return
    if option.kind == 'string':
        if not value or any(character in value for character in ('\n', '\r', '\0')):
            raise ValueError(f'{option.key} contains an invalid line break or NUL')
        return
    raise ValueError(f'unsupported option type for {option.key}')



def validate_combinations(values: Dict[str, str]) -> None:
    """Reject conflicting menu choices before QEMU reaches build stages.

    Keep this host-neutral: platform-specific and guest configurations are
    evaluated by their actual toolchain adapters after menu validation.
    """
    if values['BOOTSTRAP_I386_GNU_TOOLCHAIN'] == 'y':
        if values['BOOTSTRAP_I386_TOOLCHAIN'] == 'y':
            raise ValueError('Choose only one SeaBIOS toolchain: GNU or LLVM')
        if values['BUILD_SEABIOS'] == 'n':
            raise ValueError('GNU SeaBIOS bootstrap requires BUILD_SEABIOS=auto or y')
        if values['SEABIOS_PROVIDER'] == 'github':
            raise ValueError('GNU SeaBIOS bootstrap requires a source ROM build')
    if (values['POWERPC_TOOLCHAIN_COMPILER'] == 'clang' and
            values['POWERPC_TOOLCHAIN_TARGET'] == 'powerpc-none-elf'):
        raise ValueError(
            'The LLVM firmware lane requires target auto or powerpc-elf; '
            'select GCC for the explicit powerpc-none-elf tool prefix'
        )
    if values['QEMU_TSAN'] == 'y' and (
        values['QEMU_ASAN'] == 'y' or values['QEMU_UBSAN'] == 'y'
    ):
        raise ValueError(
            'QEMU_TSAN=y cannot be combined with QEMU_ASAN=y or QEMU_UBSAN=y; '
            'disable ThreadSanitizer or the other sanitizers'
        )
    if (values['BOOTSTRAP_GTK'] == 'y' or
            values['BOOTSTRAP_PULSEAUDIO'] == 'y') and values['BOOTSTRAP_GLIB'] != 'y':
        raise ValueError('Managed GTK/PulseAudio requires BOOTSTRAP_GLIB=y')
    linker = values['QEMU_HOST_LINKER']
    if linker in ('system', 'lld') and values['BOOTSTRAP_MOLD'] == 'y':
        raise ValueError(
            f'QEMU_HOST_LINKER={linker} conflicts with BOOTSTRAP_MOLD=y; '
            'select auto or n for managed mold, or select mold or auto as linker'
        )
    if values['QEMU_HOST_LTO'] == 'n' and values['QEMU_HOST_LTO_MODE'] != 'auto':
        raise ValueError(
            f"QEMU_HOST_LTO_MODE={values['QEMU_HOST_LTO_MODE']} conflicts with "
            'QEMU_HOST_LTO=n; enable LTO or select LTO mode auto'
        )
    if (values['BOOTSTRAP_NATIVE_LLVM'] == 'y' and
            values['NATIVE_LLVM_BUILD_SANITIZERS'] == 'n'):
        for key in ('QEMU_ASAN', 'QEMU_UBSAN', 'QEMU_TSAN',
                    'NATIVE_LLVM_VALIDATE_ASAN', 'NATIVE_LLVM_ASAN_AUTO_DEBUG',
                    'NATIVE_LLVM_TSAN_OBJC', 'NATIVE_LLVM_TSAN_OBJCXX',
                    'NATIVE_LLVM_TSAN_LIBFFI'):
            if values[key] == 'y':
                raise ValueError(f'NATIVE_LLVM_BUILD_SANITIZERS=n conflicts with {key}=y')
    if (values['BOOTSTRAP_NATIVE_LLVM'] == 'y' and
            values['NATIVE_LLVM_ASAN_AUTO_DEBUG'] == 'y'):
        if values['NATIVE_LLVM_ENABLE_LLDB'] == 'n':
            raise ValueError(
                'NATIVE_LLVM_ASAN_AUTO_DEBUG=y needs NATIVE_LLVM_ENABLE_LLDB=y '
                'or auto; disable replay or enable LLDB'
            )
        if values['NATIVE_LLVM_VALIDATE_ASAN'] == 'n':
            raise ValueError(
                'NATIVE_LLVM_ASAN_AUTO_DEBUG=y needs ASan validation; '
                'set NATIVE_LLVM_VALIDATE_ASAN=auto or y'
            )


def load_config(path: pathlib.Path) -> ConfigState:
    values = default_values()
    unknown: OrderedDict[str, str] = OrderedDict()
    if not path.exists():
        return ConfigState(values, unknown)

    config_version: Optional[str] = None
    seen_options = set()
    legacy_target_list = None
    legacy_install_after_build = None
    legacy_bootstrap_sccache = None
    for number, raw_line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        line = raw_line.strip()
        if not line or line.startswith('#'):
            continue
        if '=' not in line:
            raise ValueError(f'{path}:{number}: expected KEY=VALUE')
        key, value = line.split('=', 1)
        key = key.strip()
        value = value.strip()
        if not _KEY_RE.fullmatch(key):
            raise ValueError(f'{path}:{number}: invalid option name: {key}')
        if key == 'WHP_CONFIG_VERSION':
            config_version = value
            if value not in SUPPORTED_CONFIG_VERSIONS:
                raise ValueError(
                    f'{path}:{number}: unsupported WHP_CONFIG_VERSION={value}'
                )
            continue
        if key == 'QEMU_TARGET_LIST':
            if not value or not _TARGET_LIST_RE.fullmatch(value):
                raise ValueError(
                    f'{path}:{number}: QEMU_TARGET_LIST contains unsupported characters'
                )
            legacy_target_list = value
            continue
        if key == 'INSTALL':
            if value not in ('y', 'n'):
                raise ValueError(f'{path}:{number}: INSTALL must be y or n')
            legacy_install_after_build = value
            continue
        if key == 'BOOTSTRAP_SCCACHE':
            if value not in ('y', 'n'):
                raise ValueError(
                    f'{path}:{number}: legacy BOOTSTRAP_SCCACHE must be y or n'
                )
            legacy_bootstrap_sccache = value
            continue
        option = OPTION_BY_KEY.get(key)
        if option is None:
            unknown[key] = value
            continue
        # Older configurations stored a compilation stage as the user policy.
        # Migrate in memory; never rewrite a user-owned file during loading.
        if key == 'QEMU_HOST_PGO' and value in ('generate', 'use'):
            value = 'on'
        validate_value(option, value)
        values[key] = value
        seen_options.add(key)

    if (
        legacy_install_after_build is not None
        and 'INSTALL_AFTER_BUILD' not in seen_options
    ):
        values['INSTALL_AFTER_BUILD'] = legacy_install_after_build

    if legacy_bootstrap_sccache == 'y':
        cache = values['COMPILER_CACHE']
        if cache not in ('auto', 'sccache', 'managed-sccache'):
            raise ValueError(
                f'{path}: BOOTSTRAP_SCCACHE=y conflicts with '
                f'COMPILER_CACHE={cache}; select a compatible cache provider'
            )
        values['COMPILER_CACHE'] = 'managed-sccache'

    if legacy_target_list is not None:
        legacy_targets = set(legacy_target_list.split(','))
        legacy_outputs = {
            'BUILD_QEMU_SYSTEM_I386': 'i386-softmmu',
            'BUILD_QEMU_SYSTEM_PPC': 'ppc-softmmu',
            'BUILD_QEMU_SYSTEM_SPARC': 'sparc-softmmu',
            'BUILD_QEMU_SYSTEM_MIPS': 'mips-softmmu',
            'BUILD_QEMU_SYSTEM_MIPSEL': 'mipsel-softmmu',
            'BUILD_QEMU_SYSTEM_MIPS64': 'mips64-softmmu',
            'BUILD_QEMU_SYSTEM_MIPS64EL': 'mips64el-softmmu',
        }
        for key, target in legacy_outputs.items():
            if key not in seen_options:
                values[key] = 'y' if target in legacy_targets else 'n'

    if path.stat().st_size and config_version is None:
        print(
            f'warning: {path} has no WHP_CONFIG_VERSION; treating it as version 1',
            file=sys.stderr,
        )
    elif config_version in ('1', '2'):
        print(
            f'warning: {path} uses WHP_CONFIG_VERSION={config_version}; '
            'portable defaults are migrated in memory',
            file=sys.stderr,
        )
    for key in unknown:
        print(f'warning: saved option {key} is no longer recognized', file=sys.stderr)
    return ConfigState(values, unknown)


def render_config(state: ConfigState) -> str:
    lines = [
        '# WHP QEMU portable user configuration',
        '# This file is user-owned and is not rewritten by repository updates.',
        f'WHP_CONFIG_VERSION={CONFIG_VERSION}',
        '',
    ]
    previous_section = None
    for option in OPTIONS:
        if option.section != previous_section:
            if previous_section is not None:
                lines.append('')
            lines.append(f'# {option.section}')
            previous_section = option.section
        value = state.values[option.key]
        validate_value(option, value)
        lines.append(f'{option.key}={value}')
    if state.unknown:
        lines.extend(['', '# Preserved settings not recognized by this checkout'])
        for key, value in state.unknown.items():
            lines.append(f'{key}={value}')
    return '\n'.join(lines) + '\n'


def save_config(path: pathlib.Path, state: ConfigState) -> None:
    validate_combinations(state.values)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name(path.name + '.tmp')
    temp.write_text(render_config(state), encoding='utf-8')
    os.replace(temp, path)


def shell_assignments(state: ConfigState, environ: Dict[str, str]) -> str:
    # Environment overrides are per-run repairs, so validate the effective
    # settings instead of rejecting a saved profile already overridden.
    effective = dict(state.values)
    for key in ('QEMU_TSAN', 'QEMU_ASAN', 'QEMU_UBSAN',
                'QEMU_HOST_LTO', 'QEMU_HOST_LTO_MODE',
                'QEMU_HOST_LINKER', 'BOOTSTRAP_MOLD',
                'POWERPC_TOOLCHAIN_COMPILER', 'POWERPC_TOOLCHAIN_TARGET',
                'POWERPC_TOOLCHAIN_SOURCE_MODE',
                'BUILD_SEABIOS', 'SEABIOS_PROVIDER', 'BOOTSTRAP_I386_TOOLCHAIN',
                'BOOTSTRAP_I386_GNU_TOOLCHAIN', 'I386_GNU_TOOLCHAIN_TARGET',
                'BOOTSTRAP_GLIB', 'BOOTSTRAP_GTK', 'BOOTSTRAP_PULSEAUDIO',
                'BOOTSTRAP_NATIVE_LLVM', 'NATIVE_LLVM_ENABLE_LLDB',
                'NATIVE_LLVM_BUILD_SANITIZERS', 'NATIVE_LLVM_TSAN_OBJC',
                'NATIVE_LLVM_TSAN_OBJCXX', 'NATIVE_LLVM_TSAN_LIBFFI',
                'NATIVE_LLVM_VALIDATE_ASAN', 'NATIVE_LLVM_ASAN_AUTO_DEBUG'):
        if key in environ:
            raw = environ[key] or OPTION_BY_KEY[key].default
            effective[key] = {'1': 'y', '0': 'n'}.get(raw, raw)
            if key in ('QEMU_HOST_LINKER', 'BOOTSTRAP_MOLD',
                        'POWERPC_TOOLCHAIN_COMPILER', 'POWERPC_TOOLCHAIN_TARGET',
                        'POWERPC_TOOLCHAIN_SOURCE_MODE',
                        'BUILD_SEABIOS', 'SEABIOS_PROVIDER', 'BOOTSTRAP_I386_TOOLCHAIN',
                        'BOOTSTRAP_I386_GNU_TOOLCHAIN', 'I386_GNU_TOOLCHAIN_TARGET'):
                validate_value(OPTION_BY_KEY[key], effective[key])
    validate_combinations(effective)
    lines: List[str] = []
    for option in OPTIONS:
        key = option.key
        if key in environ:
            continue
        value = state.values[key]
        # These settings have non-auto defaults in the build adapters.
        # Preserve an explicit auto rather than silently restoring the default.
        if value == 'auto' and key not in EXPLICIT_AUTO_KEYS:
            continue
        if value != 'auto' and (key in SHELL_BOOL_KEYS or key in SHELL_TRI_STATE_KEYS):
            value = '1' if value == 'y' else '0'
        quoted = "'" + value.replace("'", "'\"'\"'") + "'"
        lines.append(f'{key}={quoted}')
        lines.append(f'export {key}')
    return '\n'.join(lines) + ('\n' if lines else '')


def validate_device_config_syntax(text: str, source: str = '<generated>') -> None:
    seen = set()
    for number, raw_line in enumerate(text.splitlines(), 1):
        line = raw_line.strip()
        if not line or line.startswith('#'):
            continue
        match = _DEVICE_CONFIG_LINE_RE.fullmatch(raw_line)
        if match is None:
            raise ValueError(
                f'{source}:{number}: invalid QEMU device preset syntax: '
                f'{raw_line!r}; expected CONFIG_<UPPERCASE_SYMBOL>=y|n'
            )
        symbol = match.group(1)
        if symbol in seen:
            raise ValueError(
                f'{source}:{number}: duplicate QEMU device preset symbol: {symbol}'
            )
        seen.add(symbol)

def render_ppc_device_config(values: Dict[str, str], base: str) -> str:
    overridden = {'CONFIG_MAC_NEWWORLD', 'CONFIG_MAC_OLDWORLD'}
    ppc_values = []
    required_symbols: List[str] = []
    for suffix, _, symbol, requirements in AUDIO_HARDWARE:
        value = values.get(f'PPC_AUDIO_{suffix}', 'auto')
        ppc_values.append((symbol, value))
        if value != 'auto':
            overridden.add(symbol)
        if value == 'y':
            for requirement in requirements:
                if requirement not in required_symbols:
                    required_symbols.append(requirement)
                    overridden.add(requirement)

    kept_lines = []
    for line in base.splitlines():
        # Keep the Python menu path consistent with the Bash configure path:
        # Kconfig assignments can have whitespace around '='.  Match the
        # parsed symbol, not a literal 'CONFIG_NAME=' prefix, so an explicit
        # override cannot leave a conflicting indented base assignment.
        match = _DEVICE_CONFIG_LINE_RE.fullmatch(line)
        if match is not None and match.group(1) in overridden:
            continue
        kept_lines.append(line)
    prefix = '\n'.join(kept_lines)
    if prefix:
        prefix += '\n'
    result = (
        prefix
        + '# WHP user overrides generated from .whpconfig; do not edit.\n'
        + f"CONFIG_MAC_NEWWORLD={values['CONFIG_MAC_NEWWORLD']}\n"
        + f"CONFIG_MAC_OLDWORLD={values['CONFIG_MAC_OLDWORLD']}\n"
    )
    for requirement in required_symbols:
        result += f'{requirement}=y\n'
    for symbol, value in ppc_values:
        if value != 'auto':
            result += f'{symbol}={value}\n'
    validate_device_config_syntax(result, 'generated PPC device preset')
    return result


def write_ppc_device_config(base_path: pathlib.Path, path: pathlib.Path, state: ConfigState) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    base = base_path.read_text(encoding='utf-8')
    content = render_ppc_device_config(state.values, base)
    if path.exists() and path.read_text(encoding='utf-8') == content:
        return
    temp = path.with_name(path.name + '.tmp')
    temp.write_text(content, encoding='utf-8')
    os.replace(temp, path)


def sections(values: Optional[Dict[str, str]] = None) -> List[Tuple[str, List[Option]]]:
    result: List[Tuple[str, List[Option]]] = []
    source = OPTIONS if values is None else visible_options(values)
    for option in source:
        if not result or result[-1][0] != option.section:
            result.append((option.section, []))
        result[-1][1].append(option)
    return result


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--shell', metavar='CONFIG')
    group.add_argument('--write-ppc-devices', nargs=3, metavar=('CONFIG', 'BASE', 'OUTPUT'))
    group.add_argument('--dump-menu', action='store_true')
    args = parser.parse_args(argv)

    try:
        if args.shell:
            state = load_config(pathlib.Path(args.shell))
            sys.stdout.write(shell_assignments(state, dict(os.environ)))
            return 0
        if args.write_ppc_devices:
            config_path, base_path, output_path = args.write_ppc_devices
            state = load_config(pathlib.Path(config_path))
            write_ppc_device_config(pathlib.Path(base_path), pathlib.Path(output_path), state)
            return 0
        if args.dump_menu:
            for section, options in sections():
                print(section)
                for option in options:
                    print(f'  {option.key}={option.default}')
            return 0
    except (OSError, ValueError) as exc:
        print(f'error: {exc}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
