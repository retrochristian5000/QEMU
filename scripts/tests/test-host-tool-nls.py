#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify opt-in NLS across the pinned build-tool forks."""

import argparse
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MODES = (
    ("default", [], "no"),
    ("enabled", ["--enable-nls"], "yes"),
    ("disabled", ["--disable-nls"], "no"),
)


def run(command, cwd):
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True,
                            timeout=180)
    assert result.returncode == 0, (
        f"{command[0]} exited {result.returncode}:\n"
        + result.stdout[-2000:] + result.stderr[-2000:]
    )
    return result.stdout


def check_generated(source, name, temp):
    configure = source.resolve() / "configure"
    help_text = run([str(configure), "--help"], temp)
    assert "--enable-nls" in help_text and "default: no" in help_text, name
    for label, flags, expected in MODES:
        directory = temp / f"{name}-{label}"
        directory.mkdir()
        output = run([str(configure), *flags], directory)
        # Gawk recursively configures its extension tree. Checking only the
        # last or the first occurrence can hide a conflicting NLS default.
        requested = re.findall(r"checking whether NLS is requested\.\.\. (yes|no)", output)
        selected = re.findall(r"checking whether to use NLS\.\.\. (yes|no)", output)
        count = 2 if name == "gawk" else 1
        assert requested == selected == [expected] * count, (
            name, label, requested, selected
        )
        print(f"{name}: {label} -> {expected} ({count} configure stages)")


def check_make(source, macro, autoconf, temp):
    # Make's maintainer checkout intentionally does not track configure or
    # generated gettext/gnulib macros. Generate a real configure probe from
    # its package-specific policy and an unmodified installed AM_NLS macro.
    text = (source / "configure.ac").read_text()
    start = text.index("AC_ARG_ENABLE([nls],")
    stop = text.index("\n\n", start)
    assert start < text.index("gl_INIT") < text.index("AM_GNU_GETTEXT([external])")
    policy = text[start:stop]
    make = temp / "make-configure"
    make.mkdir()
    (make / "configure.ac").write_text(
        "AC_INIT([WHP Make NLS policy], [1])\n"
        + policy + "\n"
        + f"m4_include([{macro.resolve()}])\n"
        + "AC_DEFUN([WHP_GETTEXT_FIXTURE], [AC_REQUIRE([AM_NLS])])\n"
        + "WHP_GETTEXT_FIXTURE\n"
        + "AC_MSG_NOTICE([WHP_NLS=$USE_NLS])\nAC_OUTPUT\n"
    )
    run([autoconf], make)
    for label, flags, expected in MODES:
        directory = temp / f"make-{label}"
        directory.mkdir()
        output = run([str(make / "configure"), *flags], directory)
        assert f"WHP_NLS={expected}" in output, (label, output)
        print(f"make: {label} -> {expected} (generated policy probe)")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bash-source", type=Path, default=ROOT / "toolchains/bash")
    parser.add_argument("--gawk-source", type=Path, default=ROOT / "toolchains/gawk")
    parser.add_argument("--make-source", type=Path, default=ROOT / "toolchains/make")
    parser.add_argument("--gettext-nls-macro", type=Path,
                        default=Path("/usr/share/aclocal/nls.m4"))
    parser.add_argument("--autoconf", default=shutil.which("autoconf"))
    args = parser.parse_args()
    assert args.autoconf, "autoconf is required"
    assert args.gettext_nls_macro.is_file(), "upstream gettext nls.m4 is required"
    with tempfile.TemporaryDirectory(prefix="whp-nls-policy-") as directory:
        temp = Path(directory)
        check_generated(args.bash_source, "bash", temp)
        check_generated(args.gawk_source, "gawk", temp)
        check_make(args.make_source, args.gettext_nls_macro, args.autoconf, temp)


if __name__ == "__main__":
    main()
