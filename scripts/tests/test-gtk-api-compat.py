#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compile the isolated GTK API adapters against an installed GTK SDK."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gtk", choices=("3", "4"), required=True)
    args = parser.parse_args()
    pc = shlex.split(os.environ.get("PKG_CONFIG", "pkg-config"))
    cc = shlex.split(os.environ.get("CC", "cc"))
    module = "gtk+-3.0" if args.gtk == "3" else "gtk4"
    flags = shlex.split(subprocess.check_output(
        [*pc, "--cflags", module], text=True))
    source = '#include "ui/gtk-compat.h"\n'
    subprocess.run([*cc, *flags, "-I" + str(ROOT / "include"),
                    "-Werror=implicit-function-declaration",
                    "-Werror=incompatible-pointer-types", "-fsyntax-only",
                    "-x", "c", "-"], input=source, text=True, check=True)


if __name__ == "__main__":
    main()
