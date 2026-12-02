#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

submodule_name='toolchains/python-runtime'
[[ "$(git config -f .gitmodules --get "submodule.${submodule_name}.path" || true)" == "$submodule_name" ]]
[[ "$(git config -f .gitmodules --get "submodule.${submodule_name}.url" || true)" == 'https://github.com/retrochristian5000/Python.git' ]]
[[ "$(git config -f .gitmodules --get "submodule.${submodule_name}.branch" || true)" == main ]]

gitlink="$(git ls-tree HEAD -- "$submodule_name")"
read -r gitlink_mode gitlink_type expected_revision gitlink_path <<< "$gitlink"
if [[ "$gitlink_mode" != 160000 || "$gitlink_type" != commit ||
      ! "$expected_revision" =~ ^[0-9a-f]{40}$ ||
      "$gitlink_path" != "$submodule_name" ]]; then
    printf 'error: Python runtime is not registered as a pinned gitlink: %s\n' \
        "${gitlink:-<missing>}" >&2
    exit 1
fi

# Exercise the same non-rewinding reconciler used by the public bootstrap.
. "$ROOT/scripts/whp-build/shell-functions.sh"
whp_git_submodule_prepare "$ROOT" "$submodule_name"
actual_revision="$(git -C "$submodule_name" rev-parse HEAD)"
# whp_git_submodule_prepare has already verified the effective revision
# against the gitlink, recovering shallow history without moving newer HEAD.


cache_root="${RUNNER_TEMP:-$(mktemp -d)}/whp-python-bootstrap"
rm -rf "$cache_root"

bootstrap_log="${cache_root}.bootstrap.log"
# Inspect the actual configure-to-make boundary on a native bootstrap.
# The wrapper does not change Make's arguments or the generated Makefile.
real_make=${MAKE_CMD:-${MAKE:-}}
if [[ -z "$real_make" ]]; then
    real_make="$(command -v gmake || command -v make)"
fi
real_make="$(command -v "$real_make")"
make_probe_dir="$(mktemp -d)"
trap 'rm -rf "$make_probe_dir"' EXIT
cat > "$make_probe_dir/make" <<'EOF'
#!/bin/sh
set -eu
for key in CFLAGS CXXFLAGS CPPFLAGS LDFLAGS CFLAGS_NODIST LDFLAGS_NODIST EXTRA_CFLAGS OPT ARCHFLAGS; do
    eval 'present=${'"$key"'+yes}'
    if [ "${present:-}" = yes ]; then
        printf 'unexpected bootstrap flag environment: %s\n' "$key" >&2
        exit 1
    fi
done
# Recursive Make invocations legitimately inherit the new jobserver.
if [ "${MAKELEVEL:-0}" = 0 ]; then
    for key in MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKEFILES MAKE_COMMAND; do
        eval 'present=${'"$key"'+yes}'
        if [ "${present:-}" = yes ]; then
            printf 'unexpected parent Make environment: %s\n' "$key" >&2
            exit 1
        fi
    done
fi
exec "$WHP_TEST_REAL_MAKE" "$@"
EOF
chmod +x "$make_probe_dir/make"
printf '%s\n' '$(error unexpected inherited MAKEFILES)' > "$make_probe_dir/poison.mk"
python_path="$(
    WHP_TEST_REAL_MAKE="$real_make" MAKE_CMD="$make_probe_dir/make" \
        CFLAGS=-DWHP_WRONG_TARGET CPPFLAGS=-DWHP_WRONG_HEADER \
        CFLAGS_NODIST=-DWHP_WRONG_NODIST EXTRA_CFLAGS=-DWHP_WRONG_EXTRA \
        MAKEFLAGS=-n GNUMAKEFLAGS=-B MFLAGS=-i MAKE=/bin/false \
        MAKEFILES="$make_probe_dir/poison.mk" MAKE_COMMAND=/bin/false \
        WHP_PYTHON_BOOTSTRAP_DIR="$cache_root" JOBS="${JOBS:-2}" \
        /bin/sh scripts/bootstrap-python.sh \
        2> >(tee "$bootstrap_log" >&2)
)"
if grep -F 'not on PATH' "$bootstrap_log" >/dev/null; then
    printf 'error: bundled Python bootstrap emitted a pip script PATH warning\n' >&2
    exit 1
