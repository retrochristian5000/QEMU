#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the pinned GCC fork as a native, self-hosted C/C++ compiler. This is a
# build-machine seed for native LLVM, separate from the freestanding GCC cross
# compilers used for firmware. Prints the installed prefix on stdout.
#
# GCC compiles itself three times and compares the last two results, so the
# installed compiler does not depend on which compiler started the build.

set -euo pipefail
exec 3>&1
exec 1>&2

SCRIPT_DIR="$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
SOURCE_DIR="$(CDPATH= cd -P -- "$SCRIPT_DIR/.." && pwd -P)"
source "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
source "$SOURCE_DIR/scripts/whp-build/gnu-make.bash"
source "$SOURCE_DIR/scripts/whp-build/gnu-fork-work.bash"
source "$SOURCE_DIR/scripts/whp-build/gcc-host-math.bash"
whp_select_seed_directory "$SOURCE_DIR" || exit 1

fail()
{
    printf 'error: %s\n' "$1" >&2
    exit 1
}

host_kernel="$(uname -s)"
case "$host_kernel" in
    Linux) ;;
    Darwin)
        printf '%s\n' \
            'error: the pinned GCC fork cannot be a native macOS bootstrap compiler.' \
            'It has no Apple Silicon target, and Intel macOS is untested.' \
            'Use the default Apple Clang seed, or select another GCC explicitly with' \
            'NATIVE_LLVM_BOOTSTRAP_CC and NATIVE_LLVM_BOOTSTRAP_CXX.' >&2
        exit 1
        ;;
    *) fail "native GCC bootstrap supports Linux hosts only: $host_kernel" ;;
esac

force_rebuild="${NATIVE_GCC_FORCE_REBUILD:-0}"
case "$force_rebuild" in
    0|1) ;;
    *) fail "NATIVE_GCC_FORCE_REBUILD must be 0 or 1: $force_rebuild" ;;
esac
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf 1)}"
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || fail "JOBS must be a positive integer: $JOBS"

# Neither target settings nor user flags may reach the host compiler.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS LIBS ASFLAGS CONFIG_SITE
unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH
unset LIBRARY_PATH LD_LIBRARY_PATH LD_PRELOAD LD_RUN_PATH
unset COMPILER_PATH GCC_EXEC_PREFIX
unset CC CXX CPP AR AS LD NM RANLIB STRIP OBJCOPY OBJDUMP READELF
unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEFILES MAKEOVERRIDES MAKELEVEL
unset BOOT_CFLAGS STAGE1_CFLAGS STAGE1_CXXFLAGS
unset CC_FOR_TARGET CXX_FOR_TARGET GCC_FOR_TARGET CPPFLAGS_FOR_TARGET
unset CFLAGS_FOR_TARGET CXXFLAGS_FOR_TARGET LDFLAGS_FOR_TARGET

if [[ -n "${NATIVE_GCC_DIR:-}" && -n "${NATIVE_GCC_WORK_DIR:-}" ]]; then
    install_dir="$NATIVE_GCC_DIR"
    work_dir="$NATIVE_GCC_WORK_DIR"
else
    component_dir="$("${PYTHON:-python3}" \
        "$SOURCE_DIR/scripts/whp-build/portable-build.py" \
        --print-component-dir gcc)" || exit 1
    install_dir="${NATIVE_GCC_DIR:-$component_dir/install}"
    work_dir="${NATIVE_GCC_WORK_DIR:-$component_dir/work}"
