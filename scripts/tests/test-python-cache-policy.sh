#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/scripts/whp-build/python-cache.sh"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
fail() { printf '%s\n' "$*" >&2; exit 42; }
python_core_usable() { [ "$core_ok" = 1 ]; }
ensure_pip() { printf 'pip\n' >> "$tmp/calls"; [ "$pip_ok" = 1 ]; }
python_clean=0
marker=$tmp/marker
expected_marker=expected
cached_python=/fake/python
TOOLCHAIN_DIR=$tmp
core_ok=1
pip_ok=1
printf '%s\n' "$expected_marker" > "$marker"
whp_python_cache_reuse
[ "$(cat "$tmp/calls")" = pip ]
rm "$tmp/calls"
# Repair failure must exit, not return the normal cache-miss status.
pip_ok=0
status=0
(whp_python_cache_reuse) 2>"$tmp/error" || status=$?
[ "$status" = 42 ]
grep -Fq 'refusing a native rebuild' "$tmp/error"
rm "$tmp/calls"
# Genuine rebuild reasons must bypass pip entirely.
for reason in clean marker missing core; do
    python_clean=0
    core_ok=1
    printf '%s\n' "$expected_marker" > "$marker"
    case "$reason" in
        clean) python_clean=1 ;;
        marker) printf 'different\n' > "$marker" ;;
        missing) rm "$marker" ;;
        core) core_ok=0 ;;
    esac
    if whp_python_cache_reuse; then exit 1; fi
    [ ! -e "$tmp/calls" ]
done
WORK_DIR=$tmp
expected_build_identity=identity
python_revision=revision
python_retain_build=0
whp_python_record_compiled_tree
[ ! -e "$WORK_DIR/.whp-build-identity" ]
python_retain_build=1
whp_python_record_compiled_tree
[ "$(cat "$WORK_DIR/.whp-build-identity")" = identity ]
[ "$(cat "$WORK_DIR/.whp-build-revision")" = revision ]

# A failed extension is renamed by CPython's import checker. Make install
# would otherwise consider the original shared-library target missing.
(
    cd "$tmp"
    mkdir -p Modules build/lib.fixture
    whp_python_check_install_ready
    printf 'failed\n' > Modules/_ssl_failed.cpython-315-darwin.so
    printf 'failed\n' > build/lib.fixture/_ctypes_failed.cpython-315-darwin.so
    printf 'ignored\n' > Modules/test_failed.c
    if whp_python_check_install_ready 2>error; then exit 1; fi
    grep -Fq 'Modules/_ssl.cpython-315-darwin.so' error
    grep -Fq 'build/lib.fixture/_ctypes.cpython-315-darwin.so' error
    # Stale quarantine files must not block a later successful rebuild.
    printf 'fixed\n' > Modules/_ssl.cpython-315-darwin.so
    ln -s ../../Modules/_ssl.cpython-315-darwin.so \
        build/lib.fixture/_ctypes.cpython-315-darwin.so
    whp_python_check_install_ready
    : > Modules/_ssl.cpython-315-darwin.so
    if whp_python_check_install_ready 2>/dev/null; then exit 1; fi
)
printf '%s\n' 'Python cache/rebuild policy: passed'
