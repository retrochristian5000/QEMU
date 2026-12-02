#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Pack, fetch and stage revision-matched WHP SeaBIOS release bundles."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = '.github/workflows/seabios-release.yml'
HELPER = 'scripts/whp-build/seabios-release.py'
INPUTS = ('roms', WORKFLOW, HELPER)
BASE = 'https://github.com/retrochristian5000/QEMU/releases/download'
LIMIT = 4 * 1024 * 1024
BIOS = ('bios.bin', 'bios-256k.bin', 'bios-microvm.bin', 'ide-isa.rom',
        'bios-440bx.bin')
VGA = ('vgabios.bin', 'vgabios-cirrus.bin', 'vgabios-stdvga.bin',
       'vgabios-vmware.bin', 'vgabios-qxl.bin', 'vgabios-virtio.bin',
       'vgabios-ramfb.bin', 'vgabios-bochs-display.bin', 'vgabios-ati.bin')
MCU = ('seabios-ct1741.bin',)
NAMES = BIOS + VGA + MCU
SIZES = dict(zip(BIOS, (131072, 262144, 131072, None, 262144)))
SIZES[MCU[0]] = 8192


def git(*args):
    return subprocess.check_output(
        [os.environ.get('GIT', 'git'), '-C', str(ROOT), *args],
        text=True).strip()


def identity():
    if git('status', '--porcelain', '--untracked-files=normal',
           '--ignore-submodules=none', '--', *INPUTS):
        raise ValueError('local ROM inputs differ from the committed tree')
    inputs = git('rev-parse', *('HEAD:' + p for p in INPUTS))
    return 'seabios-v1-' + hashlib.sha256(inputs.encode()).hexdigest()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check_rom(name, data):
    size = SIZES.get(name)
    if size is not None:
        if len(data) != size:
            raise ValueError(f'{name}: expected {size} bytes')
    elif (not 512 <= len(data) <= 131072 or len(data) % 512 or
          data[:2] != b'\x55\xaa'):
        raise ValueError(f'{name}: invalid option ROM signature or size')
    if name == 'ide-isa.rom' and (data[2] * 512 != len(data) or
                                  sum(data) % 256):
        raise ValueError('invalid IDE option ROM checksum or length')


def atomic_write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_file() and path.stat().st_size == len(data) and path.read_bytes() == data:
        return
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
        temp = Path(tmp.name)
        try:
            tmp.write(data)
            tmp.close()
            temp.chmod(0o644)
            os.replace(temp, path)
        finally:
            temp.unlink(missing_ok=True)


def load(archive, key):
    if archive.stat().st_size > LIMIT:
        raise ValueError('firmware bundle exceeds size limit')
    with zipfile.ZipFile(archive) as z:
        entries = z.infolist()
        if (len(entries) != len(NAMES) + 1 or
                {e.filename for e in entries} != set(NAMES) | {'manifest.json'} or
                sum(e.file_size for e in entries) > LIMIT):
            raise ValueError('unexpected firmware bundle members or size')
        manifest = json.loads(z.read('manifest.json'))
        if manifest['key'] != key or set(manifest['sha256']) != set(NAMES):
            raise ValueError('firmware manifest does not match selected inputs')
        if manifest['seabios'] != git('rev-parse', 'HEAD:roms/seabios'):
            raise ValueError('firmware source pin mismatch')
        data = {}
        for name in NAMES:
            payload = z.read(name)
            check_rom(name, payload)
            if digest(payload) != manifest['sha256'][name]:
                raise ValueError(f'{name}: SHA-256 mismatch')
            data[name] = payload
        if data['bios-440bx.bin'] != data['bios-256k.bin']:
            raise ValueError('440BX alias mismatch')
        return data


def pack(directory, archive):
    key = identity()
    data = {name: (directory / name).read_bytes() for name in NAMES}
    for name, payload in data.items():
        check_rom(name, payload)
    manifest = {'key': key, 'qemu': git('rev-parse', 'HEAD'),
                'seabios': git('rev-parse', 'HEAD:roms/seabios'),
                'sha256': {n: digest(d) for n, d in data.items()}}
    with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as z:
        z.writestr('manifest.json', json.dumps(manifest, sort_keys=True))
        for name, payload in data.items():
            z.writestr(name, payload)
    load(archive, key)


def fetch(cache, network):
    key = identity()
    archive = cache / key / 'seabios-roms.zip'
    if archive.is_file():
        try:
            load(archive, key)
            return archive.resolve()
        except (OSError, ValueError, KeyError, TypeError, RuntimeError, zipfile.BadZipFile):
            print('SeaBIOS cached bundle failed validation', file=sys.stderr)
    if not network:
        raise ValueError('no valid cached bundle and downloads are disabled')
    archive.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=archive.parent, delete=False) as tmp:
        temp = Path(tmp.name)
        try:
            url = f'{BASE}/{key}/seabios-roms.zip'
            with urllib.request.urlopen(url, timeout=15) as response:
                payload = response.read(LIMIT + 1)
            if len(payload) > LIMIT:
                raise ValueError('firmware download exceeds size limit')
            tmp.write(payload)
            tmp.close()
            load(temp, key)
            os.replace(temp, archive)
        finally:
            temp.unlink(missing_ok=True)
    return archive.resolve()


def stage(archive, args):
    if args and args[0] == '--vgabios':
        names, args = VGA, args[1:]
    elif args and args[0] == '--ct1741-prebuilt':
        names, args = MCU, args[1:]
    elif args and args[0] == '--ct1741':
        names, args = MCU, args[3:]
    else:
        names = BIOS if len(args) == 5 else BIOS[:4]
    outputs = tuple(map(Path, args))
    if tuple(p.name for p in outputs) != names:
        raise ValueError('unexpected SeaBIOS output list')
    data = load(archive, identity())
    for path in outputs:
        atomic_write(path, data[path.name])


def main():
    action, *args = sys.argv[1:]
    if action == 'key' and not args:
        print(identity())
    elif action == 'pack' and len(args) == 2:
        pack(*map(Path, args))
    elif action == 'verify' and len(args) == 1:
        load(Path(args[0]), identity())
    elif action == 'fetch' and len(args) == 2:
        print(fetch(Path(args[0]), args[1] == '1'))
    elif action == 'stage' and len(args) > 1:
        stage(Path(args[0]), args[1:])
    else:
        raise ValueError('invalid SeaBIOS release command')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, RuntimeError,
            subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        sys.exit(f'SeaBIOS release: {error}')
