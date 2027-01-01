#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Archive checks used before a native compiler toolchain is built. Keep the
# root probes independent of Python and of a particular ar implementation.

whp_archive_listing_valid()
{
    [ "$1" = "$2" ] && return 0
    [ "$3" = Darwin ] || return 1
    # Apple's mach-o/ranlib.h defines both orders and both offset widths.
    # Accept at most one exact table-of-contents member ahead of the object.
    for whp_index_name in '__.SYMDEF' '__.SYMDEF SORTED' '__.SYMDEF_64' '__.SYMDEF_64 SORTED'; do
        [ "$1" = "$(printf '%s\n%s' "$whp_index_name" "$2")" ] && return 0
    done
    return 1
}

whp_archive_member_matches()
(
    cmp -s "$1" "$2" && exit 0
    [ "$3" = Darwin ] || exit 1
    # Darwin ar can retain alignment LF bytes in the returned archive
    # member. No other byte changes (including at the ABI header) are safe.
    size=$(wc -c < "$1" | tr -d '[:space:]') || exit 1
    pad=$(( (8 - size % 8) % 8 ))
    [ "$pad" -gt 0 ] || exit 1
    { cat "$1"; while [ "$pad" -gt 0 ]; do printf '\n'; pad=$((pad - 1)); done; } |
        cmp -s - "$2"
)

# Print the first symbol-table payload's offset and byte count, if any.
# GNU/SysV uses / or /SYM64/; Darwin/BSD uses a short or #1/ extended name.
# Return 1 for a regular archive without an index, 2 for malformed headers.
whp_archive_first_index()
(
    input=$1
    [ "$(dd if="$input" bs=1 count=8 2>/dev/null)" = '!<arch>' ] || exit 2
    total=$(wc -c < "$input" | tr -d '[:space:]') || exit 2
    [ "$total" -ge 68 ] || exit 2
    [ "$(dd if="$input" bs=1 skip=66 count=2 2>/dev/null)" = '`' ] || exit 2
    name=$(dd if="$input" bs=1 skip=8 count=16 2>/dev/null | sed 's/ *$//')
    size=$(dd if="$input" bs=1 skip=56 count=10 2>/dev/null | sed 's/^ *//;s/ *$//')
    case "$size" in ''|*[!0-9]*) exit 2 ;; esac
    size=$(printf '%s\n' "$size" | sed 's/^0*//')
    size=${size:-0}
    [ "$size" -le "$((total - 68))" ] || exit 2
    offset=68
    case "$name" in
        '#1/'*)
            namelen=${name#\#1/}
            case "$namelen" in ''|*[!0-9]*) exit 2 ;; esac
            namelen=$(printf '%s\n' "$namelen" | sed 's/^0*//')
            namelen=${namelen:-0}
            [ "$namelen" -le "$size" ] || exit 2
            [ "$namelen" -le 64 ] || exit 1
            name=$(dd if="$input" bs=1 skip=68 count="$namelen" 2>/dev/null | tr -d '\000')
            offset=$((offset + namelen))
            size=$((size - namelen))
            ;;
    esac
    case "$name" in
        /|/SYM64/|__.SYMDEF|'__.SYMDEF SORTED'|__.SYMDEF_64|'__.SYMDEF_64 SORTED') ;;
        *) exit 1 ;;
    esac
    [ "$size" -gt 0 ] || exit 2
    printf '%s %s\n' "$offset" "$size"
)

whp_archive_index_has_symbol()
(
    bounds=$(whp_archive_first_index "$1") || exit 1
    offset=${bounds% *}
    count=${bounds#* }
    # Restrict the symbol check to the actual index, not the object's
    # symbol table. The native link and run verify index usability.
    dd if="$1" bs=1 skip="$offset" count="$count" 2>/dev/null |
        LC_ALL=C grep -a -F -q -- "$2"
)

# The Apple developer tool is tried first by the caller. For automatic
# recovery search actual installed executables, not just the first PATH hit.
whp_archive_installed_candidates()
(
    for name do
        set -f
        saved_ifs=$IFS
        IFS=:
        for directory in $PATH; do
            IFS=$saved_ifs
            candidate="${directory:-.}/$name"
            [ ! -f "$candidate" ] || [ ! -x "$candidate" ] || printf '%s\n' "$candidate"
        done
        IFS=$saved_ifs
    done
)
