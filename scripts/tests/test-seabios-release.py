#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path
import os
import tempfile
import unittest
from unittest import mock
import zipfile

# macOS reaches the temporary directory through a symlink (/var/folders is
# /private/var/folders) and reports working directories physically. Create
# temporary roots in their physical spelling so expected paths match.
tempfile.tempdir = os.path.realpath(tempfile.gettempdir())

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    'release', ROOT / 'scripts/whp-build/seabios-release.py')
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class ReleaseTests(unittest.TestCase):
    def test_pack_stage_cache_and_reject_corruption(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            pin = 'a' * 40
            key = 'seabios-v1-test'
            with mock.patch.object(release, 'identity', return_value=key), \
                 mock.patch.object(release, 'git', return_value=pin):
                inputs = root / 'inputs'
                inputs.mkdir()
                for name in release.NAMES:
                    size = release.SIZES.get(name)
                    data = bytes(size) if size else b'\x55\xaa\x01' + bytes(509)
                    if name == 'ide-isa.rom':
                        data = data[:-1] + bytes([-sum(data) % 256])
                    (inputs / name).write_bytes(data)
                archive = root / key / 'seabios-roms.zip'
                archive.parent.mkdir()
                release.pack(inputs, archive)
                self.assertEqual(release.fetch(root, False), archive)
                outputs = [str(root / 'out' / n) for n in release.BIOS]
                release.stage(archive, outputs)
                self.assertEqual(Path(outputs[0]).stat().st_size, 131072)
                before = Path(outputs[0]).stat().st_mtime_ns
                release.stage(archive, outputs)
                self.assertEqual(Path(outputs[0]).stat().st_mtime_ns, before)
                with self.assertRaises(ValueError):
                    release.load(archive, 'wrong-key')
                with zipfile.ZipFile(archive, 'a') as z:
                    z.writestr('../unexpected', b'x')
                with self.assertRaises(ValueError):
                    release.load(archive, key)
                with mock.patch.object(release.urllib.request, 'urlopen') as net:
                    with self.assertRaises(ValueError):
                        release.fetch(root, False)
                    net.assert_not_called()


if __name__ == '__main__':
    unittest.main()
