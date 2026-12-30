#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise platform selection against real Meson compiler checks."""
from pathlib import Path
import subprocess
import tempfile
import sys

root = Path(__file__).resolve().parents[2]
source = (root / 'meson/compiler/languages/meson.build').read_text()
policy = source[source.index('# Darwin is a kernel family'):source.index('all_languages =')]
meson = (root / 'meson.build').read_text()
audio = (root / 'meson/audio-deps/meson.build').read_text()

# Check the exact feature gates in the production configuration rather than
# merely trusting an independent reimplementation of the platform check.
for feature in ('pvg', 'hvf', 'cocoa', 'vmnet'):
    assert f"get_option('{feature}').require(host_macos," in meson
assert "get_option('coreaudio').require(host_macos," in audio
assert "if host_macos\n    iokit = dependency" in meson
assert "host_macos and iokit.found()" in meson
assert "if host_macos\n  entitlement =" in meson
assert "CONFIG_DARWIN', host_os == 'darwin'" in meson

def run_case(work, name, system, target, expected, extra=()):
    project = work / name
    project.mkdir()
    (project / 'meson.build').write_text(
        "project('apple-platform-api', 'c')\ncc = meson.get_compiler('c')\n"
        f"host_os = '{system}'\n" + policy +
        "conf = configuration_data()\nconf.set('MACOS', host_macos)\n"
        "configure_file(output: 'policy.h', configuration: conf)\n")
    args = list(extra)
    if target is not None:
        (project / 'TargetConditionals.h').write_text(target)
        args.append('-Dc_args=-I' + str(project))
    result = subprocess.run(['meson', 'setup', str(project / 'build'), str(project), *args],
                            text=True, capture_output=True)
    if expected is None:
        assert result.returncode != 0 and 'Cannot determine Apple target platform' in result.stdout, result.stdout + result.stderr
    else:
        assert result.returncode == 0, result.stdout + result.stderr
        config = (project / 'build/policy.h').read_text()
        assert ('#define MACOS' in config) == expected, config

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    run_case(work, 'macos', 'darwin', '#define TARGET_OS_OSX 1\n', True)
    run_case(work, 'ios', 'darwin', '#define TARGET_OS_OSX 0\n', False)
    run_case(work, 'unknown-sdk', 'darwin', '/* no platform macro */\n', None)
    run_case(work, 'linux', 'linux', '', False)
    if sys.platform == 'darwin':
        for sdk, triple, expected in (
            ('macosx', 'arm64-apple-macos12.0', True),
            ('iphoneos', 'arm64-apple-ios15.0', False),
        ):
            sysroot = subprocess.check_output(['xcrun', '--sdk', sdk, '--show-sdk-path'], text=True).strip()
            clang = subprocess.check_output(['xcrun', '--sdk', sdk, '--find', 'clang'], text=True).strip()
            cross = work / (sdk + '.ini')
            cross.write_text(
                f"[binaries]\nc = ['{clang}', '-target', '{triple}', '-isysroot', '{sysroot}']\n"
                "[host_machine]\nsystem = 'darwin'\ncpu_family = 'aarch64'\ncpu = 'aarch64'\nendian = 'little'\n"
                "[properties]\nneeds_exe_wrapper = true\n")
            run_case(work, 'native-sdk-' + sdk, 'darwin', None, expected,
                     ('--cross-file', str(cross)))
print('Apple platform API classification and feature gates passed')
