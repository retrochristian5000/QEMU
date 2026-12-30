#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("ensure_pulse", ROOT / "scripts/ensure-pulseaudio.py")
pulse = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pulse)


class PulseBootstrapTest(unittest.TestCase):
    def test_runtime_origins(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            glib, prefix = root / "glib", root / "pulse"
            images = [str(glib / "lib/libglib-2.0.0.dylib"),
                      str(prefix / "lib/libpulse.0.dylib"),
                      str(prefix / "lib/libpulse-mainloop-glib.0.dylib"),
                      str(prefix / "lib/pulseaudio/libpulsecommon-17.0.dylib")]
            pulse.check_images(images, glib, prefix)
            with self.assertRaisesRegex(RuntimeError, "foreign"):
                pulse.check_images(images + [str(glib / "lib/qemu/old/lib/libglib-2.0.0.dylib")], glib, prefix)
            for foreign in ("libglib-2.0.0.dylib", "libpulse-mainloop-glib.0.dylib"):
                with self.assertRaisesRegex(RuntimeError, "foreign"):
                    pulse.check_images(images + [str(root / "foreign" / foreign)], glib, prefix)
            with self.assertRaisesRegex(RuntimeError, "missing"):
                pulse.check_images(images[:-1], glib, prefix)


if __name__ == "__main__":
    unittest.main()
