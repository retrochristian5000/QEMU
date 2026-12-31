#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Independent root Bash selection and active build-shell forwarding.
set -eu
marker=whp-qemu-bash-seed-adapter
if [ "${1:-}" = --whp-bash-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

# --noprofile and --norc alone do not suppress noninteractive BASH_ENV.
bash_clean()
{
    env -u BASH_ENV -u ENV -u POSIXLY_CORRECT -u SHELLOPTS -u BASHOPTS "$@"
}
bash_probe()
(
    candidate=$1
    output=$(bash_clean "$candidate" --noprofile --norc -c '
        test -n "${BASH_VERSION:-}" || exit 1
        # A Bash binary invoked as sh is still in POSIX mode.
        if shopt -oq posix; then exit 1; fi
        (( BASH_VERSINFO[0] > 3 ||
           (BASH_VERSINFO[0] == 3 && BASH_VERSINFO[1] >= 2) )) || exit 1
        whp_array=(one two)
        [[ "${#whp_array[@]}" -eq 2 ]] || exit 1
        whp_re="^ref-([0-9]+)$"
        [[ ref-42 =~ $whp_re ]] && [[ "${BASH_REMATCH[1]}" == 42 ]] || exit 1
        (( whp_count = 1 + 1 ))
        for ((whp_i = 0; whp_i < 2; whp_i++)); do ((whp_count++)); done
        [[ "$whp_count" -eq 4 ]] || exit 1
        IFS= read -r whp_line < <(printf "%s\n" process-substitution)
        [[ "$whp_line" == process-substitution ]] || exit 1
        printf "whp-bash-seed-ok %s.%s.%s\n" "${BASH_VERSINFO[0]}" "${BASH_VERSINFO[1]}" "${BASH_VERSINFO[2]}"
    ' 2>/dev/null) || exit 1
    case "$output" in
        'whp-bash-seed-ok '*) version=${output#whp-bash-seed-ok } ;;
        *) exit 1 ;;
    esac
    case "$version" in
        ''|*[!0-9.]*|.*|*.|*..*) exit 1 ;;
    esac
    IFS=.
    set -- $version
    [ "$#" -eq 3 ] || exit 1
    printf '%s.%s.%s\n' "$1" "$2" "$3"
)
bash_resolve()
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
        /*) ;;
        */*) directory=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P) || exit 1
             candidate=$directory/${candidate##*/} ;;
        *) exit 1 ;;
    esac
    identity=$(bash_clean "$candidate" --whp-bash-adapter-probe 2>/dev/null || true)
    [ "$identity" != "$marker" ] || exit 1
    version=$(bash_probe "$candidate") || exit 1
    if [ "${2:-}" = versioned ]; then
        printf '%s\n' "$version"
    fi
    printf '%s\n' "$candidate"
)
# Compare numeric release components, not lexical version banners.
bash_version_newer()
(
    IFS=.
    set -- $1 $2
    [ "$#" -eq 6 ] || exit 1
    if [ "$1" -ne "$4" ]; then
        [ "$1" -gt "$4" ]
    elif [ "$2" -ne "$5" ]; then
        [ "$2" -gt "$5" ]
    else
        [ "$3" -gt "$6" ]
    fi
)

bash_select_newest()
(
    best=
    best_version=
    newline='
'
    for candidate do
        if record=$(bash_resolve "$candidate" versioned); then
            version=${record%%"$newline"*}
            selected=${record#*"$newline"}
            # An old managed build on PATH must not bypass its own cache
            # validation by masquerading as an independent seed.
            case "$selected" in */deps/bash/bin/bash) continue ;; esac
            if [ -n "${BUILD_DIR:-}" ] &&
               [ "$selected" -ef "$BUILD_DIR/deps/bash/bin/bash" ] 2>/dev/null; then
                continue
            fi
            if [ -z "$best" ] || bash_version_newer "$version" "$best_version"; then
                best=$selected
                best_version=$version
            fi
        fi
    done
    [ -n "$best" ] || exit 1
    printf '%s\n' "$best"
)

bash_select()
{
    if [ -n "${WHP_BASH_SEED:-}" ]; then
        if selected=$(bash_resolve "$WHP_BASH_SEED"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: WHP_BASH_SEED is not a usable GNU Bash: %s\n' "$WHP_BASH_SEED" >&2
        return 1
    fi
    if [ -n "${WHP_BASH_BOOTSTRAP_SEED:-}" ]; then
        if selected=$(bash_resolve "$WHP_BASH_BOOTSTRAP_SEED"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: WHP_BASH_BOOTSTRAP_SEED is not a usable GNU Bash: %s\n' "$WHP_BASH_BOOTSTRAP_SEED" >&2
        return 1
    fi
    # Darwin ships an older independent Bash. Ask the selected Homebrew
    # provider for its installed formula, even when it is not on PATH.
    # This is read-only: do not install/upgrade a package during selection.
    # The pinned Bash still supersedes the seed after successful bootstrap.
    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        brew_bash=
        case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in
            auto|homebrew)
                case "$0" in
                    */*) seed_dir=${0%/*} ;;
                    *) seed_dir=. ;;
                esac
                if [ -f "$seed_dir/brew.sh" ]; then
                    brew_bash=$(/bin/sh "$seed_dir/brew.sh" --formula-bin bash bash 2>/dev/null) || brew_bash=
                fi ;;
        esac
        if selected=$(bash_select_newest "$brew_bash" bash /bin/bash /usr/bin/bash); then
            printf '%s\n' "$selected"
            return 0
        fi
    else
        for candidate in bash /usr/bin/bash /bin/bash; do
            if selected=$(bash_resolve "$candidate"); then
                printf '%s\n' "$selected"
                return 0
            fi
        done
    fi
    printf '%s\n' 'error: no usable host GNU Bash >= 3.2 for WHP bootstrap' >&2
    return 1
}
# The public build shell supersedes the root only for active execution.
bash_active()
{
    if [ -n "${WHP_BUILD_BASH:-}" ]; then
        if selected=$(bash_resolve "$WHP_BUILD_BASH"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: WHP_BUILD_BASH is not a usable GNU Bash: %s\n' "$WHP_BUILD_BASH" >&2
        return 1
    fi
    bash_select
}
case "${1:-}" in
    --print-seed) bash_select ;;
    --print-bash) bash_active ;;
    --check)
        selected=$(bash_select) || exit 1
        printf 'WHP Bash seed: %s\n' "$selected" ;;
    *)
        selected=$(bash_active) || exit 1
        exec env -u BASH_ENV -u ENV -u POSIXLY_CORRECT \
            -u SHELLOPTS -u BASHOPTS "$selected" "$@" ;;
esac