fi
[[ -x "$python_path" ]] || {
    printf 'error: bundled Python bootstrap returned a non-executable: %s\n' \
        "$python_path" >&2
    exit 1
}
"$python_path" -c '
from pathlib import Path
import ensurepip
import pip
import sys
import tomllib
import venv
import zlib
assert sys.version_info >= (3, 11)
assert zlib.decompress(zlib.compress(b"whp-python-runtime")) == b"whp-python-runtime"
assert Path(sys.prefix).resolve() == Path(sys.argv[1]).resolve(), (sys.prefix, sys.argv[1])
' "$cache_root"

"$python_path" -m pip --version >/dev/null

pip_scripts_dir="$("$python_path" -c 'import sysconfig; print(sysconfig.get_path("scripts"))')"
python_mm="$("$python_path" -c 'import sys; print("%d.%d" % sys.version_info[:2])')"
for pip_launcher in pip pip3 "pip$python_mm"; do
    [[ -x "$pip_scripts_dir/$pip_launcher" ]] || {
        printf 'error: bundled Python pip launcher is missing: %s\n' \
            "$pip_scripts_dir/$pip_launcher" >&2
        exit 1
    }
done

[[ ! -e "$cache_root.lock" ]] || {
    printf 'error: bundled Python left its bootstrap lock behind\n' >&2
    exit 1
}

# A second bootstrap must not touch the cached prefix while it is locked.
mkdir "$cache_root.lock"
if WHP_PYTHON_BOOTSTRAP_DIR="$cache_root" /bin/sh scripts/bootstrap-python.sh \
        >"$cache_root.lock.stdout" 2>"$cache_root.lock.stderr"; then
    printf 'error: locked Python prefix was unexpectedly reused\n' >&2
    exit 1
fi
grep -Fq 'bundled Python prefix is locked' "$cache_root.lock.stderr"
rmdir "$cache_root.lock"

marker="$cache_root/.whp-python-runtime"
[[ -f "$marker" ]]
grep -Fxq "PYTHON_GIT_COMMIT=$actual_revision" "$marker"
grep -Eq '^BOOTSTRAP_CC=.+$' "$marker"
grep -Eq '^BOOTSTRAP_CC_VERSION=.+$' "$marker"
grep -Fxq 'PYTHON_BOOTSTRAP_SCHEMA=11' "$marker"
grep -Fxq "PYTHON_DARWIN_ARCH=${WHP_PYTHON_DARWIN_ARCH:-native}" "$marker"
grep -Fxq "PYTHON_ALLOCATOR=${WHP_PYTHON_ALLOCATOR:-default}" "$marker"
# Verify the effective policy, not the raw auto setting.
(
    build_mode=posix
    fail() { printf '%s\n' "$*" >&2; exit 1; }
    . scripts/whp-build/python-optional.sh
    whp_python_optional_policy
    if [[ -n "${WHP_PYTHON_READLINE_PREFIX:-}" ]]; then
        python_readline=readline
    fi
    grep -Fxq "PYTHON_READLINE=$python_readline" "$marker"
    if [[ "$python_readline" == no ]]; then
        "$python_path" -I -c 'import importlib.util; assert importlib.util.find_spec("readline") is None'
    fi
    if [[ "$python_dbm" == no ]]; then
        grep -Fxq 'PYTHON_DBM=no' "$marker"
        "$python_path" -I -c 'import importlib.util; assert all(importlib.util.find_spec(name) is None for name in ("_dbm", "_gdbm"))'
    fi
)
if [[ "${WHP_PYTHON_ALLOCATOR:-default}" == mimalloc ]]; then
    PYTHONMALLOC=malloc "$python_path" -I -c 'import sys; sys._debugmallocstats()' \
        2>"$cache_root.allocator-stats"
    grep -Fq 'Bytes Committed:' "$cache_root.allocator-stats"
