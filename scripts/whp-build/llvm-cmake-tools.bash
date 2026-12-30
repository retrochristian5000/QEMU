#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Native CMake/Ninja producer selection for standalone firmware LLVM lanes.
# Sourced only by Bash bootstraps after their installed-toolchain cache check.

whp_llvm_select_cmake_ninja()
{
    local requested candidate dir
    source "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
    whp_select_seed_directory "$SOURCE_DIR" || return 1

    # LLVM cannot use itself to bootstrap CMake. Reuse the independent seed
    # contract (including explicit overrides and the minimum CMake version).
    whp_llvm_cmake_cmd="$(whp_run_frontend_posix "$SEEDS_DIR/cmake.sh" --print-cmake)" || return 1

    # The public QEMU build selects one Ninja. Standalone firmware calls use
    # the same choice if exported, or the native PATH fallback.
    requested="${NINJA_CMD:-${NINJA:-ninja}}"
    [[ -n "$requested" ]] || {
        printf '%s\n' 'error: LLVM host Ninja selection is empty' >&2
        return 1
    }
    case "$requested" in
        */*) candidate="$requested" ;;
        *)
            case "$requested" in
                *[[:space:]]*)
                    printf 'error: Ninja command must name one executable: %s\n' "$requested" >&2
                    return 1
                    ;;
            esac
            candidate="$(command -v "$requested" 2>/dev/null)" || return 1
            ;;
    esac
    [[ -f "$candidate" && -x "$candidate" ]] || {
        printf 'error: LLVM host Ninja is not executable: %s\n' "$requested" >&2
        return 1
    }
    case "$candidate" in
        /*) ;;
        */*)
            dir="$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)" || return 1
            candidate="$dir/${candidate##*/}"
            ;;
        *)
            printf 'error: Ninja selection did not resolve to a path: %s\n' "$candidate" >&2
            return 1
            ;;
    esac
    "$candidate" --version >/dev/null 2>&1 || {
        printf 'error: selected Ninja does not report a version: %s\n' "$candidate" >&2
        return 1
    }
    whp_llvm_ninja_cmd="$candidate"
    printf 'WHP firmware LLVM build tools: cmake=%s; ninja=%s\n' \
        "$whp_llvm_cmake_cmd" "$whp_llvm_ninja_cmd" >&2
}

# CMake owns the cache. A relocated/upgraded Ninja is not a reason to discard
# compiled objects or to reject an admitted replacement. The callers reset
# CMAKE_MAKE_PROGRAM with -U before explicitly setting it during configure.
# Reject ambiguous or non-Ninja graphs, and verify the resulting cache before
# calling --build. Never edit CMakeCache.txt or .ninja_log by hand.
whp_llvm_verify_ninja_cache()
{
    local build_dir="$1" phase="${2:-before}" cache_file cache_line cached_ninja generator
    cache_file="$build_dir/CMakeCache.txt"
    if [[ ! -f "$cache_file" ]]; then
        [[ "$phase" == before ]]
        return
    fi
    generator="$(grep '^CMAKE_GENERATOR:' "$cache_file" || true)"
    if [[ "$generator" == *$'\n'* ||
          ( -n "$generator" && "$generator" != CMAKE_GENERATOR:*=Ninja ) ]]; then
        printf 'error: incompatible LLVM CMake generator in %s\n' "$cache_file" >&2
        return 1
    fi
    cache_line="$(grep '^CMAKE_MAKE_PROGRAM:' "$cache_file" || true)"
    if [[ -z "$cache_line" ]]; then
        [[ "$phase" == before ]] && return 0
        printf 'error: CMake did not record the selected LLVM Ninja\n' >&2
        return 1
    fi
    case "$cache_line" in
        *$'\n'*)
            printf 'error: multiple CMAKE_MAKE_PROGRAM entries in %s\n' "$cache_file" >&2
            return 1
            ;;
    esac
    cached_ninja="${cache_line#*=}"
    # Accept physical spellings of the same invocation, e.g. /var vs
    # /private/var, but don't retain a different installation directory.
    if [[ "$cached_ninja" == "$whp_llvm_ninja_cmd" ]] ||
       [[ "$cached_ninja" -ef "$whp_llvm_ninja_cmd" &&
          "${cached_ninja##*/}" == "${whp_llvm_ninja_cmd##*/}" &&
          "${cached_ninja%/*}" -ef "${whp_llvm_ninja_cmd%/*}" ]]; then
        return 0
    fi
    if [[ "$phase" == after ]]; then
        printf 'error: CMake retained Ninja %s instead of %s\n' \
            "$cached_ninja" "$whp_llvm_ninja_cmd" >&2
        return 1
    fi
    printf 'WHP LLVM: refreshing cached Ninja path %s -> %s\n' \
        "$cached_ninja" "$whp_llvm_ninja_cmd" >&2
}
