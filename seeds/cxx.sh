#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native C++17 compiler seed adapter; target CC/CXX excluded.
set -eu
WHP_CC_ADAPTER_MARKER=whp-qemu-cxx-seed-adapter
case "${1:-}" in
    --whp-cc-adapter-probe|--whp-cxx-adapter-probe)
        printf "%s\n" "$WHP_CC_ADAPTER_MARKER"; exit 0 ;;
esac

# Resolve physical script path even when invoked through a symlink.
seed_entry=$0
case "$seed_entry" in */*) ;; *) seed_entry=$(command -v "$seed_entry") ;; esac
seed_depth=0
while [ -L "$seed_entry" ]; do
    seed_depth=$((seed_depth + 1))
    [ "$seed_depth" -le 16 ] || { echo "error: compiler adapter symlink loop" >&2; exit 1; }
    seed_link=$(readlink "$seed_entry") || exit 1
    case "$seed_link" in
        /*) seed_entry=$seed_link ;;
        *) seed_entry=${seed_entry%/*}/$seed_link ;;
    esac
done
seed_root=$(CDPATH= cd -P -- "${seed_entry%/*}/.." && pwd -P) || exit 1
. "$seed_root/scripts/whp-build/compiler-seed-common.sh"
# Drivers may carry a target prefix and a version suffix, as in
# x86_64-linux-gnu-gcc-13 or aarch64-apple-darwin23-gcc-14; keep both.
derived_cxx_candidates()
{
    cc=$1
    dir=${cc%/*}
    base=${cc##*/}
    for driver in clang gcc; do
        case "$base" in
            *"$driver"|*"$driver"-*) ;;
            *) continue ;;
        esac
        prefix=${base%"$driver"*}
        suffix=${base##*"$driver"}
        case "$prefix" in ''|*-) ;; *) continue ;; esac
        case "$suffix" in ''|-*) ;; *) continue ;; esac
        case "$driver" in
            clang) printf '%s\n' "$dir/${prefix}clang++$suffix" ;;
            gcc) printf '%s\n' "$dir/${prefix}g++$suffix" ;;
        esac
        return 0
    done
    case "$base" in
        cc) printf '%s\n' "$dir/c++" ;;
    esac
}

# Reject a known frontend mismatch in automatic pairing. Unknown signatures
# still require the native C++ link/run probe; explicit CXX wins.
paired_cxx()
(
    candidate=$(try_compiler c++ "$1" "${2:-quiet}") || exit 1
    identity=$(whp_native_compiler_identity "$candidate" c++)
    if [ "$cc_identity" != unknown ] && [ "$identity" != unknown ] &&
       [ "$cc_identity" != "$identity" ]; then
        if [ "${2:-quiet}" = report ]; then
            printf 'error: automatic C++ seed frontend differs from C: %s (%s vs %s)\n' \
                "$candidate" "$identity" "$cc_identity" >&2
        fi
        exit 1
    fi
    printf '%s\n' "$candidate"
)

