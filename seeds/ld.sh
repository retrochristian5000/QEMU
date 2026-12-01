#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Native linker seed adapter for the WHP QEMU bootstrap graph.
#
# Keep this separate from the QEMU artifact linker (LD): Clang owns final
# host links and target firmware owns its cross-linker. No ABI/flag rewriting.

set -eu

WHP_LD_ADAPTER_MARKER=whp-qemu-ld-seed-adapter

if [ "${1:-}" = --whp-ld-adapter-probe ]; then
    printf '%s\n' "$WHP_LD_ADAPTER_MARKER"
    exit 0
fi

# Resolve the physical adapter path; a PATH symlink must still pair the
# native linker object probe with this checkout's cc.sh, not an unrelated CC.
whp_ld_entry=$0
case "$whp_ld_entry" in
    */*) ;;
    *) whp_ld_entry=$(command -v "$whp_ld_entry" 2>/dev/null || true) ;;
esac
[ -n "$whp_ld_entry" ] || exit 1
whp_ld_depth=0
while [ -L "$whp_ld_entry" ]; do
    whp_ld_depth=$((whp_ld_depth + 1))
    [ "$whp_ld_depth" -le 16 ] || {
        printf '%s\n' 'error: linker adapter symlink loop' >&2
        exit 1
    }
    whp_ld_link=$(readlink "$whp_ld_entry") || exit 1
    case "$whp_ld_link" in
        /*) whp_ld_entry=$whp_ld_link ;;
        *) whp_ld_entry=${whp_ld_entry%/*}/$whp_ld_link ;;
    esac
done
whp_ld_root=$(CDPATH= cd -P -- "${whp_ld_entry%/*}/.." && pwd -P) || exit 1

is_self()
{
    candidate=$1
    marker=$("$candidate" --whp-ld-adapter-probe 2>/dev/null || true)
    [ "$marker" = "$WHP_LD_ADAPTER_MARKER" ]
}

resolve_executable()
{
    value=$1
    [ -n "$value" ] || return 1
    if [ -x "$value" ]; then
        candidate=$value
    else
        case "$value" in
            */*|*[[:space:]]*) return 1 ;;
        esac
        candidate=$(command -v "$value" 2>/dev/null || true)
    fi
    [ -n "$candidate" ] && [ -f "$candidate" ] && [ -x "$candidate" ] || return 1
    # Keep argv[0] (LLD flavor), but make the directory stable across chdir.
    case "$candidate" in
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || return 1 ;;
        *) candidate=$(pwd -P)/$candidate ;;
    esac
    is_self "$candidate" && return 3
    printf '%s\n' "$candidate"
}

# A successful -r probe validates the *native object format*, not which
# linker family or LTO plugin contract was selected. An LLVM binary may run
# different ELF/Mach-O linkers according to argv[0]; do not resolve its leaf
# symlink when determining the driver flavor.
whp_ld_family()
(
    whp_driver=$1
    whp_name=${whp_driver##*/}
    whp_banner=$("$whp_driver" --version 2>&1 || true)
    case "$whp_banner" in
        *'GNU gold'*) printf '%s\n' gnu-gold; exit 0 ;;
        *'GNU ld'*) printf '%s\n' gnu-bfd; exit 0 ;;
        *'LLD '*|*'LLD ('*)
            case "$whp_name" in
                ld64.lld|ld.ld64|ld64) printf '%s\n' llvm-macho ;;
                *) printf '%s\n' llvm-elf ;;
            esac
            exit 0 ;;
    esac
    # Apple's ld64 / ld-prime reports PROJECT:ld[-...] from -v, not the
    # GNU --version form. Avoid labelling it GNU just because its name is ld.
    whp_banner=$("$whp_driver" -v 2>&1 || true)
    case "$whp_banner" in
        *'PROGRAM:ld'*'PROJECT:ld'*|*'PROGRAM:ld-classic'*'PROJECT:ld64'*)
            printf '%s\n' apple-macho ;;
        *) printf '%s\n' unknown ;;
    esac
)

# Older ELF LLD accepts GNU's -plugin option but reports that it ignores
# the plugin. Do not claim to load a requested LTO plugin in that case.
# Future LLD revisions may support a GNU plugin: inspect the *selected*
# executable's help rather than blanket-rejecting LLVM versions.
whp_ld_check_plugin_contract()
(
    whp_linker=$1
    shift
    whp_plugin_requested=no
    for whp_option do
        case "$whp_option" in
            -plugin|--plugin|-plugin=*|--plugin=*) whp_plugin_requested=yes ;;
        esac
    done
    [ "$whp_plugin_requested" = yes ] || exit 0
    whp_kind=$(whp_ld_family "$whp_linker")
    [ "$whp_kind" = llvm-elf ] || exit 0
    whp_help=$("$whp_linker" --help 2>&1 || true)
    case "$whp_help" in
        *'plugin'*'Ignored for compatibility with GNU linkers'*)
            printf 'error: LLVM ELF linker ignores GNU -plugin option: %s\n' \
                "$whp_linker" >&2
            printf '%s\n' '  Use a validated GNU plugin-aware linker, LLVM-native LTO, or a linker that confirms plugin support.' >&2
            exit 2 ;;
    esac
)

