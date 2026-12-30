#!/bin/sh

set -eu

# Resolve the entry script before deriving checkout-relative paths.
macos_entry=$0
case "$macos_entry" in
    */*) ;;
    *)
        if [ -f "$macos_entry" ]; then
            macos_entry=./$macos_entry
        else
            macos_entry=$(command -v "$macos_entry") || exit 1
        fi
        ;;
esac
macos_entry_depth=0
while [ -L "$macos_entry" ]; do
    macos_entry_depth=$((macos_entry_depth + 1))
    if [ "$macos_entry_depth" -gt 16 ]; then
        printf 'error: macOS builder entry symlink loop: %s\n' "$macos_entry" >&2
        exit 1
    fi
    macos_link=$(readlink "$macos_entry") || exit 1
    case "$macos_link" in
        /*) macos_entry=$macos_link ;;
        *) macos_entry=${macos_entry%/*}/$macos_link ;;
    esac
done
case "$macos_entry" in
    */*) macos_entry_dir=${macos_entry%/*}; [ -n "$macos_entry_dir" ] || macos_entry_dir=/ ;;
    *) macos_entry_dir=. ;;
esac
SCRIPT_DIR=$(CDPATH= cd -P -- "$macos_entry_dir" && pwd -P) || exit 1
SOURCE_DIR=$(CDPATH= cd -P -- "$SCRIPT_DIR/.." && pwd -P) || exit 1
unset macos_entry macos_entry_dir macos_entry_depth macos_link
if [ "$SCRIPT_DIR" != "$SOURCE_DIR/scripts" ] ||
   [ ! -f "$SOURCE_DIR/build.sh" ] ||
   [ ! -f "$SCRIPT_DIR/whp-build/shell-functions.sh" ]; then
    printf 'error: macOS builder does not resolve to a QEMU checkout: %s\n' "$SCRIPT_DIR" >&2
    exit 1
fi

# build.sh owns shell selection, validation, incremental defaults, and startup
# environment normalization.  Keep this compatibility entry point thin so the
# same policy cannot drift into a second implementation.
if [ "${WHP_BUILD_ENTRY_NORMALIZED:-0}" != 1 ]; then
    exec "$SOURCE_DIR/build.sh" "$@"
fi

: "${WHP_BUILD_BASH:?WHP_BUILD_BASH is required}"
: "${CONFIG_SHELL:?CONFIG_SHELL is required}"
if [ "$CONFIG_SHELL" != "$WHP_BUILD_BASH" ]; then
    printf 'error: CONFIG_SHELL disagrees with selected WHP_BUILD_BASH: %s != %s\n' \
        "$CONFIG_SHELL" "$WHP_BUILD_BASH" >&2
    exit 1
fi

CLEAN_ENV=$(command -v env 2>/dev/null || true)
if [ -z "$CLEAN_ENV" ]; then
    printf 'error: env is required to normalize the macOS build environment\n' >&2
    exit 1
fi

exec "$CLEAN_ENV" -u BASH_ENV -u ENV -u POSIXLY_CORRECT \
    -u SHELLOPTS -u BASHOPTS \
    WHP_BUILD_BASH="$WHP_BUILD_BASH" CONFIG_SHELL="$CONFIG_SHELL" \
    WHP_BUILD_ENTRY_NORMALIZED=1 \
    "$WHP_BUILD_BASH" --noprofile --norc \
    "$SCRIPT_DIR/macos-builder.bash" "$@"
