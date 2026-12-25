#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the pinned LLVM and QEMU SDK probes without a proprietary SDK."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument("--llvm-cmake", type=Path,
                    default=ROOT / "toolchains/llvm-project/llvm/CMakeLists.txt")
parser.add_argument("--bootstrap", type=Path,
                    default=ROOT / "scripts/bootstrap-native-clang.bash")
args = parser.parse_args()
llvm = args.llvm_cmake.read_text(encoding="utf-8").split(
    "  set(_llvm_macos_sdk_check [[\n", 1)[1].split(
    "int main(void) { return 0; }", 1)[0]
bootstrap = args.bootstrap.read_text(encoding="utf-8").split(
    'probe_source="$(cat <<\'SOURCE\'\n', 1)[1].split(
    "typedef char whp_native_lp64", 1)[0]
assert llvm == bootstrap, "LLVM and QEMU Apple platform checks diverged"
clang = shutil.which("clang")
assert clang, "clang is required for Apple target macro regression"
with tempfile.TemporaryDirectory(prefix="whp-target-conditionals-") as tmp:
    directory = Path(tmp)
    header = directory / "TargetConditionals.h"
    source = directory / "probe"
    source.write_text(llvm + "int main(void) { return 0; }\n", encoding="utf-8")
    macos = "#define TARGET_OS_OSX 1\n"
    cases = [
        ("arm64-apple-macosx14.0", macos, True),
        ("arm64e-apple-macosx14.0", macos, True),
        ("x86_64-apple-macosx14.0", macos, True),
        ("arm64-apple-ios17.0", macos, False),
        ("arm64-apple-ios17.0-macabi", macos, False),
        ("arm64-apple-ios17.0-simulator", macos, False),
        ("arm64-apple-driverkit23.0", macos, False),
        ("x86_64-unknown-linux-gnu", macos, False),
        ("arm64-apple-macosx14.0", "#define TARGET_OS_OSX 0\n", False),
        ("arm64-apple-macosx14.0", "", False),
    ]
    for flag in ("IPHONE", "IOS", "MACCATALYST", "SIMULATOR", "DRIVERKIT",
                 "WATCH", "TV", "VISION"):
        cases.append(("arm64-apple-macosx14.0",
                      macos + "#define TARGET_OS_" + flag + " 1\n", False))
    for language in ("c", "c++"):
        for target, contents, success in cases:
            # Some Clang versions predefine TARGET_OS_* on Apple targets.
            # The synthetic SDK must decide these values, including the
            # missing-definition case, rather than inheriting the driver.
            reset = "#undef TARGET_OS_OSX\n" + "".join(
                f"#undef TARGET_OS_{name}\n"
                for name in ("IPHONE", "IOS", "MACCATALYST", "SIMULATOR",
                             "DRIVERKIT", "WATCH", "TV", "VISION")
            )
            header.write_text(reset + contents, encoding="utf-8")
            result = subprocess.run(
                [clang, "-target", target, "-x", language, "-fsyntax-only",
                 "-nostdinc", "-I", str(directory), str(source)],
                capture_output=True, text=True)
            assert (result.returncode == 0) == success, (
                language, target, contents, result.stderr)
        header.unlink()
        result = subprocess.run(
            [clang, "-target", "arm64-apple-macosx14.0", "-x", language,
             "-fsyntax-only", "-nostdinc", "-I", str(directory), str(source)],
            capture_output=True, text=True)
        assert result.returncode != 0 and "TargetConditionals.h" in result.stderr
print("LLVM TargetConditionals: 38 C/C++ checks passed")
