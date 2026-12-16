# SPDX-License-Identifier: GPL-2.0-or-later
# Private, target-specific GNU fork work slots; caller holds the build lock.

whp_gnu_fork_work_init()
{
    local root="$1" marker="$1/.whp-fork-work" entry
    if [[ ! -e "$root" && ! -L "$root" ]]; then
        mkdir -- "$root" || return 1
        printf '%s\n' 'whp-gnu-fork-work-v1' > "$marker" || return 1
    fi
    if [[ -L "$root" || ! -d "$root" || -L "$marker" ||
          ! -f "$marker" || "$(cat "$marker")" != whp-gnu-fork-work-v1 ]]; then
        printf 'error: refusing unowned GNU fork work directory: %s\n' "$root" >&2
        return 1
    fi
    for entry in gcc binutils build-gcc build-binutils mpfr mpc; do
        if [[ -L "$root/$entry" || ( -e "$root/$entry" && ! -d "$root/$entry" ) ]]; then
            printf 'error: invalid GNU fork work slot: %s\n' "$root/$entry" >&2
            return 1
        fi
    done
}

whp_gnu_fork_export()
(
    set -o pipefail
    local work="$1" repo="$2" revision="$3" stage
    shift 3
    [[ "$revision" =~ ^[0-9a-f]{40}$ && ! -L "$work" ]] || exit 1
    if [[ -f "$work/.whp-extracted" && ! -L "$work/.whp-extracted" &&
          "$(cat "$work/.whp-extracted")" == "$revision" ]]; then
        exit 0
    fi
    stage=$(mktemp -d "$work.tmp.XXXXXX") || exit 1
    trap 'rm -rf -- "$stage"' EXIT
    git -C "$repo" archive "$revision" | tar -xf - -C "$stage" || exit 1
    if [[ "$#" -ne 0 ]]; then
        (cd "$stage" && "$@") || exit 1
    fi
    printf '%s\n' "$revision" > "$stage/.whp-extracted" || exit 1
    rm -rf -- "$work" || exit 1
    mv -- "$stage" "$work" || exit 1
)
