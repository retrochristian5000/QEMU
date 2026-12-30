#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the host ABI of QEMU's linked thin macOS artifacts."""

import argparse
import json
from pathlib import Path
import struct
import sys


OBJECT_TYPES = {
    "executable": (2,),       # MH_EXECUTE
    "shared module": (6, 8),  # MH_DYLIB or MH_BUNDLE
    "custom": (2,),           # Signed emulator produced from the unsigned link
}


def check_output(path, target_type):
    with path.open("rb") as binary:
        header = binary.read(32)
    if len(header) != 32:
        raise ValueError("truncated Mach-O header")
    magic, cpu, subtype, file_type = struct.unpack_from("<4I", header)
    if magic != 0xFEEDFACF or cpu != 0x0100000C:
        raise ValueError("not a thin 64-bit ARM Mach-O file")
    # The high byte holds capability flags, not the CPU subtype.
    if subtype & 0x00FFFFFF != 2:
        raise ValueError(f"found ARM CPU subtype {subtype & 0x00FFFFFF}, not arm64e")
    if file_type not in OBJECT_TYPES[target_type]:
        raise ValueError(f"unexpected Mach-O file type {file_type}")


def verify(root, requested):
    # Use the current build graph, not a directory glob that could include
    # stale emulators or an unrelated guest firmware artifact.
    graph = json.loads((root / "meson-info/intro-targets.json").read_text(encoding="utf-8"))
    full = "all" in requested
    covered = set()
    errors = []
    for target in graph:
        name, kind = target["name"], target["type"]
        architecture_target = (
            (kind == "executable" and name.startswith("qemu-")) or
            (kind == "custom" and name.startswith("qemu-system-")) or
            (kind == "shared module" and target["installed"])
        )
        if not architecture_target:
            continue
        files = [Path(filename) for filename in target["filename"]]
        names = {name, *(path.name for path in files)}
        names.update(str(path.relative_to(root)) for path in files
                     if path.is_absolute() and path.is_relative_to(root))
        selected = requested.intersection(names)
        unsigned_input = (kind == "executable" and name.startswith("qemu-system-") and
                          name.endswith("-unsigned") and name[:-len("-unsigned")] in requested)
        if not (selected or unsigned_input or
                (full and (target["build_by_default"] or target["installed"])) or
                ("modules" in requested and kind == "shared module")):
            continue
        covered.update(selected)
        if not files:
            errors.append(f"{name}: Meson did not record a linked output")
        for path in files:
            try:
                output = (root / path).resolve()
                if not output.is_relative_to(root):
                    raise ValueError("output resolves outside the QEMU build directory")
                check_output(output, kind)
            except (OSError, RuntimeError, ValueError) as exc:
                errors.append(f"{path}: expected thin arm64e Mach-O: {exc}")

    for name in sorted(requested - covered):
        if Path(name).name.startswith("qemu-system-"):
            errors.append(f"{name}: requested emulator is absent from the Meson target graph")
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("targets", nargs="+")
    args = parser.parse_args()
    try:
        errors = verify(args.build_dir.resolve(), set(args.targets))
    except (OSError, ValueError, TypeError, KeyError, RuntimeError) as exc:
        errors = [f"cannot verify arm64e QEMU build artifacts: {exc}"]
    for error in errors:
        print(f"error: {error}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