fi
if [[ "${WHP_PYTHON_DARWIN_ARCH:-native}" != native ]]; then
    "$python_path" -I -c '
import ctypes
import struct
import sys
with open(sys.executable, "rb") as image:
    magic, cpu, subtype = struct.unpack("<III", image.read(12))
assert magic == 0xfeedfacf and cpu == 0x0100000c
assert subtype & 0xffffff == (2 if sys.argv[1] == "arm64e" else 0)
callback = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int)(lambda n: n + 1)
assert callback(41) == 42
' "$WHP_PYTHON_DARWIN_ARCH"
fi
if [[ "$(uname -s)" == Darwin ]]; then
    grep -Fxq 'PYTHON_TEST_MODULES=0' "$marker"
    "$python_path" -c '
import importlib.util
assert importlib.util.find_spec("test") is None
assert importlib.util.find_spec("_testcapi") is None
'
else
    grep -Fxq 'PYTHON_TEST_MODULES=1' "$marker"
fi
for input in SDKROOT DEVELOPER_DIR MACOSX_DEPLOYMENT_TARGET PKG_CONFIG_PATH \
    PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR LIBFFI_CFLAGS LIBFFI_LIBS ZLIB_CFLAGS ZLIB_LIBS \
    PKG_CONFIG CPATH LIBRARY_PATH LIBSQLITE3_CFLAGS LIBSQLITE3_LIBS \
    BZIP2_CFLAGS BZIP2_LIBS LIBLZMA_CFLAGS LIBLZMA_LIBS LIBZSTD_CFLAGS LIBZSTD_LIBS \
    TCLTK_CFLAGS TCLTK_LIBS LIBREADLINE_CFLAGS LIBREADLINE_LIBS; do
    grep -q "^$input=" "$marker"
done

# A healthy installed cache must not reach GNU Make, even in fork mode.
# Merely comparing the interpreter path cannot distinguish reuse from rebuild.
python_path_reused="$(
    BOOTSTRAP_PYTHON=1 WHP_PYTHON_BOOTSTRAP_CLEAN=0 \
        MAKE_CMD=/bin/false WHP_PYTHON_BOOTSTRAP_DIR="$cache_root" \
        JOBS="${JOBS:-2}" /bin/sh scripts/bootstrap-python.sh \
        2>"$cache_root.reuse.log"
)"
grep -Fq 'Reused bundled WHP Python:' "$cache_root.reuse.log"
[[ "$python_path_reused" == "$python_path" ]] || {
    printf 'error: bundled Python cache path changed: %s != %s\n' \
        "$python_path_reused" "$python_path" >&2
    exit 1
}

# The seed supplied by the caller must win over PATH Git, and a bad explicit
# choice must fail before cache reuse or source reconciliation can proceed.
selected_git="$(command -v git)"
python_path_seed_reused="$(
    WHP_GIT_SEED="$selected_git" WHP_PYTHON_BOOTSTRAP_DIR="$cache_root" \
        JOBS="${JOBS:-2}" /bin/sh scripts/bootstrap-python.sh
)"
[[ "$python_path_seed_reused" == "$python_path" ]] || {
    printf 'error: explicit Git seed changed bundled Python cache reuse\n' >&2
    exit 1
}
if WHP_GIT_SEED=/bin/false WHP_PYTHON_BOOTSTRAP_DIR="$cache_root" \
        /bin/sh scripts/bootstrap-python.sh \
        >"$cache_root.bad-git.stdout" 2>"$cache_root.bad-git.stderr"; then
    printf 'error: bundled Python accepted an invalid explicit Git seed\n' >&2
    exit 1
fi
grep -Fq 'selected Git seed cannot execute' "$cache_root.bad-git.stderr"

printf 'real bundled Python bootstrap test: passed (%s)\n' "$python_path"
