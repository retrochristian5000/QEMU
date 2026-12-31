# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced POSIX host-seed contract. The adapter owns its role-specific
# capability check; common discovery never installs or builds a provider.

# Only a single executable path/name is accepted. Preserve argv[0] (LLVM
# multicall and other aliases can be significant), resolve its directory.
whp_seed_try()
(
    whp_seed_value=$1
    case "$whp_seed_value" in
        */*) whp_seed_candidate=$whp_seed_value ;;
        ''|*[[:space:]]*) exit 1 ;;
        *) whp_seed_candidate=$(command -v "$whp_seed_value" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$whp_seed_candidate" ] && [ -x "$whp_seed_candidate" ] || exit 1
    case "$whp_seed_candidate" in
        *'
'*|*"$(printf '\r')"*) exit 1 ;;
        /*) ;;
        */*) whp_seed_candidate=$(CDPATH= cd -P -- "${whp_seed_candidate%/*}" && pwd -P)/${whp_seed_candidate##*/} || exit 1 ;;
        *) whp_seed_candidate=$(pwd -P)/$whp_seed_candidate ;;
    esac
    if whp_seed_identity=$("$whp_seed_candidate" "$whp_seed_probe_flag" 2>/dev/null); then
        case "$whp_seed_identity" in
            whp-qemu-*-seed-adapter) exit 1 ;;
        esac
    else
        whp_seed_status=$?
        [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
    fi
    if whp_seed_validate "$whp_seed_candidate" >/dev/null; then
        printf '%s\n' "$whp_seed_candidate"
    else
        whp_seed_status=$?
        [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        exit 1
    fi
)

# Walk PATH entries, not merely command -v's first hit. A cancellation is
# not an incompatible provider and must never cause a silent fallback.
whp_seed_search_path()
(
    whp_seed_name=$1
    whp_seed_remaining=${PATH-}
    while :; do
        case "$whp_seed_remaining" in
            *:*) whp_seed_dir=${whp_seed_remaining%%:*}; whp_seed_remaining=${whp_seed_remaining#*:}; whp_seed_more=1 ;;
            *) whp_seed_dir=$whp_seed_remaining; whp_seed_more=0 ;;
        esac
        [ -n "$whp_seed_dir" ] || whp_seed_dir=.
        if whp_seed_try "$whp_seed_dir/$whp_seed_name"; then
            exit 0
        else
            whp_seed_status=$?
            [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        fi
        [ "$whp_seed_more" -eq 1 ] || break
    done
    exit 1
)

whp_seed_brew()
(
    [ -n "$1" ] || exit 1
    [ "$(uname -s 2>/dev/null || true)" = Darwin ] || exit 1
    case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in macports|system) exit 1 ;; esac
    whp_seed_shell=${WHP_BUILD_BASH:-${CONFIG_SHELL:-/bin/sh}}
    if whp_seed_installed=$("$whp_seed_shell" "$seed_dir/brew.sh" --formula-bin "$1" "$2" 2>/dev/null); then
        whp_seed_try "$whp_seed_installed"
    else
        whp_seed_status=$?
        [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        exit 1
    fi
)

# mode, explicit env name (or empty), explicit value, brew formula (or
# empty), followed by ordered executable names. An explicit empty value
# is disablement only when the adapter intentionally supplies its name.
whp_seed_select_standard()
(
    whp_seed_mode=$1; whp_seed_override=$2; whp_seed_requested=$3; whp_seed_formula=$4
    shift 4
    if [ -n "$whp_seed_override" ]; then
        if [ -z "$whp_seed_requested" ]; then
            [ "$whp_seed_mode" = optional ] && exit 0
            printf 'error: %s explicitly disables %s\n' "$whp_seed_override" "$whp_seed_role" >&2
            exit 1
        fi
        if whp_seed_try "$whp_seed_requested"; then
            exit 0
        else
            whp_seed_status=$?
            [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        fi
        printf 'error: %s does not select usable %s: %s\n' "$whp_seed_override" "$whp_seed_role" "$whp_seed_requested" >&2
        exit 1
    fi
    # Preserve explicitly documented provider precedence when migrating
    # an existing seed. New adapters default to PATH then installed keg.
    if [ "${whp_seed_brew_first:-0}" = 1 ]; then
        if whp_seed_brew "$whp_seed_formula" "$1"; then exit 0; else
            whp_seed_status=$?
            [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        fi
    fi
    whp_seed_primary=$1
    for whp_seed_name do
        if whp_seed_search_path "$whp_seed_name"; then exit 0; else
            whp_seed_status=$?
            [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        fi
    done
    if [ "${whp_seed_brew_first:-0}" != 1 ]; then
        if whp_seed_brew "$whp_seed_formula" "$whp_seed_primary"; then exit 0; else
            whp_seed_status=$?
            [ "$whp_seed_status" -lt 129 ] || exit "$whp_seed_status"
        fi
    fi
    [ "$whp_seed_mode" = optional ] && exit 0
    printf 'error: no usable %s found for the WHP seed\n' "$whp_seed_role" >&2
    exit 1
)

whp_seed_dispatch()
{
    case "${1:-}" in
        --print-optional)
            if [ "${whp_seed_optional:-0}" != 1 ]; then
                printf 'error: %s is a required seed\n' "$whp_seed_role" >&2
                return 2
            fi
            whp_seed_select optional ;;
        --print-seed|"--print-$whp_seed_role") whp_seed_select required ;;
        --check)
            whp_seed_selected=$(whp_seed_select required) || return "$?"
            printf 'WHP %s seed: %s\n' "$whp_seed_role" "$whp_seed_selected" ;;
        *)
            whp_seed_selected=$(whp_seed_select required) || return "$?"
            exec "$whp_seed_selected" "$@" ;;
    esac
}
