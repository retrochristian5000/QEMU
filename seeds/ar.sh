#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native archive seed for QEMU host-tool bootstraps.
# Do not replace the host archiver with a target or unbuilt LLVM archiver.
set -eu

# Optional diagnostics do not alter --print-seed stdout or force a probe on
# every forwarded archive command. A direct call is not an admission check.
archive_verbose=${WHP_ARCHIVE_VERBOSE:-0}
case "$archive_verbose" in
    0|1) ;;
    *) printf 'error: WHP_ARCHIVE_VERBOSE must be 0 or 1: %s\n' "$archive_verbose" >&2; exit 2 ;;
esac

whp_ar_report()
{
    [ "$archive_verbose" = 1 ] || return 0
    printf 'WHP ar selection: provider=%s; executable=%s; native-probe=%s\n' \
        "$2" "$1" "${probe:-yes}" >&2
}

whp_ar_invoke()
{
    [ "$archive_verbose" = 1 ] || return 0
    operation=${1:-<none>}
    archive=${2:-<none>}
    printf 'WHP ar invocation: executable=%s; operation=%s; archive=%s; argument-count=%s; admission=not-repeated\n' \
        "$selected" "$operation" "$archive" "$#" >&2
}

whp_ar_probe_failure()
{
    printf 'error: WHP ar native probe failed: stage=%s; executable=%s\n' "$2" "$1" >&2
}

# Probe commands must not leak stdout into --print-seed. Retain the final
# command stderr on failure instead of suppressing compiler/SDK diagnostics.
whp_ar_probe_step()
{
    whp_stage=$1
    shift
    if "$@" >/dev/null 2>"$tmp/probe-step.err"; then
        return 0
    else
        whp_status=$?
    fi
    whp_ar_probe_failure "$archiver" "$whp_stage"
    printf '  exit-status=%s; command=%s\n' "$whp_status" "$1" >&2
    if [ -s "$tmp/probe-step.err" ]; then
        printf '%s\n' '  tool stderr (last 20 lines):' >&2
        tail -n 20 "$tmp/probe-step.err" >&2
    fi
    return 1
}

marker=whp-qemu-ar-seed-adapter
case "${1:-}" in
    --whp-ar-adapter-probe|--whp-ranlib-adapter-probe)
        printf '%s\n' "$marker"
        exit 0 ;;
esac

entry=$0
case "$entry" in */*) ;; *) entry=$(command -v "$entry") || exit 1 ;; esac
depth=0
while [ -L "$entry" ]; do
    depth=$((depth + 1))
    [ "$depth" -le 16 ] || { printf '%s\n' 'error: ar seed symlink loop' >&2; exit 1; }
    link=$(readlink "$entry") || exit 1
    case "$link" in
        /*) entry=$link ;;
        *) entry=${entry%/*}/$link ;;
    esac
done
root=$(CDPATH= cd -P -- "${entry%/*}/.." && pwd -P) || exit 1
. "$root/scripts/whp-build/archive-format.sh"

resolve()
(
    value=$1
    [ -n "$value" ] || exit 1
    case "$value" in
        */*) candidate=$value ;;
        *[[:space:]]*) exit 1 ;;
        *) candidate=$(command -v "$value" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    case "$candidate" in
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    identity=$("$candidate" --whp-ar-adapter-probe 2>/dev/null || true)
    case "$identity" in whp-qemu-*-seed-adapter) exit 1 ;; esac
    printf '%s\n' "$candidate"
)

# Darwin may print an exact symbol-table member in the table listing.
whp_ar_members_valid()
{
    whp_archive_listing_valid "$1" probe.o "$(uname -s 2>/dev/null || true)"
}

