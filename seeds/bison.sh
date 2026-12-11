#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# GNU Bison shares the existing Yacc provider admission policy.
set -eu
if [ "${1:-}" = --whp-bison-adapter-probe ]; then
    printf '%s\n' whp-qemu-bison-seed-adapter
    exit 0
fi
seed_dir=$(CDPATH= cd -P -- "$(dirname -- "$0")" && pwd -P) || exit 1
exec /bin/sh "$seed_dir/yacc.sh" "$@"
