#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The gettext compiler admission requires pointer authentication on arm64e."""

import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("ensure_gettext",
                                              ROOT / "scripts/ensure-gettext.py")
gettext = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gettext)

MACOS = "#define __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ 130000\n"
ARM64 = MACOS + "#define __aarch64__ 1\n#define __ARM_FEATURE_PAUTH 1\n"
# Clang 18 for arm64e: the arch macro without the ptrauth ABI.
ARM64E_NO_PAC = ARM64 + "#define __arm64e__ 1\n"
ARM64E_INTRINSICS = ARM64E_NO_PAC + "#define __PTRAUTH__ 1\n"
ARM64E = ARM64E_INTRINSICS + "#define WHP_GETTEXT_PTRAUTH_CALLS 1\n"


class TargetMacros(unittest.TestCase):
    def test_admitted(self):
        gettext.check_target_macros("arm64e", ARM64E)
        gettext.check_target_macros("arm64e", ARM64E.replace("#define __PTRAUTH__ 1\n", ""))
        gettext.check_target_macros("arm64", ARM64)

    def test_arm64e_without_pointer_authentication(self):
        with self.assertRaisesRegex(RuntimeError, "disables authenticated indirect calls"):
            gettext.check_target_macros("arm64e", ARM64E_NO_PAC)

    def test_intrinsics_without_authenticated_calls(self):
        with self.assertRaisesRegex(RuntimeError, "disables authenticated indirect calls"):
            gettext.check_target_macros("arm64e", ARM64E_INTRINSICS)

    def test_wrong_architecture(self):
        for arch, macros in (("arm64", ARM64E), ("arm64e", ARM64),
                             ("arm64", ARM64.replace(MACOS, ""))):
            with self.subTest(arch=arch), \
                 self.assertRaisesRegex(RuntimeError, "does not target macOS"):
                gettext.check_target_macros(arch, macros)


if __name__ == "__main__":
    unittest.main()
