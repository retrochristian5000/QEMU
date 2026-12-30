#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

path = Path(__file__).with_name("lpt-usb.py")
spec = importlib.util.spec_from_file_location("lpt_usb", path)
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)


class TestBridge(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.job = Path(self.tmp.name) / "job.ps"
        self.job.write_bytes(b"%!PS\nshowpage\n")
        self.calls = []

    def command(self, args, timeout=60):
        self.calls.append(args)
        if args[0] == "lpstat":
            return "device for Brother: usb://Brother/MFC-290C\n"
        if args[0] == "gs":
            output = next(a for a in args if a.startswith("-sOutputFile="))
            Path(output.split("=", 1)[1]).write_bytes(b"%PDF-1.4\n")
            return ""
        if args[0] == "lp":
            self.assertEqual(args[1:5], ["-h", "localhost", "-d", "Brother"])
            self.assertTrue(Path(args[-1]).read_bytes().startswith(b"%PDF-"))
            return "request id is Brother-1"
        self.fail(f"unexpected command: {args}")

    def test_inspect_only(self):
        with patch.object(bridge, "command", self.command):
            self.assertIn("no job submitted",
                          bridge.bridge(self.job, "Brother", "postscript"))
        self.assertEqual([a[0] for a in self.calls], ["lpstat"])

    def test_conversion_and_submit(self):
        with patch.object(bridge, "command", self.command):
            self.assertEqual(bridge.bridge(self.job, "Brother", "postscript",
                                           True), "request id is Brother-1")
        self.assertEqual([a[0] for a in self.calls], ["lpstat", "gs", "lp"])

    def test_pdf_submit(self):
        self.job.write_bytes(b"%PDF-1.4\n")
        with patch.object(bridge, "command", self.command):
            bridge.bridge(self.job, "Brother", "pdf", True)
        self.assertEqual([a[0] for a in self.calls], ["lpstat", "lp"])

    def test_network_queue_rejected(self):
        with patch.object(bridge, "command", return_value=
                          "device for Brother: ipp://printer/ipp/print\n") as c:
            with self.assertRaises(ValueError):
                bridge.bridge(self.job, "Brother", "postscript", True)
            self.assertEqual(c.call_count, 1)

    def test_invalid_capture(self):
        self.job.write_bytes(b"raw printer bytes")
        with patch.object(bridge, "command") as c:
            with self.assertRaises(ValueError):
                bridge.bridge(self.job, "Brother", "postscript", True)
            c.assert_not_called()

    def test_bad_queue(self):
        with patch.object(bridge, "command") as c:
            with self.assertRaises(ValueError):
                bridge.bridge(self.job, "-d", "postscript", True)
            c.assert_not_called()


if __name__ == "__main__":
    unittest.main()
