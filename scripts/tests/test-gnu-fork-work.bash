#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
source "$(cd "$(dirname "$0")/.." && pwd)/whp-build/gnu-fork-work.bash"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
repo="$tmp/repo"
git init -q "$repo"
commit()
{
    printf '%s\n' "$1" > "$repo/input"
    git -C "$repo" add input
    git -C "$repo" -c user.name=Test -c user.email=test@example.invalid commit -qm "$1"
    git -C "$repo" rev-parse HEAD
}
first=$(commit first)
second=$(commit second)
root="$tmp/fork-current"
legacy="$tmp/gcc-fork-$first"
mkdir "$legacy"
printf 'keep\n' > "$legacy/input"
whp_gnu_fork_work_init "$root"
whp_gnu_fork_export "$root/gcc" "$repo" "$first"
[[ $(cat "$root/gcc/input") == first ]]
[[ $(cat "$root/gcc/.whp-extracted") == "$first" ]]
printf 'reuse\n' > "$root/gcc/local"
whp_gnu_fork_export "$root/gcc" "$repo" "$first" false
[[ -f "$root/gcc/local" ]]
if whp_gnu_fork_export "$root/gcc" "$repo" "$second" false; then exit 1; fi
[[ $(cat "$root/gcc/input") == first && -f "$root/gcc/local" ]]
whp_gnu_fork_export "$root/gcc" "$repo" "$second"
[[ $(cat "$root/gcc/input") == second && ! -e "$root/gcc/local" ]]
[[ $(cat "$root/gcc/.whp-extracted") == "$second" ]]
whp_gnu_fork_export "$root/gcc" "$repo" "$first"
[[ $(cat "$root/gcc/input") == first && $(cat "$legacy/input") == keep ]]
[[ $(find "$root" -mindepth 1 -maxdepth 1 -type d | wc -l) -eq 1 ]]
mkdir "$tmp/unowned"
if whp_gnu_fork_work_init "$tmp/unowned"; then exit 1; fi
ln -s "$legacy" "$root/mpfr"
if whp_gnu_fork_work_init "$root"; then exit 1; fi
[[ $(cat "$legacy/input") == keep ]]
printf 'GNU fork work slot regression passed\n'
