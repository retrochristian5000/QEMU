#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Check both committed permissions and the actual checkout.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"

for launcher in build.sh build.zsh; do
    entry=$(git ls-tree HEAD -- "$launcher")
    mode=${entry%% *}
    if [ "$mode" != 100755 ]; then
        printf 'error: %s Git mode is %s; expected 100755\n' "$launcher" "${mode:-missing}" >&2
        exit 1
    fi
    if [ ! -f "$launcher" ] || [ -L "$launcher" ] || [ ! -x "$launcher" ]; then
        printf 'error: %s must be an executable regular file\n' "$launcher" >&2
        exit 1
    fi
done

printf '%s\n' 'build.sh and build.zsh: committed and checkout executable permissions verified'
