#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check actual ROM target wiring, independent outputs and tune cache keys."""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TUNES = ('i486', 'pentium', 'k6-2')

with tempfile.TemporaryDirectory(prefix='whp-tuned-roms-') as tmp:
    work = Path(tmp)
    roms = work / 'roms'
    fw = roms / 'seabios'
    fw.mkdir(parents=True)
    for name in ('Makefile', 'seabios-toolchain-id.py', 'config.seabios-256k',
                 *(f'config.seabios-256k-tuned-{t}' for t in TUNES)):
        shutil.copyfile(ROOT / 'roms' / name, roms / name)
    (fw / 'Makefile').write_text(
        'all: $(OUT)bios.bin\noldnoconfig: ; @:\n'
        '$(OUT)bios.bin:\n\t@mkdir -p $(dir $@)\n'
        '\t@printf "%s\\n" "$(BIOS_CPU)" "$(BIOS_TUNE)" '
        '"$(ROM_LAYOUT_VARIANT)" > $@\n')
    def make(*args):
        subprocess.run(['make', '-C', str(roms), 'SEABIOS_CROSS_PREFIX=',
                        *args], check=True, stdout=subprocess.DEVNULL)
    # Even explicit inherited ISA/tune settings may not replace the named
    # tune-only contract. The generic target retains separate configuration.
    make('-j3', 'seabios-tuned', 'SEABIOS_CPU_PROFILE=pentium',
         'SEABIOS_CPU_TUNE=athlon')
    build = work / 'build/firmware/seabios'
    output = work / 'build/pc-bios'
    for tune in TUNES:
        sub = build / f'seabios-256k-tuned-{tune}'
        expected = f'i386\n{tune}\nseabios-256k\n'
        assert (sub / 'bios.bin').read_text() == expected
        assert (output / f'bios-tuned-{tune}-256k.bin').read_text() == expected
        stamp = (sub / '.whp-seabios-source').read_text()
        assert f'cpu_tune={tune}\n' in stamp
        assert 'cpu_profile=i386\n' in stamp
        assert (sub / '.config').read_text() == (roms / f'config.seabios-256k-tuned-{tune}').read_text()
    assert not (output / 'bios-256k.bin').exists()
    # An unchanged tuning contract is reusable.
    before = [(build / f'seabios-256k-tuned-{t}' / 'bios.bin').stat().st_mtime_ns
              for t in TUNES]
    make('seabios-tuned')
    assert before == [(build / f'seabios-256k-tuned-{t}' / 'bios.bin').stat().st_mtime_ns
                      for t in TUNES]
    # An explicitly tuned ordinary build invalidates only its own stamp.
    make('build-seabios-config-seabios-256k')
    ordinary = build / 'seabios-256k' / 'bios.bin'
    assert ordinary.read_text() == 'i386\n\nseabios-256k\n'
    make('build-seabios-config-seabios-256k', 'SEABIOS_CPU_TUNE=i486')
    assert ordinary.read_text() == 'i386\ni486\nseabios-256k\n'
    assert before == [(build / f'seabios-256k-tuned-{t}' / 'bios.bin').stat().st_mtime_ns
                      for t in TUNES]
print('SeaBIOS tune-only ROM wiring and independent rebuild checks passed')
