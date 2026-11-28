#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Select only a native LLVM host allocator; never modify guest runtime flags.

whp_select_llvm_host_allocator()
{
    llvm_host_allocator="${NATIVE_LLVM_HOST_ALLOCATOR-system}"
    llvm_jemalloc_library=
    llvm_jemalloc_sha256=
    llvm_allocator_suffix=
    case "$llvm_host_allocator" in
        system) return 0 ;;
        jemalloc) ;;
        *)
            printf 'error: NATIVE_LLVM_HOST_ALLOCATOR must be system or jemalloc\n' >&2
            return 1
            ;;
    esac
    if [[ "$1" != macos ]]; then
        printf 'error: native LLVM jemalloc profile currently requires macOS\n' >&2
        return 1
    fi
    local identity
    identity="$("${PYTHON:-python3}" - "${NATIVE_LLVM_JEMALLOC_LIBRARY:-}" <<'PY'
import hashlib
from pathlib import Path
import sys

try:
    path = Path(sys.argv[1])
    if not path.is_absolute() or path.suffix != ".dylib":
        raise ValueError("expected an absolute dylib path")
    path = path.resolve(strict=True)
    if not path.is_file() or any(c in str(path) for c in ",;\n\r"):
        raise ValueError("expected a regular dylib without linker separators")
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    print(path)
    print(digest.hexdigest())
except (OSError, ValueError) as exc:
    sys.exit(f"error: NATIVE_LLVM_JEMALLOC_LIBRARY: {exc}")
PY
)" || return 1
    llvm_jemalloc_library="${identity%$'\n'*}"
    llvm_jemalloc_sha256="${identity##*$'\n'}"
    llvm_allocator_suffix=-jemalloc
    printf 'WHP native LLVM allocator: jemalloc (%s)\n' "$llvm_jemalloc_library" >&2
}
