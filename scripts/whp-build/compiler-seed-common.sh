#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared native compiler probes; sourced only by compiler adapters.

is_self()
{
    candidate=$1
    marker=$("$candidate" --whp-cc-adapter-probe 2>/dev/null || true)
    case "$marker" in
        whp-qemu-cc-seed-adapter|whp-qemu-cxx-seed-adapter|whp-qemu-clang-seed-adapter|whp-qemu-gxx-seed-adapter|whp-qemu-cross-cc-seed-adapter) return 0 ;;
    esac
    return 1
}

# Keep SDK validation identical for the native probe and real compiler
# execution. A user's explicit SDKROOT must belong to the selected Xcode/CLT.
whp_native_sdkroot()
(
    . "$seed_root/scripts/whp-build/macos-developer-tools.sh" || exit 1
    # Always return the normalized absolute SDK path, including when the
    # caller supplied a relative SDKROOT. Bootstrap stages change directories.
    sdk=$(whp_apple_select_sdk) || exit 1
    if [ -n "${WHP_PINNED_MACOS_SDKROOT:-}" ]; then
        whp_apple_verify_sdk_identity "$sdk" >/dev/null || exit 1
    fi
    printf '%s\n' "$sdk"
)

# A later explicit sysroot can override the validated one prepended by a seed.
# Accept only existing aliases of the same native SDK; never repair user flags
# silently or reinterpret guest sysroots in the separate cross-compiler adapter.
whp_native_check_sysroot_args()
(
    expected=$1
    shift
    while [ "$#" -gt 0 ]; do
        option=$1
        shift
        case "$option" in
            --) break ;;
            -isysroot|--sysroot)
                if [ "$#" -eq 0 ]; then
                    printf 'error: missing native SDK argument after %s\n' "$option" >&2
                    exit 1
                fi
                supplied=$1
                shift ;;
            --sysroot=*) supplied=${option#--sysroot=} ;;
            -isysroot*) supplied=${option#-isysroot} ;;
            *) continue ;;
        esac
        if [ -z "$supplied" ] ||
           ! actual=$(CDPATH= cd -P -- "$supplied" 2>/dev/null && pwd -P) ||
           [ "$actual" != "$expected" ]; then
            printf 'error: native compiler sysroot conflicts with selected macOS SDK\n  selected: %s\n  supplied: %s\n' "$expected" "$supplied" >&2
            printf '%s\n' 'Refresh stale build flags or select the SDK with SDKROOT before configuring.' >&2
            exit 1
        fi
    done
)

# Native compiler wrappers can use TARGET or *_FOR_TARGET to change behavior
# even when Clang's CCC_OVERRIDE_OPTIONS is clear. Sanitize both admission
# probes and actual compiler invocations through this shared function.
whp_native_target_environment()
{
    unset CCC_OVERRIDE_OPTIONS
    unset TARGET TARGET_ARCH TARGET_OS TARGET_ABI TARGET_VENDOR TARGET_TRIPLE TARGET_SYSROOT
    unset TARGET_CC TARGET_CXX TARGET_CPP TARGET_LD TARGET_AR TARGET_RANLIB TARGET_STRIP
    unset TARGET_CFLAGS TARGET_CXXFLAGS TARGET_CPPFLAGS TARGET_LDFLAGS
    unset CC_FOR_TARGET CXX_FOR_TARGET CPP_FOR_TARGET LD_FOR_TARGET AR_FOR_TARGET
    unset RANLIB_FOR_TARGET STRIP_FOR_TARGET PKG_CONFIG_FOR_TARGET
    unset CMAKE_C_COMPILER_TARGET CMAKE_CXX_COMPILER_TARGET CMAKE_ASM_COMPILER_TARGET
    unset CARGO_BUILD_TARGET
}

# Validate build-machine toolchain behavior without target flags or loader
# overrides. This helper is used only in compiler-selection subshells.
whp_native_probe_environment()
{
    unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH
    unset LIBRARY_PATH LD_LIBRARY_PATH LD_PRELOAD
    unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES
    unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS OBJCXXFLAGS LIBS
    unset COMPILER_PATH GCC_EXEC_PREFIX
    whp_native_target_environment
}

