#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("ensure_gtk", ROOT / "scripts/ensure-gtk.py")
gtk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gtk)


class GTKBootstrapTest(unittest.TestCase):
    def test_runtime_provider_identity(self):
        glib = Path("/private/glib").resolve()
        prefix = Path("/private/gtk").resolve()
        images = [str(glib / "lib" / ("lib" + name + "-2.0.0.dylib"))
                  for name in ("glib", "gobject", "gio")]
        images += [str(prefix / "lib" / ("lib" + name + "-3.0.dylib"))
                   for name in ("gtk", "gdk")]
        gtk.check_images(images, glib, prefix)
        with self.assertRaisesRegex(RuntimeError, "foreign glib"):
            gtk.check_images(images + [str(glib / "lib/qemu/old/lib/libglib-2.0.0.dylib")], glib, prefix)
        with self.assertRaisesRegex(RuntimeError, "foreign glib"):
            gtk.check_images(images + ["/opt/homebrew/lib/libglib-2.0.0.dylib"], glib, prefix)
        with self.assertRaisesRegex(RuntimeError, "missing"):
            gtk.check_images(images[:-1], glib, prefix)


if __name__ == "__main__":
    unittest.main()
