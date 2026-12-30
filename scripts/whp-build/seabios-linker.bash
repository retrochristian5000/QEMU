#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Resolve a requested SeaBIOS ELF linker, preserving its invocation name.
set -euo pipefail

provider="${1:?missing linker provider}"
prefix="${2:-}"
override="${3:-}"
case "$provider" in
    lld|gnu) ;;
    *) printf 'error: unsupported SeaBIOS linker provider: %s\n' "$provider" >&2; exit 2 ;;
esac

candidates=()
if [[ -n "$override" ]]; then
    candidates+=("$override")
elif [[ "$provider" == lld ]]; then
    if [[ -n "$prefix" ]]; then
        candidates+=("$(dirname "$prefix")/../llvm/bin/ld.lld")
    fi
    candidates+=(ld.lld)
else
    candidates+=("${prefix}ld" i386-elf-ld i686-elf-ld x86_64-elf-ld gld ld.bfd ld)
fi

for candidate in "${candidates[@]}"; do
    selected="$(command -v "$candidate" 2>/dev/null)" || continue
    [[ -x "$selected" && -f "$selected" ]] || continue
    # Make and SeaBIOS's shell probes invoke LD as a simple command.
    [[ "$selected" != *[[:space:]]* ]] || continue
    version="$("$selected" --version 2>/dev/null)" || continue
    # Distribution builds prefix their vendor ("Ubuntu LLD 18.1.3",
    # "Homebrew LLD ..."); the link probe below decides ELF support.
    case "$provider:$version" in
        lld:LLD\ *|lld:*\ LLD\ *) ;;
        gnu:GNU\ ld*) ;;
        *) continue ;;
    esac
    # Produce a minimal relocatable ELF32 i386 header; use a real link
    # rather than trusting --version (Apple ld is not an ELF linker).
    scratch="$(mktemp -d)"
    trap 'rm -rf -- "$scratch"' EXIT
    if python3 - "$scratch/in.o" <<'PY'
import struct
import sys
ident = b'\x7fELF\x01\x01\x01' + bytes(9)
header = struct.pack('<16sHHIIIIIHHHHHH', ident, 1, 3, 1, 0, 0, 52,
                     0, 52, 0, 0, 40, 2, 1)
names = b'\0.shstrtab\0'
section = struct.pack('<10I', 1, 3, 0, 0, 132, len(names), 0, 0, 1, 0)
with open(sys.argv[1], 'wb') as out:
    out.write(header + bytes(40) + section + names)
PY
    then
        if "$selected" -m elf_i386 -r "$scratch/in.o" -o "$scratch/out.o" >/dev/null 2>&1 &&
           python3 - "$scratch/out.o" <<'PY'
import pathlib
import sys
data = pathlib.Path(sys.argv[1]).read_bytes()
sys.exit(0 if data[:6] == b'\x7fELF\x01\x01' and
         data[16:20] == b'\x01\x00\x03\x00' else 1)
PY
        then
            rm -rf -- "$scratch"
            trap - EXIT
            # Keep the basename: LLD uses argv[0] to select its driver.
            printf '%s/%s\n' "$(cd "$(dirname "$selected")" && pwd -P)" "$(basename "$selected")"
            exit 0
        fi
    fi
    rm -rf -- "$scratch"
    trap - EXIT
done
printf 'error: no executable %s linker supporting ELF i386; set SEABIOS_LINKER_PATH or select toolchain.\n' "$provider" >&2
exit 1
