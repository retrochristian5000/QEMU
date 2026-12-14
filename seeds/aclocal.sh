#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# GNU aclocal shares the existing Automake pair admission policy.
set -eu
case "${1:-}" in
    --whp-aclocal-adapter-probe|--whp-automake-adapter-probe)
        printf '%s\n' whp-qemu-aclocal-seed-adapter
        exit 0 ;;
esac
seed_dir=$(CDPATH= cd -P -- "$(dirname -- "$0")" && pwd -P) || exit 1
case "${1:-}" in
    --print-seed|--print-aclocal)
        exec /bin/sh "$seed_dir/automake.sh" --print-aclocal ;;
    --check|--check-macros)
        exec /bin/sh "$seed_dir/automake.sh" "$@" ;;
    *)
        exec /bin/sh "$seed_dir/automake.sh" --aclocal "$@" ;;
esac