# Report compiler frontend *signatures* without requiring a GNU/Clang
# preprocessor for every supported compiler. Clang defines __GNUC__ for GCC
# compatibility, and other non-GNU compilers can do the same. These results
# are diagnostic, not a compiler whitelist or a substitute for ABI probes.
whp_native_compiler_identity()
(
    candidate=$1
    language=${2:-c}
    whp_native_probe_environment
    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        sdk=$(whp_native_sdkroot) || {
            printf '%s\n' unknown
            exit 0
        }
        set -- -isysroot "$sdk"
    else
        set --
    fi
    macros=$("$candidate" "$@" -dM -E -x "$language" - </dev/null 2>/dev/null) || {
        printf '%s\n' unknown
        exit 0
    }
    case "
$macros
" in
        *'
#define __clang__ 1
'*) printf '%s\n' clang ;;
        *'
#define __GNUC__ '*) printf '%s\n' gnu-compatible ;;
        *) printf '%s\n' unknown ;;
    esac
)

# Prefer the OS-provided compiler before unrelated PATH installations.
# Explicit seed overrides and Darwin's developer-tool lookup are separate.
whp_native_c_candidates()
{
    case "$1" in
        Linux) printf '%s\n' /usr/bin/cc /usr/bin/gcc cc gcc clang ;;
        FreeBSD|OpenBSD) printf '%s\n' /usr/bin/cc /usr/bin/clang cc clang gcc ;;
        NetBSD|DragonFly|SunOS) printf '%s\n' /usr/bin/cc cc gcc clang ;;
        *) printf '%s\n' cc clang gcc ;;
    esac
}

# Report genuine compiler failures only for explicit choices or selected
# Apple defaults; keep exploratory PATH discovery quiet.
resolve_executable()
(
    value=$1
    report=${2:-quiet}
    whp_native_probe_environment
    if [ -z "$value" ]; then
        [ "$report" = report ] && printf 'error: empty build compiler selection\n' >&2
        exit 1
    fi
    case "$value" in
        */*)
            if [ ! -x "$value" ]; then
                [ "$report" = report ] &&
                    printf 'error: compiler path is not executable: %s\n' "$value" >&2
                exit 1
            fi
            candidate=$value
            ;;
        *)
            case "$value" in *[[:space:]]*)
                [ "$report" = report ] &&
                    printf 'error: compiler command must be one token: %s\n' "$value" >&2
                exit 1 ;;
            esac
            candidate=$(command -v "$value" 2>/dev/null || true)
            ;;
    esac
    if [ -z "$candidate" ] || [ ! -x "$candidate" ]; then
        [ "$report" = report ] &&
            printf 'error: build compiler cannot be found or executed: %s\n' "$value" >&2
        exit 1
    fi
    # Both absolute and relative paths may traverse symlinked parents
    # (notably macOS /var -> /private/var). Return one physical, stable
    # compiler path regardless of how PATH or an override spelled it.
    case "$candidate" in
        */*)
            dir=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P) || exit 1
            candidate=$dir/${candidate##*/}
            ;;
        *)
            [ "$report" = report ] &&
                printf 'error: compiler resolution is not a pathname: %s\n' "$candidate" >&2
            exit 1 ;;
    esac
    if is_self "$candidate"; then
        [ "$report" = report ] &&
            printf 'error: compiler selection loops into WHP adapter: %s\n' "$candidate" >&2
        exit 1
    fi
    if version_output=$("$candidate" --version 2>&1); then
        :
    else
        code=$?
        if [ "$report" = report ]; then
            printf 'error: compiler --version failed (exit %s): %s\n' "$code" "$candidate" >&2
            [ -z "$version_output" ] || printf '%s\n' "$version_output" >&2
        fi
        exit 1
    fi
    printf '%s\n' "$candidate"
)

