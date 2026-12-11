#!/usr/bin/env bash
# Normalize Homebrew pkg-config output to upgrade-stable opt prefixes.
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

real_pkg_config="${WHP_REAL_PKG_CONFIG:-pkg-config}"
homebrew_prefix="${HOMEBREW_PREFIX:-}"

if [[ -z "$homebrew_prefix" ]] && command -v brew >/dev/null 2>&1; then
    homebrew_prefix="$(brew --prefix 2>/dev/null || true)"
fi

output="$("$real_pkg_config" "$@")"
if [[ -z "$output" ]]; then
    exit 0
fi

# A sysroot is an explicit foreign filesystem scope. Do not rewrite it.
if [[ -z "$homebrew_prefix" || -n "${PKG_CONFIG_SYSROOT_DIR:-}" ]]; then
    printf '%s\n' "$output"
    exit 0
fi

# Only alias a keg to opt when they are the same directory. An older keg
# may have been selected deliberately by the caller's metadata search path.
# Keep the prefix literal (not a regex), including metacharacters.
cellar="${homebrew_prefix%/}/Cellar/"
rest=$output
normalized=
pattern='^([A-Za-z0-9@+_.-]+)/([A-Za-z0-9@+_.-]+)(/|[[:space:]]|$)'
while [[ "$rest" == *"$cellar"* ]]; do
    before=${rest%%"$cellar"*}
    rest=${rest#*"$cellar"}
    normalized+="$before"
    # Restrict rewrites to standalone paths and ordinary compiler/linker
    # path arguments, not a Cellar substring inside a different prefix.
    case "$normalized" in
        ''|*[[:space:]]|*-I|*-L|*-F|*-isystem|*-iquote|*-Wl,-rpath,) ;;
        *) normalized+="$cellar"; continue ;;
    esac
    if [[ "$rest" =~ $pattern ]]; then
        formula=${BASH_REMATCH[1]}
        version=${BASH_REMATCH[2]}
        keg="$cellar$formula/$version"
        opt="${homebrew_prefix%/}/opt/$formula"
        if [[ "$formula" != . && "$formula" != .. && "$version" != . && "$version" != .. &&
              -d "$keg" && -d "$opt" && "$keg" -ef "$opt" ]]; then
            normalized+="$opt"
            rest=${rest#"$formula/$version"}
            continue
        fi
    fi
    normalized+="$cellar"
done
printf '%s\n' "$normalized$rest"
