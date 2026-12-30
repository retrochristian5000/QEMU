#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional native Zsh seed for explicit Zsh build scripts and portability tests.
# Do not promote Zsh to CONFIG_SHELL or reinterpret POSIX .sh / Bash .bash files.
set -eu

marker=whp-qemu-zsh-seed-adapter
if [ "${1:-}" = --whp-zsh-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

# -f skips user startup files; /etc/zshenv may still be executed by Zsh.
# Avoid caller-supplied startup directories and sh ENV hooks in either phase.
# Pipeline failure checking is opt-in. Enabling PIPE_FAIL everywhere would
# change the result of legitimate truncation/preview pipelines (e.g. head).
# Pass --pipefail before native Zsh flags when every stage must succeed.
# The option is injected by this seed, not passed as caller-supplied -o.
# The seed is for repeatable, noninteractive build work. Zsh handles
# invocation options after -f, so a caller could otherwise re-enable RCS or
# switch emulation and silently reintroduce startup files/changed semantics.
# Keep -c command operands and script positional arguments opaque: they are
# not invocation flags. Use '--' when a script pathname starts with '-'/'+'.
zsh_validate_invocation()
(
    while [ "$#" -gt 0 ]; do
        case "$1" in
            -c)
                if [ "$#" -lt 2 ]; then
                    printf '%s\n' 'error: Zsh seed -c requires a command string' >&2
                    exit 2
                fi
                exit 0 ;;
            --|-|+)
                exit 0 ;;
            -f|-n|-s|-x|-v|--version|--help)
                # -x/-v are explicitly requested diagnostics, never defaults.
                ;;
            -*|+*)
                printf 'error: unsupported Zsh build-seed invocation option: %s\n' "$1" >&2
                printf '%s\n' \
                    'use -c, -s, -n, -f, -x, -v, --, or a script path; login/interactive/startup and emulation overrides are not supported' >&2
                exit 2 ;;
            *)
                exit 0 ;;
        esac
        shift
    done
)

zsh_clean()
{
    env -u ZDOTDIR -u ENV "$@"
}

zsh_probe()
(
    candidate=$1
    output=$(zsh_clean "$candidate" -f -c '
        [[ -n "${ZSH_VERSION:-}" ]] || exit 1
        # Do not repair the candidate mode inside its admission probe: an
        # executable named sh can launch the Zsh binary in sh emulation.
        [[ "$(emulate)" == zsh && ! -o shwordsplit && ! -o ksharrays ]] || exit 1
        whp_array=(one two)
        [[ "${whp_array[1]}" == one && "${whp_array[2]}" == two ]] || exit 1
        print -r -- whp-zsh-seed-ok
    ' 2>/dev/null) || exit 1
    [ "$output" = whp-zsh-seed-ok ]
)

zsh_resolve()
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
    identity=$(zsh_clean "$candidate" --whp-zsh-adapter-probe 2>/dev/null || true)
    [ "$identity" != "$marker" ] || exit 1
    zsh_probe "$candidate" || exit 1
    printf '%s\n' "$candidate"
)

zsh_select()
{
    if [ -n "${WHP_ZSH_SEED:-}" ]; then
        if selected=$(zsh_resolve "$WHP_ZSH_SEED"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: WHP_ZSH_SEED is not a usable native Zsh: %s\n' \
            "$WHP_ZSH_SEED" >&2
        return 1
    fi
    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        if selected=$(zsh_resolve /bin/zsh); then
            printf '%s\n' "$selected"
            return 0
        fi
    fi
    for candidate in zsh /usr/bin/zsh /bin/zsh; do
        if selected=$(zsh_resolve "$candidate"); then
            printf '%s\n' "$selected"
            return 0
        fi
    done
    printf '%s\n' 'error: no usable native Zsh is available for the optional WHP seed' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-zsh) zsh_select ;;
    --check)
        selected=$(zsh_select) || exit 1
        printf 'WHP Zsh seed: %s\n' "$selected" ;;
    *)
        pipeline_guard=0
        if [ "${1:-}" = --pipefail ]; then
            pipeline_guard=1
            shift
            if [ "$#" -eq 0 ]; then
                printf '%s\n' 'error: Zsh seed --pipefail requires a command, script, or -s' >&2
                exit 2
            fi
        fi
        zsh_validate_invocation "$@" || exit $?
        selected=$(zsh_select) || exit 1
        if [ "$pipeline_guard" = 1 ]; then
            exec env -u ZDOTDIR -u ENV "$selected" -f -o pipe_fail "$@"
        fi
        exec env -u ZDOTDIR -u ENV "$selected" -f "$@" ;;
esac