archive_probe()
(
    archiver=$1
    # Invoke the adapter rather than its printed compiler path. On macOS
    # cc.sh supplies the validated -isysroot/SDKROOT during real compilation;
    # a bare compiler invocation would probe a different environment.
    compiler_seed="$root/seeds/cc.sh"
    tmp=$(umask 077; mktemp -d "${TMPDIR:-/tmp}/whp-ar-seed.XXXXXX") || exit 1
    trap 'rm -rf -- "$tmp"' 0
    printf '%s\n' 'int whp_ar_probe(void) { return 7; }' > "$tmp/probe.c"
    whp_ar_probe_step compile-first-member /bin/sh "$compiler_seed" \
        -c "$tmp/probe.c" -o "$tmp/probe.o" || exit 1
    # 'rc' deliberately does not require ranlib, which depends on this seed.
    whp_ar_probe_step create-archive "$archiver" rc "$tmp/libprobe.a" "$tmp/probe.o" || exit 1
    [ -s "$tmp/libprobe.a" ] || {
        whp_ar_probe_failure "$archiver" empty-archive; exit 1;
    }
    listing=$("$archiver" t "$tmp/libprobe.a") || {
        whp_ar_probe_failure "$archiver" list-archive; exit 1;
    }
    whp_ar_members_valid "$listing" || {
        whp_ar_probe_failure "$archiver" member-list-mismatch
        printf '  expected=probe.o; actual-members=%s\n' "$listing" >&2
        exit 1
    }
    mkdir "$tmp/extracted" || exit 1
    (cd "$tmp/extracted" && "$archiver" x "$tmp/libprobe.a" probe.o) >/dev/null 2>&1 || {
        whp_ar_probe_failure "$archiver" extract-member; exit 1;
    }
    [ -s "$tmp/extracted/probe.o" ] || {
        whp_ar_probe_failure "$archiver" extracted-member-empty; exit 1;
    }
    whp_archive_member_matches "$tmp/probe.o" "$tmp/extracted/probe.o" "$(uname -s)" || {
        whp_ar_probe_failure "$archiver" extracted-member-mismatch; exit 1;
    }
    # Verify the streamed member against the original compiler output.
    "$archiver" p "$tmp/libprobe.a" probe.o > "$tmp/from-archive.o" || {
        whp_ar_probe_failure "$archiver" stream-member; exit 1;
    }
    whp_archive_member_matches "$tmp/probe.o" "$tmp/from-archive.o" "$(uname -s)" || {
        whp_ar_probe_failure "$archiver" streamed-member-mismatch; exit 1;
    }
    # A simple create/extract check is not enough for incremental QEMU builds:
    # the archiver must replace an existing member and refresh its index.
    # Keep the initial 'rc' probe unindexed for the separate ranlib seed.
    printf '%s\n' 'int whp_ar_probe(void) { return 11; }' > "$tmp/probe.c"
    whp_ar_probe_step compile-replacement-member /bin/sh "$compiler_seed" \
        -c "$tmp/probe.c" -o "$tmp/probe.o" || exit 1
    whp_ar_probe_step replace-and-index "$archiver" rcs \
        "$tmp/libprobe.a" "$tmp/probe.o" || exit 1
    listing=$("$archiver" t "$tmp/libprobe.a") || {
        whp_ar_probe_failure "$archiver" list-replaced-archive; exit 1;
    }
    whp_ar_members_valid "$listing" || {
        whp_ar_probe_failure "$archiver" replaced-member-list-mismatch
        printf '  expected=probe.o; actual-members=%s\n' "$listing" >&2
        exit 1
    }
    "$archiver" p "$tmp/libprobe.a" probe.o > "$tmp/replaced.o" || {
        whp_ar_probe_failure "$archiver" read-replaced-member; exit 1;
    }
    whp_archive_member_matches "$tmp/probe.o" "$tmp/replaced.o" "$(uname -s)" || {
        whp_ar_probe_failure "$archiver" stale-replaced-member
        exit 1
    }
    # Link without ranlib: the 's' operation above must have made the
    # replacement's native symbol discoverable to the actual host linker.
    printf '%s\n' \
        'int whp_ar_probe(void); int main(void) { return whp_ar_probe() != 11; }' \
        > "$tmp/main.c"
    whp_ar_probe_step link-native-executable /bin/sh "$compiler_seed" \
        "$tmp/main.c" "$tmp/libprobe.a" -o "$tmp/probe" || exit 1
    whp_ar_probe_step run-linked-executable "$tmp/probe" || exit 1
)

