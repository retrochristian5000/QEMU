#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Retain the no-argument generator lookup used by early bootstraps.
set -eu
case "${1:-}" in
    --whp-libtool-adapter-probe|--whp-libtoolize-adapter-probe)
        printf '%s\n' whp-qemu-libtoolize-seed-adapter
        exit 0 ;;
esac
case "$0" in
    */*) seed_dir=${0%/*} ;;
    *) seed_dir=. ;;
esac
exec /bin/sh "$seed_dir/libtool.sh" --libtoolize "$@"