compiler_runs_native()
(
    language=$1
    compiler=$2
    report=${3:-quiet}
    probe_mode=${4:-default}
    # Apply the same environment policy to version/recursion checks and
    # native compilation. The caller's real compilation stays untouched.
    whp_native_probe_environment
    # A PID-only directory can outlive a killed bootstrap. Keep retried and
    # concurrent probes separate without leaking temporary output on success.
    if tmp_dir=$(umask 077; mktemp -d "${TMPDIR:-/tmp}/whp-cc-seed.XXXXXX"); then
        :
    else
        [ "$report" = report ] &&
            printf 'error: cannot create native compiler probe directory under %s\n' \
                "${TMPDIR:-/tmp}" >&2
        exit 1
    fi
    trap 'rm -rf -- "$tmp_dir"' 0
    trap 'exit 1' HUP INT TERM

    # Apple Clang invoked by its absolute path does not always infer the
    # selected Xcode/CLT SDK. Probe against that *same* SDK, not a Linux
    # or stale command-line default that cannot resolve libSystem.
    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        seed_sdk=$(whp_native_sdkroot) || exit 1
        set -- -isysroot "$seed_sdk"
    else
        set --
    fi
    output=$tmp_dir/probe
    log=$tmp_dir/output.log
    case "$language" in
        c)
            src=$tmp_dir/probe.c
            # Include SDK/POSIX headers so a headerless compiler cannot pass.
            printf '%s\n' \
                '#include <stddef.h>' \
                '#include <stdlib.h>' \
                '#include <unistd.h>' \
                'int main(void) { return access(".", F_OK) != 0; }' > "$src" || exit 1
            ;;
        c++)
            src=$tmp_dir/probe.cc
            printf '%s\n' \
                '#include <cstddef>' \
                '#include <cstdlib>' \
                '#include <string>' \
                '#include <unistd.h>' \
                'int main(int argc, char **argv) {' \
                '    const std::string name(argv[0]);' \
                '    return argc < 1 || name.empty() || access(".", F_OK) != 0;' \
                '}' > "$src" || exit 1
            ;;
        *)
            [ "$report" = report ] &&
                printf 'error: unsupported native compiler language: %s\n' "$language" >&2
            exit 1 ;;
    esac
    if [ "$probe_mode" = clang-object ]; then
        # Bootstrap C consumers compile and link in separate driver calls.
        obj=$tmp_dir/probe.o
        if "$compiler" "$@" -x c -std=gnu11 -Werror=implicit-function-declaration \
            -c "$src" -o "$obj" > "$log" 2>&1; then
            if [ ! -f "$obj" ] || [ ! -s "$obj" ]; then
                [ "$report" != report ] ||
                    printf 'error: native Clang C object probe produced no object: %s\n' "$compiler" >&2
                exit 1
            fi
        else
            code=$?
            if [ "$report" = report ]; then
                printf 'error: native Clang C object probe failed (exit %s): %s\n' "$code" "$compiler" >&2
                cat "$log" >&2
            fi
            exit 1
        fi
        src=$obj
    fi
    if [ "$language" = c++ ]; then
        if "$compiler" "$@" -std=c++17 "$src" -o "$output" > "$log" 2>&1; then
            :
        else
            code=$?
            if [ "$report" = report ]; then
                printf 'error: native C++17 compile/link probe failed (exit %s): %s\n' "$code" "$compiler" >&2
                printf '  arguments: -std=c++17 probe.cc -o probe\n' >&2
                cat "$log" >&2
            fi
            exit 1
        fi
    else
        if "$compiler" "$@" "$src" -o "$output" > "$log" 2>&1; then
            :
        else
            code=$?
            if [ "$report" = report ]; then
                printf 'error: native C compile/link probe failed (exit %s): %s\n' "$code" "$compiler" >&2
                printf '  arguments: %s -o probe\n' "${src##*/}" >&2
                cat "$log" >&2
            fi
            exit 1
        fi
    fi
    if "$output" > "$log" 2>&1; then
        :
    else
        code=$?
        if [ "$report" = report ]; then
            printf 'error: native %s executable probe failed (exit %s): %s\n' \
                "$language" "$code" "$compiler" >&2
            cat "$log" >&2
        fi
        exit 1
    fi
)

try_compiler()
(
    language=$1
    value=$2
    report=${3:-quiet}
    candidate=$(resolve_executable "$value" "$report") || exit 1
    compiler_runs_native "$language" "$candidate" "$report" "${4:-default}" || exit 1
    printf '%s\n' "$candidate"
)