select_seed()
{
    # Both are native build-machine selectors. Preserve the established WHP
    # override, but disclose disagreement rather than silently hiding it.
    if [ -n "${WHP_AR_SEED:-}" ] && [ -n "${AR_FOR_BUILD:-}" ] &&
       [ "$WHP_AR_SEED" != "$AR_FOR_BUILD" ]; then
        printf 'warning: WHP_AR_SEED overrides conflicting AR_FOR_BUILD: %s != %s\n' \
            "$WHP_AR_SEED" "$AR_FOR_BUILD" >&2
    fi
    for setting in WHP_AR_SEED AR_FOR_BUILD; do
        case "$setting" in
            WHP_AR_SEED) value=${WHP_AR_SEED:-} ;;
            AR_FOR_BUILD) value=${AR_FOR_BUILD:-} ;;
        esac
        [ -n "$value" ] || continue
        candidate=$(resolve "$value") || {
            printf 'error: invalid %s for native ar: %s\n' "$setting" "$value" >&2
            return 1
        }
        if [ "${probe:-yes}" = yes ]; then
            archive_probe "$candidate" || {
                printf 'error: %s fails native archive probe: %s\n' "$setting" "$candidate" >&2
                return 1
            }
        fi
        whp_ar_report "$candidate" "$setting"
        printf '%s\n' "$candidate"
        return 0
    done

    if [ "$(uname -s)" = Darwin ]; then
        . "$root/scripts/whp-build/macos-developer-tools.sh"
        apple_candidate=
        if value=$(whp_apple_find_tool ar system) &&
           apple_candidate=$(resolve "$value") &&
           { [ "${probe:-yes}" != yes ] || archive_probe "$apple_candidate"; }; then
            whp_ar_report "$apple_candidate" Apple-xcrun
            printf '%s\n' "$apple_candidate"
            return 0
        fi
        # An archive tool may be broken independently of the SDK or
        # compiler. Never switch developer installations or bypass SDK
        # validation, but permit another installed native-capable tool.
        whp_apple_select_sdk >/dev/null || return 1
        printf '%s\n' 'warning: Apple ar unavailable or failed admission; checking installed alternatives' >&2
        candidates=$(whp_archive_installed_candidates ar llvm-ar gar | awk '!seen[$0]++')
        while IFS= read -r value; do
            candidate=$(resolve "$value") || continue
            [ "$candidate" != "$apple_candidate" ] || continue
            whp_apple_require_macos_platform "$candidate" || continue
            case "$candidate" in
                */Contents/Developer/*|/Library/Developer/CommandLineTools/*)
                    whp_apple_require_under_root "${candidate%/*}" "archive tool" || continue ;;
            esac
            if [ "${probe:-yes}" = yes ]; then archive_probe "$candidate" || continue; fi
            whp_ar_report "$candidate" Apple-native-fallback
            printf '%s\n' "$candidate"
            return 0
        done <<EOF_CANDIDATES
$candidates
EOF_CANDIDATES
        printf '%s\n' 'error: no installed native ar passed the archive probe' >&2
        return 1
    fi
    for value in ar /usr/bin/ar; do
        candidate=$(resolve "$value") || continue
        if [ "${probe:-yes}" = yes ]; then archive_probe "$candidate" || continue; fi
        whp_ar_report "$candidate" "host:$value"
        printf '%s\n' "$candidate"
        return 0
    done
    printf '%s\n' 'error: no native ar passed the archive probe' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-ar) probe=yes; select_seed ;;
    --check)
        probe=yes
        selected=$(select_seed) || exit 1
        printf 'WHP native ar seed: %s\n' "$selected"
        if [ "$archive_verbose" = 1 ]; then
            compiler=$(/bin/sh "$root/seeds/cc.sh" --print-seed) || exit 1
            printf 'WHP ar validation: compiler=%s; host=%s/%s; compile, archive, replace, index, link and execute passed\n' \
                "$compiler" "$(uname -s)" "$(uname -m)"
        fi
        ;;
    *)
        probe=no
        [ -n "${WHP_AR_SEED:-}${AR_FOR_BUILD:-}" ] || probe=yes
        selected=$(select_seed) || exit 1
        whp_ar_invoke "$@"
        exec "$selected" "$@"
        ;;
esac
