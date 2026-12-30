#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the actual host-tool routing blocks with admitted tool fixtures."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
host = (ROOT / "scripts/whp-build/host-tools.sh").read_text()

def block(start, end=None):
    pos = host.index(start)
    return host[pos:host.index(end, pos) if end else len(host)]

def executable(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/bin/sh\n" + text)
    path.chmod(0o755)
    return str(path)

with tempfile.TemporaryDirectory(prefix="whp managed handoff ") as name:
    root = Path(name).resolve()
    build = root / "build"
    seeds = root / "seed"
    log = root / "calls"
    native_sed = shutil.which("sed")
    native_perl = shutil.which("perl")
    assert native_sed and native_perl
    env = {"PATH": str(seeds) + os.pathsep + os.defpath,
           "SOURCE_DIR": str(ROOT), "SEEDS_DIR": str(ROOT / "seeds"),
           "BUILD_DIR": str(build), "WHP_HOST_OS": "linux",
           "WHP_HOST_KERNEL": "Linux", "WHP_HOST_ARCH": "x86_64",
           "WHP_NATIVE_TOOL_PREFIX": str(root / "unused-prefix"),
           "TEST_LOG": str(log), "TEST_NATIVE_SED": native_sed,
           "WHP_SHELL_PROBE_ONLY": "0", "WHP_PORTABLE_PROBE_ONLY": "0"}
    env["PYTHON"] = executable(root / "python", r'''
      tool=${1##*/ensure-}; tool=${tool%.py}
      printf '%s\n' "$tool" >> "$TEST_LOG"
      [ "${TEST_FAIL:-0}" = 0 ] || exit 1
      case "$tool" in
        make) printf '%s\n' "$BUILD_DIR/deps/make" ;;
        ninja) printf '%s\n' "${BUILD_DIR%/*}/.whp-host-tools/ninja-linux-x86_64/ninja" ;;
        *) printf '%s\n' "$BUILD_DIR/deps/$tool/bin/$tool" ;;
      esac
    ''')
    seed_make = executable(seeds / "make", 'if [ "$1" = --version ]; then echo "GNU Make 4.3"; else echo whp-gnu-make-ok; fi\n')
    seed_awk = executable(seeds / "awk", 'echo seed-awk\n')
    seed_sed = executable(seeds / "sed", '''
      if [ "$1" = --version ]; then echo "sed (GNU sed) 4.0"; else exec "$TEST_NATIVE_SED" "$@"; fi
    ''')
    seed_ninja = executable(seeds / "ninja", 'echo 1.13.0\n')
    managed = {}
    managed["make"] = executable(build / "deps/make/bin/make", 'if [ "$1" = --version ]; then echo "GNU Make 99.0"; else echo whp-gnu-make-ok; fi\n')
    managed["perl"] = str(build / "deps/perl/bin/perl")
    Path(managed["perl"]).parent.mkdir(parents=True)
    Path(managed["perl"]).symlink_to(native_perl)
    managed["gawk"] = executable(build / "deps/gawk/bin/gawk", 'echo managed-gawk\n')
    managed["sed"] = executable(build / "deps/sed/bin/sed", '''
      if [ "$1" = --version ]; then echo "sed (GNU sed) 99.0"; else exec "$TEST_NATIVE_SED" "$@"; fi
    ''')
    managed["ninja"] = executable(root / ".whp-host-tools/ninja-linux-x86_64/ninja", 'echo 1.13.99\n')
    initial = {"WHP_MAKE_SEED": seed_make, "MAKE_CMD": seed_make, "MAKE": seed_make,
               "WHP_PERL_SEED": native_perl, "PERL": native_perl,
               "WHP_AWK_SEED": seed_awk, "AWK": seed_awk,
               "WHP_SED_SEED": seed_sed}
    env.update(initial)
    setup = r'''
      set -eu
      . "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
      . "$SOURCE_DIR/scripts/whp-build/gnu-make.sh"
      whp_native_tool_prefix_find() { return 1; }
    '''
    blocks = {
        "perl": (block("BOOTSTRAP_PERL=$(whp_normalize_auto_switch", "# Auto revalidates"), "PERL", native_perl),
        "gawk": (block("BOOTSTRAP_GAWK=$(whp_normalize_auto_switch", "BOOTSTRAP_AUTOCONF=$(whp_normalize_auto_switch"), "AWK", seed_awk),
        "make": (block("BOOTSTRAP_MAKE=$(whp_normalize_auto_switch", "BOOTSTRAP_SED=$(whp_normalize_auto_switch"), "MAKE_CMD", seed_make),
        "sed": (block("BOOTSTRAP_SED=$(whp_normalize_auto_switch", "# These are outputs of this build"), "SED", seed_sed),
        "ninja": (block("BOOTSTRAP_NINJA=$(whp_normalize_auto_switch"), "NINJA_CMD", seed_ninja),
    }
    for tool, (code, variable, seed) in blocks.items():
        def select(mode, expected, called, **extra):
            log.write_text("")
            result = subprocess.run(
                ["/bin/sh", "-c", setup + code + f'\nprintf "%s\\n" "${variable}"'],
                env={**env, f"BOOTSTRAP_{tool.upper()}": mode, **extra},
                text=True, capture_output=True, timeout=20,
            )
            assert result.returncode == 0, (tool, mode, result.stderr)
            assert result.stdout.splitlines()[-1] == expected, (tool, mode, result.stdout)
            assert log.read_text().splitlines() == ([tool] if called else []), (tool, mode, log.read_text())
        select("auto", managed[tool], True)
        select("0", seed, False)
        select("auto", seed, True, TEST_FAIL="1")
        # A fresh auto run with an available host seed must not build on Linux.
        path = Path(managed[tool])
        moved = path.with_name(path.name + ".saved")
        path.rename(moved)
        try:
            select("auto", seed, False)
        finally:
            moved.rename(path)
        print(tool, "cached, disabled, failed and fresh handoffs passed")

    for option, expected in (("--print-seed", seed_sed), ("--print-sed", managed["sed"])):
        result = subprocess.run(["/bin/sh", str(ROOT / "seeds/sed.sh"), option],
                                env={**env, "SED": managed["sed"]}, capture_output=True, text=True, timeout=10)
        assert result.returncode == 0 and result.stdout.strip() == expected, result
    result = subprocess.run(["/bin/sh", str(ROOT / "seeds/sed.sh"), "--version"],
                            env={**env, "SED": managed["sed"]}, capture_output=True, text=True, timeout=10)
    assert result.returncode == 0 and "99.0" in result.stdout, result
    result = subprocess.run(["/bin/sh", str(ROOT / "seeds/perl.sh"), "--print-autotools-seed"],
                            env={**env, "WHP_PERL_SEED": managed["perl"]}, capture_output=True, text=True, timeout=10)
    assert result.returncode == 0 and result.stdout.strip() == managed["perl"], result
    print("sed root/active dispatch and managed Perl space path passed")