select_cxx()
{
    for value in "${WHP_CXX_SEED:-}" "${CXX_FOR_BUILD:-}"; do
        [ -n "$value" ] || continue
        if compiler=$(try_compiler c++ "$value" report); then
            printf '%s\n' "$compiler"
            return 0
        fi
        printf 'error: requested build C++ compiler is not native/C++17-capable: %s\n' "$value" >&2
        return 1
    done

    # The build-machine C++ compiler must first follow the selected C driver.
    # On macOS, trying xcrun before this pairing could silently mix a pinned
    # LLVM Clang C seed with an unrelated Apple Clang++ and even hide an invalid
    # explicit C seed from --print-cxx.
    cc=$("$seed_root/seeds/cc.sh" --print-cc) || return 1
    cc_identity=$(whp_native_compiler_identity "$cc" c)
    value=$(derived_cxx_candidates "$cc" 2>/dev/null || true)
    if [ -n "$value" ] && compiler=$(paired_cxx "$value"); then
        printf '%s\n' "$compiler"
        return 0
    fi
    # A system cc alias may have a different default from c++. Try the
    # matching named driver in the same installation before giving up.
    if [ "${cc##*/}" = cc ]; then
        case "$cc_identity" in
            clang) value="${cc%/*}/clang++" ;;
            gnu-compatible) value="${cc%/*}/g++" ;;
            *) value= ;;
        esac
        if [ -n "$value" ] && compiler=$(paired_cxx "$value"); then
            printf '%s\n' "$compiler"
            return 0
        fi
    fi
    # An explicitly selected native C compiler is a toolchain contract.
    # Do not silently substitute Apple Clang++ when its sibling is missing
    # or cannot compile C++17: LLVM must not mix unrelated bootstrap drivers.
    if [ -n "${WHP_CC_SEED:-}${CC_FOR_BUILD:-}${WHP_CLANG_SEED:-}" ]; then
        printf 'error: selected C compiler has no usable paired C++17 compiler: %s\n' "$cc" >&2
        return 1
    fi

    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        . "$seed_root/scripts/whp-build/macos-developer-tools.sh"
        value=$(whp_apple_find_tool clang++) || return 1
        if compiler=$(paired_cxx "$value" report); then
            printf '%s\n' "$compiler"
            return 0
        fi
        printf 'error: selected Apple C++ compiler cannot build native tools: %s\n' "$value" >&2
        return 1
    fi

    case "$cc_identity" in
        clang) candidates='clang++ c++ g++' ;;
        gnu-compatible) candidates='g++ c++ clang++' ;;
        *) candidates='c++ clang++ g++' ;;
    esac
    for value in $candidates; do
        if compiler=$(paired_cxx "$value"); then
            printf '%s\n' "$compiler"
            return 0
        fi
    done

    printf '%s\n' 'error: no native host C++17 compiler passed the QEMU bootstrap probe' >&2
    return 1
}

case "${1:-}" in
    --print-cxx|--print-seed) select_cxx; exit $? ;;
    --check|--check-cxx)
        compiler=$(select_cxx) || exit 1
        cxx_identity=$(whp_native_compiler_identity "$compiler" c++)
        printf 'WHP C++ compiler seed: %s (frontend: %s)\n' "$compiler" "$cxx_identity"
        # A mixed compiler family is a diagnostic, not an automatic veto.
        # Clang and GCC often share an ABI on Linux, whereas other targets
        # need an explicit runtime, standard-library and linker assessment.
        cc=$("$seed_root/seeds/cc.sh" --print-cc) || exit 1
        cc_identity=$(whp_native_compiler_identity "$cc" c)
        if [ "$cc_identity" != unknown ] && [ "$cxx_identity" != unknown ] &&
           [ "$cc_identity" != "$cxx_identity" ]; then
            printf 'warning: C and C++ compiler frontend signatures differ (%s: %s; %s: %s); verify ABI, runtime and linker compatibility\n' \
                "$cc" "$cc_identity" "$compiler" "$cxx_identity" >&2
        fi
        exit 0 ;;
    --print-cc|--cc) echo "error: use cc.sh for C" >&2; exit 2 ;;
esac
compiler=$(select_cxx)
# Prevent Clang from adding a foreign --target after native ABI admission.
whp_native_target_environment
if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
    # The admission probe used -isysroot; carry the exact validated SDK
    # into the real invocation too. Never let Clang silently fall back
    # to a different SDK (or fail to find libSystem).
    seed_sdk=$(whp_native_sdkroot) || exit 1
    whp_native_check_sysroot_args "$seed_sdk" "$@" || exit 1
    SDKROOT=$seed_sdk
    export SDKROOT
    exec "$compiler" -isysroot "$seed_sdk" "$@"
fi
exec "$compiler" "$@"