fi
for path in "$install_dir" "$work_dir"; do
    case "$path" in
        *[' ':]*) fail "GCC build paths cannot contain spaces or colons: $path" ;;
        /*/*) ;;
        *) fail "GCC build paths must be absolute: $path" ;;
    esac
done
[[ "$install_dir" != "$work_dir" ]] || fail 'GCC install and work directories must differ'

git_cmd="${GIT:-${WHP_GIT_SEED:-git}}"
whp_git_submodule_prepare "$SOURCE_DIR" toolchains/gcc "$git_cmd"
gcc_submodule="$SOURCE_DIR/toolchains/gcc"
gcc_revision="$("$git_cmd" -C "$gcc_submodule" rev-parse HEAD)"

seed_cc="$("$SEEDS_DIR/cc.sh" --print-cc)" || exit 1
seed_cxx="$("$SEEDS_DIR/cxx.sh" --print-cxx)" || exit 1

# Reuse the shared GMP/MPFR/MPC probe. It reads TOOLCHAIN_HOST_* settings.
TOOLCHAIN_HOST_CXX="$seed_cxx"
TOOLCHAIN_HOST_CPPFLAGS=
TOOLCHAIN_HOST_CXXFLAGS=
TOOLCHAIN_HOST_LDFLAGS=
POWERPC_GCC_MATH_MODE="${NATIVE_GCC_MATH_MODE:-auto}"
POWERPC_GCC_MATH_PREFIX="${NATIVE_GCC_MATH_PREFIX:-}"
case "$POWERPC_GCC_MATH_MODE" in
    auto|system|bundled) ;;
    *) fail "NATIVE_GCC_MATH_MODE must be auto, system or bundled: $POWERPC_GCC_MATH_MODE" ;;
esac
whp_gcc_math_select

# Static, position-independent C++ runtimes keep LLVM independent of this
# private prefix, including in LLVM's own shared libraries. libstdc++ ignores
# --with-pic when it is static only, so its flags must ask for -fPIC.
runtime_flags='-g -O2 -fPIC'

# Development snapshots treat warnings as errors from stage 2 on. That policy
# assumes full internal checking; with release checking, wide-int.h triggers a
# false -Wmaybe-uninitialized. The stage 2/3 comparison is unaffected.
configure_args=(
    "--prefix=$install_dir"
    "--with-pkgversion=WHP ${gcc_revision:0:12}"
    --enable-languages=c,c++
    --enable-bootstrap
    --disable-werror
    --enable-checking=release
    --enable-stage1-checking=release
    --disable-shared
    --disable-multilib
    --disable-nls
    --disable-lto
    --disable-plugin
    --disable-gcov
    --disable-libsanitizer
    --disable-libgomp
    --disable-libitm
    --disable-libvtv
    --disable-libssp
    --disable-libquadmath
    --disable-libstdcxx-pch
    --without-isl
    --without-zstd
    ${gcc_math_args[@]+"${gcc_math_args[@]}"}
)

marker="$install_dir/.whp-native-gcc"
expected_marker="$(
    printf '%s\n' \
        BOOTSTRAP_SCHEMA=1 \
        "GCC_GIT_COMMIT=$gcc_revision" \
        "HOST=$(uname -m)-$host_kernel" \
        "MATH=$gcc_math_identity" \
        "RUNTIME_FLAGS=$runtime_flags"
    printf 'CONFIGURE=%s\n' "${configure_args[@]}"
)"

# Require what LLVM needs from its host compiler: matching C and C++ drivers,
# current C++, 64-bit atomics, and no run-time dependency on this prefix.
native_gcc_is_usable()
(
    prefix="$1"
    cc="$prefix/bin/gcc"
    cxx="$prefix/bin/g++"
    [[ -x "$cc" && -x "$cxx" ]] || exit 1
    [[ "$("$cc" --version)" == *"WHP ${gcc_revision:0:12}"* ]] || exit 1
    [[ "$("$cc" -dumpfullversion)" == "$("$cxx" -dumpfullversion)" ]] || exit 1
    probe="$(mktemp -d "${TMPDIR:-/tmp}/whp-native-gcc.XXXXXX")" || exit 1
    trap 'rm -rf "$probe"' EXIT
    printf '%s\n' 'int whp_c_value(void) { return 40; }' > "$probe/value.c"
    cat > "$probe/main.cc" <<'SOURCE'
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>
extern "C" int whp_c_value(void);
int main()
{
    std::atomic<std::uint64_t> total{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 2; i++)
        threads.emplace_back([&] { total.fetch_add(1); });
    for (auto &thread : threads)
        thread.join();
    auto text = std::make_unique<std::string>("whp");
    try {
        throw 1;
    } catch (int) {
        return whp_c_value() + total.load() == 42 && text->size() == 3 ? 0 : 1;
    }
}
SOURCE
    "$cc" -O2 -fPIC -c "$probe/value.c" -o "$probe/value.o" || exit 1
    # Link every libstdc++ object, not only those one example happens to use.
    printf '%s\n' '#include <string>' \
        'std::string whp_name() { return "whp"; }' > "$probe/library.cc"
    "$cxx" -std=c++23 -O2 -fPIC -shared -pthread "$probe/library.cc" \
        -Wl,--whole-archive -l:libstdc++.a -Wl,--no-whole-archive \
        -o "$probe/library.so" || exit 1
    "$cxx" -std=c++23 -O2 -pthread "$probe/main.cc" "$probe/value.o" \
        -o "$probe/program" || exit 1
    "$probe/program" || exit 1
    for output in "$probe/program" "$probe/library.so"; do
        # Do not pipe: with pipefail, grep -q can end ldd early and hide a match.
        needed="$(LC_ALL=C ldd "$output")" || exit 1
        if grep -Eq 'libstdc\+\+|libgcc_s' <<< "$needed"; then
            printf 'error: %s still needs a shared GCC runtime\n' "${output##*/}" >&2
            exit 1
        fi
    done
)

