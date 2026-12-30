#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Admission probe for an already installed native LLVM Mach-O linker.
# Do not retry a real project link: only a fresh disposable probe.
whp_native_macho_link_probe()
(
    kind=$1
    linker=$2
    arch=${WHP_MACOS_ARCH:-auto}
    if [ "$arch" = auto ]; then
        arch=${WHP_HOST_ARCH:-$(uname -m)}
    fi
    case "$arch" in aarch64) arch=arm64 ;; amd64) arch=x86_64 ;; esac
    case "$arch" in arm64|arm64e|x86_64) ;; *) exit 1 ;; esac
    [ -x "$linker" ] || exit 1
    work=$(mktemp -d "${TMPDIR:-/tmp}/whp-macho-linker.XXXXXX") || exit 1
    trap 'rm -rf -- "$work"' 0
    trap 'exit 129' HUP
    trap 'exit 130' INT
    trap 'exit 143' TERM
    for language in c c++; do
        case "$language" in
            c) compiler=$CC ;;
            c++) compiler=$CXX ;;
        esac
        printf '%s\n' 'static int callback(void) { return 0; }' \
            'int main(void) { int (*volatile f)(void) = callback; return f(); }' > "$work/probe"
        set -- -arch "$arch" -isysroot "$SDKROOT" "-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET"
        if [ "$kind" = lld ]; then
            set -- "$@" -fuse-ld=lld "--ld-path=$linker"
        fi
        # Apple policy intentionally keeps the driver's native linker path.
        # A broken default cannot be accepted merely because xcrun found ld.
        if "$compiler" "$@" -x "$language" "$work/probe" -o "$work/result" > "$work/log" 2>&1; then
            if grep -Eiq 'warning:.*(wrong architecture|incompatible architecture|ignoring file|unused (argument|option)|unknown (argument|option))' "$work/log"; then
                cat "$work/log" >&2
                exit 1
            fi
        else
            status=$?
            cat "$work/log" >&2
            exit "$status"
        fi
        [ -s "$work/result" ] && [ -x "$work/result" ] || exit 1
        slices=$("$LIPO" -archs "$work/result") || exit "$?"
        # Exactly one selected slice; whitespace is formatting, not ABI.
        set -f
        set -- $slices
        [ "$#" -eq 1 ] && [ "$1" = "$arch" ] || exit 1
        # The existing explicit arm64e development lane is link-only.
        if [ "$arch" != arm64e ]; then
            "$work/result" || exit "$?"
        fi
        rm -f "$work/result"
    done
    if [ "$kind:$arch" = lld:arm64e ]; then
        "${WHP_BUILD_BASH:-bash}" "$SOURCE_DIR/scripts/whp-build/arm64e-lld-probe.bash" \
            "$CC" "$SDKROOT" "$MACOSX_DEPLOYMENT_TARGET" "$linker" \
            "$NATIVE_LLVM_DIR/bin/llvm-objdump"
    fi
)
