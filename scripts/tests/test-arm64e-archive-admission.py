#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Archive admission invariants must survive python -O and -OO."""

import importlib.util
from pathlib import Path
import struct
import unittest

spec = importlib.util.spec_from_file_location(
    "arm64e_archive", Path(__file__).with_name("test-llvm-ar-arm64e.py"))
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)


def member(name, data):
    return (f"{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}"
            + chr(96) + "\n").encode("ascii") + data + b"\n" * (len(data) % 2)


class AdmissionTests(unittest.TestCase):
    def test_padding(self):
        original = b"object!"
        self.assertTrue(probe.member_matches(original, original))
        self.assertTrue(probe.member_matches(original + b"\n", original))
        self.assertFalse(probe.member_matches(original + b"\0", original))
        self.assertFalse(probe.member_matches(original + b"\n\n", original))
        self.assertFalse(probe.member_matches(b"Object!\n", original))

    def test_wrong_abi(self):
        data = struct.pack("<8I", 0xfeedfacf, 0x0100000c, 0, 1, 0, 0, 0, 0)
        with self.assertRaisesRegex(probe.ArchiveProbeError, "wrong ARM64e ABI"):
            probe.exports(data)

    def test_macos_executable_abi1(self):
        data = struct.pack("<8I", 0xfeedfacf, 0x0100000c, 0x81000002,
                           2, 0, 0, 0, 0)
        probe.check_macos_executable(data)

    def test_macos_executable_wrong_subtypes(self):
        for subtype in (0, 2, 0x80000002, 0x82000002, 0xc1000002,
                        0x8100000c):
            with self.subTest(subtype=hex(subtype)):
                data = struct.pack("<8I", 0xfeedfacf, 0x0100000c, subtype,
                                   2, 0, 0, 0, 0)
                with self.assertRaisesRegex(probe.ArchiveProbeError,
                                            f"subtype={subtype:#010x}"):
                    probe.check_macos_executable(data)

    def test_macos_executable_wrong_type_or_cpu(self):
        for cpu, kind in ((0x0100000c, 1), (0x0100000c, 6),
                          (0x01000007, 2)):
            with self.subTest(cpu=hex(cpu), kind=kind):
                data = struct.pack("<8I", 0xfeedfacf, cpu, 0x81000002,
                                   kind, 0, 0, 0, 0)
                with self.assertRaisesRegex(probe.ArchiveProbeError,
                                            "wrong linked macOS"):
                    probe.check_macos_executable(data)

    def test_macos_executable_truncated(self):
        with self.assertRaisesRegex(probe.ArchiveProbeError, "truncated"):
            probe.check_macos_executable(bytes(16))

    def test_object_still_rejects_abi1(self):
        data = struct.pack("<8I", 0xfeedfacf, 0x0100000c, 0x81000002,
                           1, 0, 0, 0, 0)
        with self.assertRaisesRegex(probe.ArchiveProbeError, "wrong ARM64e ABI"):
            probe.exports(data)

    def test_negative_size(self):
        data = bytearray(b"!<arch>\n" + member("a.o", b""))
        data[56:66] = b"-60       "
        with self.assertRaisesRegex(probe.ArchiveProbeError, "member size"):
            probe.members(data)

    def test_negative_name_length(self):
        with self.assertRaisesRegex(probe.ArchiveProbeError, "name length"):
            probe.members(b"!<arch>\n" + member("#1/-1", b"x"))

    def test_empty_index(self):
        with self.assertRaisesRegex(probe.ArchiveProbeError, "truncated Darwin ranlib"):
            probe.audit(b"!<arch>\n" + member("__.SYMDEF", b""))

    def test_inventory(self):
        data = b"!<arch>\n" + member("__.SYMDEF", bytes(8)) + member("a.o", b"")
        with self.assertRaisesRegex(probe.ArchiveProbeError, "member inventory"):
            probe.audit(data, {"b.o": b""})

    def test_no_index(self):
        with self.assertRaisesRegex(probe.ArchiveProbeError, "exactly one"):
            probe.audit(b"!<arch>\n" + member("a.o", b""))


if __name__ == "__main__":
    unittest.main()
