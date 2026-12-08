#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Print an absolute prefix for a complete GNU ELF32/i386 suite.
set -euo pipefail
export LC_ALL=C

probe()
{
    local prefix="$1" tool macros version symbols
    for tool in gcc cpp as ld objcopy objdump strip nm; do
        [[ -x "$prefix$tool" ]] || return 1
        version="$("$prefix$tool" --version 2>/dev/null)" || return 1
        case "$tool" in
            gcc|cpp) [[ "$version" != *clang* && "$version" != *Clang* ]] || return 1 ;;
            *) [[ "$version" == GNU* ]] || return 1 ;;
        esac
    done
    macros="$(printf '' | "${prefix}gcc" -m32 -dM -E -x c - 2>/dev/null)" || return 1
    [[ "$macros" == *'#define __GNUC__ '* &&
       "$macros" == *'#define __i386__ '* &&
       "$macros" != *'#define __clang__ '* ]] || return 1
    printf 'int whp_seabios_probe(void) { return 0; }\n' |
        "${prefix}gcc" -m16 -march=i386 -ffreestanding -fno-pie \
            -fno-stack-protector -x c -c -o "$scratch/probe.o" - 2>/dev/null || return 1
    "${prefix}ld" -m elf_i386 -r "$scratch/probe.o" -o "$scratch/link.o" 2>/dev/null || return 1
    version="$("${prefix}objdump" -f "$scratch/link.o" 2>/dev/null)" || return 1
    [[ "$version" == *elf32-i386* ]] || return 1
    # Require GNU nm to read the actual linked i386 object, not host Mach-O.
    symbols="$("${prefix}nm" -P -g --defined-only "$scratch/link.o" 2>/dev/null)" || return 1
    grep -Eq '^whp_seabios_probe[[:space:]]+T[[:space:]]+[0-9a-fA-F]+([[:space:]]|$)' <<< "$symbols"
}

scratch="$(mktemp -d "${TMPDIR:-/tmp}/whp-seabios-gnu.XXXXXX")"
trap 'rm -rf -- "$scratch"' EXIT
if (($#)); then
    probe "$1" && printf '%s\n' "$1"
    exit
fi

# Bare-metal suites first; a GNU Linux cross or native suite is also usable
# because the probe requires freestanding i386 ELF, not the host ABI.
IFS=: read -r -a dirs <<< "$PATH"
for name in i386-none-elf- i486-none-elf- i586-none-elf- i686-none-elf- i386-elf- i486-elf- i586-elf- i686-elf- i386-linux-gnu- i486-linux-gnu- i586-linux-gnu- i686-linux-gnu- x86_64-linux-gnu- ''; do
    for dir in "${dirs[@]}"; do
        dir="$(cd -- "${dir:-.}" 2>/dev/null && pwd -P)" || continue
        prefix="$dir/$name"
        if probe "$prefix"; then
            printf '%s\n' "$prefix"
            exit 0
        fi
    done
done
printf '%s\n' 'error: no complete GNU GCC/binutils suite can generate ELF32/i386; install an x86 ELF cross toolchain or set SEABIOS_CROSS_COMPILE.' >&2
exit 1
