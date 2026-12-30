#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Regress native Homebrew discovery before QEMU's late provider setup."""

from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
build = (ROOT / "build.sh").read_text(encoding="utf-8")
make = (ROOT / "scripts/whp-build/gnu-make.sh").read_text(encoding="utf-8")

# The early Python seed, not build.sh, owns installed interpreter selection.
# Its Homebrew preference must precede generic PATH without depending on
# Homebrew itself. The public entry uses the seed before the later host tools.
python_seed = (ROOT / "seeds/python.sh").read_text(encoding="utf-8")
assert 'HOST_PYTHON=$(/bin/sh "$SEEDS_DIR/python.sh" --print-seed' in build
assert 'for variable in PYTHON WHP_PYTHON_SEED; do' in python_seed
assert 'if [ "$host_os" = macos ]; then' in python_seed
assert 'arm64|aarch64|arm64e) brew_prefix=/opt/homebrew' in python_seed
assert 'x86_64) brew_prefix=/usr/local' in python_seed
assert '"$brew_prefix/bin/python3"' in python_seed
assert 'for requested in python3 python; do' in python_seed
assert python_seed.index('"$brew_prefix/bin/python3"') < python_seed.index(
    'for requested in python3 python; do')
assert build.index('if [ -n "${PYTHON:-}" ]; then') < build.index(
    'HOST_PYTHON=$(/bin/sh "$SEEDS_DIR/python.sh" --print-seed')
assert build.index('WHP_PYTHON_BOOTSTRAP_SEED=$HOST_PYTHON') < build.index(
    '. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"')

# GNU Make needs a validated seed before its managed bootstrap. Probe the
# architecture's Homebrew gmake, not the opposite (possibly Rosetta) prefix.
assert 'arm64|aarch64|arm64e) whp_make_brew_prefix=/opt/homebrew' in make
assert 'x86_64) whp_make_brew_prefix=/usr/local' in make
assert '"$whp_make_brew_prefix/bin/gmake"' in make
assert '"$whp_make_brew_prefix/opt/make/bin/gmake"' in make
assert make.index('"$whp_make_brew_prefix/bin/gmake"') < make.index(
    'for whp_make_candidate in gmake make')
# The entrypoint preserves requested Make before deferring to its seed.
# Explicit seed/MAKE_CMD/MAKE overrides must precede automatic discovery.
make_seed = (ROOT / "seeds/make.sh").read_text(encoding="utf-8")
assert 'WHP_MAKE_REQUESTED=${MAKE_CMD:-${MAKE:-}}' in build
assert 'if [ -n "${WHP_MAKE_SEED:-}" ] || [ -n "$WHP_MAKE_REQUESTED" ]; then' in build
assert build.index('WHP_MAKE_REQUESTED=${MAKE_CMD:-${MAKE:-}}') < build.index(
    'MAKE_CMD=$(/bin/sh "$SEEDS_DIR/make.sh" --print-seed)')
assert make_seed.index('for setting in WHP_MAKE_SEED MAKE_CMD MAKE; do') < make_seed.index(
    'selected=$(whp_find_gnu_make)')

# The POSIX helper must stay sourceable on hosts without Homebrew.
result = subprocess.run(
    ["/bin/sh", "-c", f'. "{ROOT}/scripts/whp-build/gnu-make.sh"; '
                      'whp_find_gnu_make >/dev/null'],
    check=False, capture_output=True, text=True,
)
assert result.returncode in (0, 1), result.stderr

# Exercise the actual managed Python handoff with contaminated parent inputs.
import os
import sys
import tempfile

start = build.index('if [ -z "${PYTHON:-}" ]; then\n    if [ "$BOOTSTRAP_PYTHON" = 0 ]')
end = build.index('\nif [ -z "${PYTHON:-}" ]; then', start + 1)
handoff = build[start:end]
with tempfile.TemporaryDirectory(prefix="whp-python-handoff-") as directory:
    fixture = Path(directory)
    (fixture / "scripts").mkdir()
    (fixture / "scripts/bootstrap-python.sh").write_text(
        '#!/bin/sh\nprintf "%s\\n" "$TEST_PYTHON"\n', encoding="utf-8",
    )
    (fixture / "sitecustomize.py").write_text(
        "raise SystemExit(71)\n", encoding="utf-8",
    )
    shell = (
        'set -eu\n'
        'whp_python_usable() { "$1" -c "import sys"; }\n'
        'whp_publish_tool_path() { :; }\n'
        'whp_command_dir() { :; }\n'
        + handoff
        + '\nif [ "$MANAGED" = 1 ]; then\n'
          '    "$PYTHON" -c "import os, site; '
          "assert site.ENABLE_USER_SITE is False; "
          "assert not any(k in os.environ for k in "
          "('PYTHONHOME', 'PYTHONPATH', 'PYTHONUSERBASE'))\"\n"
          'else\n'
          '    [ "$PYTHON" = "$TEST_PYTHON" ]\n'
          '    [ "$PYTHONHOME" = "$SOURCE_DIR/missing" ]\n'
          '    [ "$PYTHONPATH" = "$SOURCE_DIR" ]\n'
          '    [ "$PYTHONUSERBASE" = "$SOURCE_DIR" ]\n'
          '    [ "${PYTHONNOUSERSITE+x}" = "" ]\n'
          'fi\n'
    )
    for managed in (False, True):
        env = dict(os.environ, SOURCE_DIR=directory, TEST_PYTHON=sys.executable,
                   PYTHON="" if managed else sys.executable,
                   BOOTSTRAP_PYTHON="auto", WHP_GIT_SEED_SELECTED="1",
                   MANAGED=str(int(managed)), PYTHONHOME=str(fixture / "missing"),
                   PYTHONPATH=directory, PYTHONUSERBASE=directory)
        env.pop("PYTHONNOUSERSITE", None)
        result = subprocess.run(
            ["/bin/sh", "-c", shell], env=env, text=True,
            capture_output=True, timeout=10,
        )
        assert result.returncode == 0, result.stderr

print("early Homebrew Python and GNU Make selection: wiring verified")