# Exercise a cross-object relocation and consume the resulting object
# through the admitted native compiler. This is not a direct final-link,
# ASan, LTO, or ARM64e ABI test of the selected linker.
linker_links_native_object()
(
    candidate=$1
    compiler_seed=$whp_ld_root/seeds/cc.sh
    [ -f "$compiler_seed" ] || exit 1
    tmp_dir=$(umask 077; mktemp -d "${TMPDIR:-/tmp}/whp-ld-seed.XXXXXX") || exit 1
    trap 'rm -rf -- "$tmp_dir"' 0
    trap 'exit 1' HUP INT TERM
    printf '%s\n' 'int whp_ld_seed_value(void) { return 7; }' > "$tmp_dir/value.c" || exit 1
    printf '%s\n' 'int whp_ld_seed_value(void); int whp_ld_seed_probe(void) { return whp_ld_seed_value(); }' > "$tmp_dir/probe.c" || exit 1
    printf '%s\n' 'int whp_ld_seed_probe(void); int main(void) { return whp_ld_seed_probe() != 7; }' > "$tmp_dir/main.c" || exit 1
    /bin/sh "$compiler_seed" -c "$tmp_dir/value.c" -o "$tmp_dir/value.o" >/dev/null 2>&1 || exit 1
    /bin/sh "$compiler_seed" -c "$tmp_dir/probe.c" -o "$tmp_dir/probe.o" >/dev/null 2>&1 || exit 1
    "$candidate" -r -o "$tmp_dir/reloc.o" "$tmp_dir/probe.o" "$tmp_dir/value.o" >/dev/null 2>&1 || exit 1
    [ -s "$tmp_dir/reloc.o" ] || exit 1
    /bin/sh "$compiler_seed" "$tmp_dir/main.c" "$tmp_dir/reloc.o" -o "$tmp_dir/probe" >/dev/null 2>&1 || exit 1
    "$tmp_dir/probe" >/dev/null 2>&1
)

try_candidate()
{
    value=$1
    candidate=$(resolve_executable "$value") || return $?
    linker_links_native_object "$candidate" || return 1
    printf '%s\n' "$candidate"
}

select_seed()
{
    if [ -n "${WHP_LD_SEED:-}" ] && [ -n "${LD_FOR_BUILD:-}" ] &&
       [ "$WHP_LD_SEED" != "$LD_FOR_BUILD" ]; then
        printf 'warning: WHP_LD_SEED overrides conflicting LD_FOR_BUILD: %s != %s\n' \
            "$WHP_LD_SEED" "$LD_FOR_BUILD" >&2
    fi
    # Empty explicit values mean 'unspecified'. Nonempty invalid overrides
    # fail closed rather than silently choosing another ABI/linker.
    for setting in WHP_LD_SEED LD_FOR_BUILD; do
        case "$setting" in
            WHP_LD_SEED) value=${WHP_LD_SEED:-} ;;
            LD_FOR_BUILD) value=${LD_FOR_BUILD:-} ;;
        esac
        [ -n "$value" ] || continue
        if seed=$(try_candidate "$value"); then
            printf '%s\n' "$seed"
            return 0
        fi
        printf 'error: %s is not a usable native relocatable linker: %s\n' \
            "$setting" "$value" >&2
        return 1
    done

    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        # Never auto-select ld64.lld here: QEMU's ASan/arm64e policy is
        # checked separately before artifact linker promotion.
        # xcrun --sdk macosx --find ld selects the Apple developer linker.
        # Its /usr/bin/ld shim is valid, but a failed Xcode/CLT lookup must
        # never silently fall back to a different linker from PATH.
        . "$whp_ld_root/scripts/whp-build/macos-developer-tools.sh"
        value=$(whp_apple_find_tool ld system) || return 1
        if seed=$(try_candidate "$value"); then
            printf '%s\n' "$seed"
            return 0
        fi
        printf 'error: selected Apple linker cannot link native objects: %s\n' "$value" >&2
        return 1
    else
        candidates='/usr/bin/ld ld ld.lld'
    fi
    for value in $candidates; do
        if seed=$(try_candidate "$value"); then
            printf '%s\n' "$seed"
            return 0
        fi
    done
    printf '%s\n' 'error: no native linker passed the WHP QEMU linker seed probe' >&2
    return 1
}

case "${1:-}" in
    --print-ld|--print-seed)
        select_seed
        ;;
    --check)
        seed=$(select_seed)
        printf 'WHP native linker seed: %s (family: %s)\n' \
            "$seed" "$(whp_ld_family "$seed")"
        ;;
    *)
        # Direct adapter calls have no prior admission guarantee. Normal
        # bootstrap builds use the validated executable returned by --print-ld.
        seed=$(select_seed) || exit 1
        whp_ld_check_plugin_contract "$seed" "$@" || exit $?
        exec "$seed" "$@"
        ;;
esac
