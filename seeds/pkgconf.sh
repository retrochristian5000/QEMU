#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Select pkgconf specifically (WHP_PKGCONF_SEED or pkgconf on PATH).
# Unlike pkg-config.sh, never fall back to a different implementation.
# Use --print-seed to obtain the path, --check to validate metadata handling,
# or pass the arguments you would pass to pkgconf itself.
set -eu

case "$0" in
    */*) seed_dir=${0%/*} ;;
    *) seed_dir=. ;;
esac
exec /bin/sh "$seed_dir/pkg-config.sh" --whp-pkgconf-only "$@"