if [[ "$force_rebuild" == 0 && -f "$marker" && "$(cat "$marker")" == "$expected_marker" ]] &&
   native_gcc_is_usable "$install_dir"; then
    printf 'WHP native GCC is current: %s\n' "$install_dir"
    printf '%s\n' "$install_dir" >&3
    exit 0
fi

make_cmd="$(whp_find_gnu_make)" || fail 'native GCC bootstrap requires GNU Make'
for tool in flex ldd tar; do
    command -v "$tool" >/dev/null 2>&1 || fail "native GCC bootstrap requires $tool"
done

mkdir -p "$(dirname "$install_dir")" "$work_dir"
lock_dir="$work_dir/.lock"
mkdir "$lock_dir" 2>/dev/null ||
    fail "another native GCC bootstrap is using $work_dir (stale? remove $lock_dir)"
stage_root=
trap 'rm -rf "$lock_dir" ${stage_root:+"$stage_root"}' EXIT

source_tree="$work_dir/gcc"
build_dir="$work_dir/build"
config_stamp="$build_dir/.whp-config"
# The pinned tree needs its own timestamps, so export it instead of building
# from the submodule checkout. Keep an interrupted build resumable, but never
# mix two revisions or configurations in one build tree.
whp_gnu_fork_export "$source_tree" "$gcc_submodule" "$gcc_revision" \
    ./contrib/gcc_update --touch ||
    fail 'could not export the pinned GCC fork'
if [[ "$gcc_math_kind" == bundled ]]; then
    (cd "$source_tree" && ./contrib/download_prerequisites --no-isl --no-gettext) ||
        fail 'could not prepare the bundled GCC math libraries'
fi

if [[ "$force_rebuild" == 1 || ! -f "$config_stamp" ||
      "$(cat "$config_stamp")" != "$expected_marker"$'\n'"SEED=$seed_cc $seed_cxx" ]]; then
    rm -rf "$build_dir"
    mkdir -p "$build_dir"
    (cd "$build_dir" && CC="$seed_cc" CXX="$seed_cxx" \
        CFLAGS_FOR_TARGET="$runtime_flags" CXXFLAGS_FOR_TARGET="$runtime_flags" \
        "$source_tree/configure" "${configure_args[@]}") ||
        fail 'native GCC configuration failed'
    printf '%s\n' "$expected_marker"$'\n'"SEED=$seed_cc $seed_cxx" > "$config_stamp"
fi

printf 'WHP native GCC: three-stage bootstrap of %s with %s (%s jobs)\n' \
    "${gcc_revision:0:12}" "$seed_cxx" "$JOBS"
# "lean" drops each stage once the next one no longer needs it. The target
# still compares stages 2 and 3 and fails if they differ.
make_args=(MAKEINFO=true WHP_GCC_DOCS=no)
"$make_cmd" -C "$build_dir" -j"$JOBS" "${make_args[@]}" \
    STAGE1_CFLAGS=-O2 STAGE1_CXXFLAGS=-O2 BOOT_CFLAGS=-O2 bootstrap-lean ||
    fail "native GCC bootstrap failed; rerun to resume in $build_dir"

# Install beside the old prefix and check the new one at its final path, since
# GCC locates its own files relative to the driver.
stage_root="$(mktemp -d "$(dirname "$install_dir")/.whp-gcc-stage.XXXXXX")"
"$make_cmd" -C "$build_dir" "${make_args[@]}" "DESTDIR=$stage_root" install-strip ||
    fail 'native GCC installation failed'
old_dir=
if [[ -e "$install_dir" ]]; then
    old_dir="$stage_root/old"
    mv "$install_dir" "$old_dir"
fi
mv "$stage_root$install_dir" "$install_dir"
if ! native_gcc_is_usable "$install_dir"; then
    rm -rf "$install_dir"
    [[ -z "$old_dir" ]] || mv "$old_dir" "$install_dir"
    # A completed but unusable build would only be installed again.
    rm -rf "$build_dir"
    fail 'the new native GCC failed its compile, link and run checks'
fi
printf '%s\n' "$expected_marker" > "$marker"
rm -rf "$build_dir"
printf 'WHP native GCC installed: %s\n' "$install_dir"
printf '%s\n' "$install_dir" >&3
