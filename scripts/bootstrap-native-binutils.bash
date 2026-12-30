#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Source-built native Mach-O archive tools only. GNU GAS/ld remain ELF-side.
set -euo pipefail
root=$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
arch=${WHP_NATIVE_BINUTILS_ARCH:-arm64e}
[[ "$(uname -s)" == Darwin && "$(uname -m)" == arm64* ]] || {
    echo 'error: native Binutils Mach-O bootstrap requires Apple Silicon macOS' >&2; exit 1;
}
case "$arch" in arm64|arm64e) ;; *) echo "error: invalid native Binutils ABI: $arch" >&2; exit 2;; esac
: "${BUILD_DIR:?BUILD_DIR required}"
[[ "$BUILD_DIR" == /* ]] || exit 2
cc=${CC_FOR_BUILD:-$(/bin/sh "$root/seeds/cc.sh" --print-seed)}
cxx=${CXX_FOR_BUILD:-$(/bin/sh "$root/seeds/cxx.sh" --print-cxx)}
ar=${AR_FOR_BUILD:-$(/bin/sh "$root/seeds/ar.sh" --print-seed)}
ranlib=${RANLIB_FOR_BUILD:-$(WHP_AR_SEED="$ar" /bin/sh "$root/seeds/ranlib.sh" --print-seed)}
make_cmd=${MAKE_CMD:-$(/bin/sh "$root/seeds/make.sh" --print-seed)}
git_cmd=${WHP_GIT_SEED:-$(/bin/sh "$root/seeds/git.sh" --print-seed)}
for exe in "$cc" "$cxx" "$ar" "$ranlib" "$make_cmd" "$git_cmd"; do
    [[ "$exe" == /* && -x "$exe" ]] || { echo "error: invalid native Binutils seed: $exe" >&2; exit 1; }
done
[[ "$("$make_cmd" --version)" == 'GNU Make '* ]] || exit 1
source "$root/scripts/whp-build/macos-developer-tools.sh"
sdk=$(whp_apple_select_sdk) || exit 1
deployment=${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1,2)}
[[ -d "$sdk" && "$deployment" =~ ^[0-9]+\.[0-9]+(\.[0-9]+)?$ ]] || exit 1
release=$(uname -r)
host=aarch64-apple-darwin$release
[[ "$arch" != arm64e ]] || host=arm64e-apple-darwin$release
# BFD's Mach-O AArch64 reader understands ARM64 objects. Do not advertise
# authenticated relocation writing, GNU Mach-O GAS or GNU Mach-O ld.
target=aarch64-apple-darwin
gitlink=$("$git_cmd" -C "$root" ls-tree HEAD -- toolchains/binutils-gdb)
re='^160000[[:space:]]commit[[:space:]]([0-9a-f]{40})[[:space:]]toolchains/binutils-gdb$'
[[ "$gitlink" =~ $re ]] || { echo 'error: missing pinned Binutils gitlink' >&2; exit 1; }
revision=${BASH_REMATCH[1]}
identity=$(
    printf '%s\n' schema=1 "$revision" "$host" "$target" "$sdk" "$deployment"
    xcrun --sdk macosx --show-sdk-version
    for exe in "$cc" "$cxx" "$ar" "$ranlib" "$make_cmd"; do
        printf '%s\n' "$exe"
        cksum "$exe"
    done
)
digest=$(printf '%s\n' "$identity" | shasum -a 256 | awk '{print $1}')
base="$BUILD_DIR/deps/native-binutils"
mkdir -p "$base"
[[ ! -L "$base" ]] || exit 1
prefix="$base/$arch-$digest"
flags=(-arch "$arch" -isysroot "$sdk" "-mmacosx-version-min=$deployment")
verify_tools()
{
    local dir=$1 tool
    for tool in ar ranlib; do
        [[ -x "$dir/bin/$tool" && "$(xcrun lipo -archs "$dir/bin/$tool")" == "$arch" ]] || return 1
        LC_ALL=C "$dir/bin/$tool" --version >/dev/null || return 1
    done
    local probe=(--bootstrap-probe --clang "$cc" --ar "$dir/bin/ar" --ranlib "$dir/bin/ranlib"
                 --sdkroot "$sdk" --deployment-target "$deployment")
    # Plain arm64 build hosts may link but not execute third-party arm64e
    # programs. The arm64e promotion path always requires native run success.
    [[ "$arch" == arm64e ]] || probe+=(--link-only)
    "${PYTHON:-python3}" "$root/scripts/tests/test-llvm-ar-arm64e.py" "${probe[@]}" >&2 || return 1
    WHP_CC_SEED="$cc" WHP_AR_SEED="$dir/bin/ar" AR_FOR_BUILD= \
        /bin/sh "$root/seeds/ar.sh" --print-seed >/dev/null || return 1
    WHP_CC_SEED="$cc" WHP_AR_SEED="$dir/bin/ar" WHP_RANLIB_SEED="$dir/bin/ranlib" \
        AR_FOR_BUILD= RANLIB_FOR_BUILD= /bin/sh "$root/seeds/ranlib.sh" --print-seed >/dev/null || return 1
}
replace_owned=0
if [[ -e "$prefix" || -L "$prefix" ]]; then
    if [[ -L "$prefix" || -L "$prefix/.whp-native-binutils" ||
          ! -f "$prefix/.whp-native-binutils" ||
          "$(cat "$prefix/.whp-native-binutils")" != "$identity" ]]; then
        echo "error: refusing unowned native Binutils prefix: $prefix" >&2; exit 1
    fi
    if verify_tools "$prefix"; then
        printf '%s\n' "$prefix"; exit 0
    fi
    replace_owned=1
fi
lock="$prefix.lock"
mkdir "$lock" || { echo "error: native Binutils build already locked: $lock" >&2; exit 1; }
work=
trap '[[ -z "$work" ]] || rm -rf -- "$work"; rmdir "$lock"' EXIT
work=$(mktemp -d "$base/.build.XXXXXX")
mkdir "$work/source" "$work/build" "$work/install"
# Confirm selected host compiler can produce and execute the actual ABI before
# Autoconf. No plain-arm64 fallback under an explicit arm64e request.
printf 'int main(void) { return 0; }\n' > "$work/host.c"
"$cc" "${flags[@]}" "$work/host.c" -o "$work/host"
[[ "$(xcrun lipo -archs "$work/host")" == "$arch" ]] || exit 1
"$work/host" || { echo "error: this macOS cannot execute $arch host programs" >&2; exit 1; }
sub="$root/toolchains/binutils-gdb"
if [[ ! -e "$sub/.git" ]]; then
    "$git_cmd" -C "$root" submodule update --init --depth 1 -- toolchains/binutils-gdb >&2
fi
"$git_cmd" -C "$sub" cat-file -e "$revision^{commit}"
"$git_cmd" -C "$sub" archive "$revision" | tar -xf - -C "$work/source"
# Native tools are produced by the independent compiler/root archive pair.
# Preserve their exact paths and avoid inheriting QEMU's artifact flags.
(
    cd "$work/build"
    flag_string=$(printf '%q ' "${flags[@]}")
    env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS -u CPATH -u LIBRARY_PATH \
        -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH -u COMPILER_PATH -u GCC_EXEC_PREFIX \
        -u MAKEFLAGS -u MFLAGS -u CONFIG_SITE -u AS -u LD -u NM -u STRIP \
        CC="$cc" CXX="$cxx" CC_FOR_BUILD="$cc" CXX_FOR_BUILD="$cxx" \
        AR="$ar" RANLIB="$ranlib" AR_FOR_BUILD="$ar" RANLIB_FOR_BUILD="$ranlib" \
        CFLAGS="$flag_string" CXXFLAGS="$flag_string" LDFLAGS="$flag_string" \
        /bin/sh "$work/source/configure" --build="$host" --host="$host" --target="$target" \
          --disable-gdb --disable-gdbserver --disable-gprofng --disable-gold \
          --disable-gas --disable-ld --disable-sim --disable-nls --disable-werror \
          --disable-shared --enable-static --with-system-zlib --without-zstd
    env -u MAKEFLAGS -u MFLAGS "$make_cmd" -j"${JOBS:-2}" MAKEINFO=true INFO_DEPS= MANS= man_MANS= all-binutils
) >&2
mkdir "$work/install/bin"
# Install only the native archive/indexer, preserving multicall names.
cp -L "$work/build/binutils/ar" "$work/install/bin/ar"
cp -L "$work/build/binutils/ranlib" "$work/install/bin/ranlib"
verify_tools "$work/install"
printf '%s\n' "$identity" > "$work/install/.whp-native-binutils"
if [[ "$replace_owned" == 1 ]]; then
    mv "$prefix" "$work/previous"
    if ! mv "$work/install" "$prefix"; then
        mv "$work/previous" "$prefix"
        exit 1
    fi
else
    mv "$work/install" "$prefix"
fi
printf '%s\n' "$prefix"
