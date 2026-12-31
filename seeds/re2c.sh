#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native re2c, using Ninja's minimum numeric version contract.
set -eu
whp_seed_role=re2c
whp_seed_optional=1
whp_seed_probe_flag=--whp-re2c-adapter-probe
if [ "${1:-}" = "$whp_seed_probe_flag" ]; then
    printf '%s\n' whp-qemu-re2c-seed-adapter
    exit 0
fi

# Locate the shared contract relative to this adapter, even through aliases.
entry=$0
case "$entry" in */*) ;; *) entry=$(command -v "$entry") || exit 1 ;; esac
depth=0
while [ -L "$entry" ]; do
    depth=$((depth + 1))
    [ "$depth" -le 16 ] || exit 1
    link=$(readlink "$entry") || exit 1
    case "$link" in /*) entry=$link ;; *) entry=${entry%/*}/$link ;; esac
done
seed_dir=$(CDPATH= cd -P -- "${entry%/*}" && pwd -P) || exit 1
. "$seed_dir/../scripts/whp-build/seed-selection.sh"

whp_seed_validate()
(
    version=$(LC_ALL=C "$1" -V 2>/dev/null) || exit "$?"
    case "$version" in ''|*[!0-9]*) exit 1 ;; esac
    [ "$version" -ge 1503 ] 2>/dev/null || exit 1
    # Ninja regenerates a lexer, not just a version string. Exercise its
    # actual -b/-i/-o command contract in private temporary storage.
    probe=$(mktemp -d "${TMPDIR:-/tmp}/whp-re2c.XXXXXXXX") || exit 1
    trap 'rm -rf "$probe"' 0
    trap 'exit 130' 2
    trap 'exit 143' 15
    printf '%s\n' '/*!re2c' '"x" { return 1; }' '* { return 0; }' '*/' > "$probe/input.re"
    LC_ALL=C "$1" -b -i -o "$probe/output.c" "$probe/input.re" 2>/dev/null || exit "$?"
    [ -s "$probe/output.c" ] && grep -q YYCURSOR "$probe/output.c" || exit 1
    if grep -q '/\*!re2c' "$probe/output.c"; then exit 1; fi
)

whp_seed_select()
{
    override= requested=
    if [ -n "${WHP_RE2C_SEED:-}" ]; then
        override=WHP_RE2C_SEED
        requested=$WHP_RE2C_SEED
    elif [ "${RE2C+x}" = x ]; then
        override=RE2C
        requested=$RE2C
    fi
    # Retain the existing Homebrew re2c preference on macOS.
    whp_seed_brew_first=1
    whp_seed_select_standard "$1" "$override" "$requested" re2c re2c
}
whp_seed_dispatch "$@"
