#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/whp-homebrew-refresh.XXXXXX")"
trap 'rm -rf "$TMP_ROOT"' EXIT

formulae="$TMP_ROOT/formulae.txt"
fake_brew="$TMP_ROOT/brew"
cat > "$fake_brew" <<'EOF'
#!/bin/sh
set -eu
if [ "$#" -eq 3 ] && [ "$1" = list ] && [ "$2" = --formula ] && [ "$3" = --versions ]; then
    cat "$WHP_TEST_BREW_FORMULAE"
    exit "${WHP_TEST_BREW_EXIT:-0}"
fi
exit 2
EOF
chmod +x "$fake_brew"
export WHP_TEST_BREW_FORMULAE="$formulae"
export WHP_HOMEBREW_BREW="$fake_brew"

source "$ROOT/scripts/whp-build/homebrew-deps.bash"

# Verify the actual opt relationship; a different installed keg must
# not be silently substituted for the one selected by pkg-config.
fake_prefix="$TMP_ROOT/brew[fixture]"
active="$fake_prefix/Cellar/libslirp/4.10.0"
inactive="$fake_prefix/Cellar/libslirp/4.9.3"
ssl="$fake_prefix/Cellar/openssl@3/3.6.0"
unlinked="$fake_prefix/Cellar/unlinked/1"
mkdir -p "$active" "$inactive" "$ssl" "$unlinked" "$fake_prefix/opt"
ln -s "$active" "$fake_prefix/opt/libslirp"
ln -s "$ssl" "$fake_prefix/opt/openssl@3"
fake_pkg_config="$TMP_ROOT/pkg-config"
cat > "$fake_pkg_config" <<'EOF'
#!/bin/sh
printf '%s\n' "$WHP_TEST_PC_OUTPUT"
exit "${WHP_TEST_PC_EXIT:-0}"
EOF
chmod +x "$fake_pkg_config"
wrapper="$ROOT/scripts/whp-build/pkg-config-homebrew.bash"
normalize()
(
    unset PKG_CONFIG_SYSROOT_DIR
    HOMEBREW_PREFIX="$fake_prefix" WHP_REAL_PKG_CONFIG="$fake_pkg_config" \
        WHP_TEST_PC_OUTPUT="$1" "$wrapper" --cflags --libs libslirp
)
assert_paths()
{
    local actual
    actual=$(normalize "$1")
    [[ "$actual" == "$2" ]] || {
        printf 'unexpected pkg-config result:\n%s\nexpected:\n%s\n' "$actual" "$2" >&2
        return 1
    }
}
opt="$fake_prefix/opt/libslirp"
assert_paths "-I$active/include -L$active/lib -lslirp" "-I$opt/include -L$opt/lib -lslirp"
assert_paths "-I$inactive/include" "-I$inactive/include"
assert_paths "-I$inactive/include -L$active/lib"$'\n'"$ssl/lib/pkgconfig" \
             "-I$inactive/include -L$opt/lib"$'\n'"$fake_prefix/opt/openssl@3/lib/pkgconfig"
assert_paths "$unlinked/lib" "$unlinked/lib"
assert_paths "-I/sysroot$active/include" "-I/sysroot$active/include"
assert_paths "-I/usr/include -L/custom/lib" "-I/usr/include -L/custom/lib"
assert_paths '' ''
scoped=$(HOMEBREW_PREFIX="$fake_prefix" WHP_REAL_PKG_CONFIG="$fake_pkg_config" \
    PKG_CONFIG_SYSROOT_DIR=/sysroot WHP_TEST_PC_OUTPUT="-I$active/include" "$wrapper" --cflags)
[[ "$scoped" == "-I$active/include" ]]
if failed=$(HOMEBREW_PREFIX="$fake_prefix" WHP_REAL_PKG_CONFIG="$fake_pkg_config" \
        WHP_TEST_PC_OUTPUT=bad WHP_TEST_PC_EXIT=7 "$wrapper" --cflags); then
    printf 'error: wrapper accepted a failing pkg-config\n' >&2
    exit 1
else
    [[ "$?" == 7 && -z "$failed" ]]
fi

# QEMU's Homebrew path normalization must not replace the separately
# selected build-machine pkg-config used by firmware/bootstrap tools.
(
    SOURCE_DIR="$ROOT"
    HOST_OS=Darwin
    WHP_MACOS_DEPENDENCY_PROVIDER=homebrew
    PKG_CONFIG="$fake_pkg_config"
    PKG_CONFIG_FOR_BUILD="$fake_pkg_config"
    whp_prepare_homebrew_pkg_config
    [[ "$PKG_CONFIG" == "$ROOT/scripts/whp-build/pkg-config-homebrew.bash" ]]
    [[ "$PKG_CONFIG_FOR_BUILD" == "$fake_pkg_config" ]]
    [[ "$WHP_REAL_PKG_CONFIG" == "$fake_pkg_config" ]]
)

fake_source="$TMP_ROOT/source"
fake_build="$TMP_ROOT/build"
mkdir -p "$fake_source/scripts" "$fake_build"
cp "$ROOT/scripts/check-c-standard.py" "$fake_source/scripts/check-c-standard.py"
cat > "$fake_source/configure" <<'EOF'
#!/bin/sh
set -eu
count_file="$PWD/configure-count"
count=0
if [ -f "$count_file" ]; then
    count="$(cat "$count_file")"
fi
count=$((count + 1))
printf '%s\n' "$count" > "$count_file"
touch build.ninja
EOF
chmod +x "$fake_source/configure"

SOURCE_DIR="$fake_source"
BUILD_DIR="$fake_build"
HOST_OS=Darwin
PROCESS_ARCH=arm64
PHYSICAL_ARCH=arm64
HOST_ARCH=arm64
ROSETTA_TRANSLATED=0
MACOS_ALLOW_ROSETTA=0
MACOS_VERIFY_TOOLCHAIN=0
MACOS_ALLOW_NONCLANG=0
MACOS_ALLOW_COMPILER_CONFIG=0
MACOS_COMPILER_MANIFEST=disabled
MACOS_COMPILER_MANIFEST_SIGNATURE=disabled
MACOS_LTO_MANIFEST=disabled
MACOS_LTO_MANIFEST_SIGNATURE=disabled
CC_FOR_BUILD=cc
CXX_FOR_BUILD=c++
OBJC_FOR_BUILD=cc
STRIP_FOR_BUILD=strip
PKG_CONFIG_FOR_BUILD=pkg-config
CC=cc
CXX=c++
OBJC=cc
CFLAGS=
CXXFLAGS=
OBJCFLAGS=
CPPFLAGS=
LDFLAGS=
DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
SDKROOT=/tmp/MacOSX.sdk
MACOS_SDK_VERSION=15.0
MACOSX_DEPLOYMENT_TARGET=14.0
PKG_CONFIG=pkg-config
PKG_CONFIG_PATH=/opt/homebrew/lib/pkgconfig
PKG_CONFIG_PATH_FOR_BUILD="$PKG_CONFIG_PATH"
HOMEBREW_PREFIX=/opt/homebrew
MAKE_CMD=make
NINJA_CMD=ninja
PYTHON=python3
QEMU_C_STANDARD=gnu11
QEMU_CXX_STANDARD=gnu++23
QEMU_TARGET_LIST=
QEMU_HOST_LTO=auto
BUILD_OPENBIOS=0
OPENBIOS_CROSS_COMPILE=
BOOTSTRAP_POWERPC_TOOLCHAIN=0
POWERPC_TOOLCHAIN_COMPILER=clang
POWERPC_TOOLCHAIN_SOURCE_MODE=release
POWERPC_TOOLCHAIN_DIR="$TMP_ROOT/powerpc-elf"
CONFIG_MAC_NEWWORLD=y
CONFIG_MAC_OLDWORLD=y
WHP_INCREMENTAL_BUILD=1
configure_args=(--disable-system --disable-tools)

source "$ROOT/scripts/whp-build/configure.bash"

# Model build.sh's early ownership claim before dependency markers are written.
whp_configure_validate_build_tree_owner

printf '%s\n' \
    'glib 2.86.0' \
    'libslirp 4.9.3' \
    'pixman 0.46.4' > "$formulae"
old_signature="$(whp_homebrew_dependency_signature "$fake_brew")"
whp_refresh_homebrew_dependency_identity
whp_configure_build
first_count="$(cat "$BUILD_DIR/configure-count")"

# A failed provider query must not replace the previous inventory or
# accidentally mark an otherwise healthy build tree stale.
cp "$BUILD_DIR/.whp-homebrew-deps" "$TMP_ROOT/known-inventory"
export WHP_TEST_BREW_EXIT=7
if whp_refresh_homebrew_dependency_identity; then
    printf 'error: failed brew inventory accepted\n' >&2
    exit 1
fi
cmp "$TMP_ROOT/known-inventory" "$BUILD_DIR/.whp-homebrew-deps"
unset WHP_TEST_BREW_EXIT

# An unchanged Homebrew inventory must not churn configure.
whp_refresh_homebrew_dependency_identity
whp_configure_build
stable_count="$(cat "$BUILD_DIR/configure-count")"

printf '%s\n' \
    'glib 2.86.0' \
    'libslirp 4.10.0' \
    'pixman 0.46.4' > "$formulae"
new_signature="$(whp_homebrew_dependency_signature "$fake_brew")"
whp_refresh_homebrew_dependency_identity

if ! grep -Fq 'WHP_HOMEBREW_DEPENDENCIES_STALE=' "$BUILD_DIR/.whp-config"; then
    printf 'error: Homebrew upgrade did not mark the QEMU config stale\n' >&2
    exit 1
fi

whp_configure_build
second_count="$(cat "$BUILD_DIR/configure-count")"

if grep -Fq 'WHP_HOMEBREW_DEPENDENCIES_STALE=' "$BUILD_DIR/.whp-config"; then
    printf 'error: one-shot Homebrew stale marker survived successful configure\n' >&2
    exit 1
fi

if [[ -z "$old_signature" || -z "$new_signature" ||
      "$old_signature" == "$new_signature" ]]; then
    printf 'error: libslirp upgrade did not change the Homebrew signature\n' >&2
    exit 1
fi
if [[ "$first_count" != 1 || "$stable_count" != 1 || "$second_count" != 2 ]]; then
    printf '%s\n' \
        'error: Homebrew dependency refresh did not reconfigure exactly once.' \
        "first=$first_count stable=$stable_count upgraded=$second_count" >&2
    exit 1
fi

if ! grep -Fq 'FORMULA=libslirp 4.10.0' "$BUILD_DIR/.whp-homebrew-deps"; then
    printf 'error: Homebrew dependency manifest did not record upgraded libslirp\n' >&2
    exit 1
fi

# Existing trees created before the Homebrew manifest must also reconfigure
# once; otherwise the user's current stale Cellar path survives this upgrade.
legacy_build="$TMP_ROOT/legacy-build"
mkdir -p "$legacy_build"
printf 'SOURCE_DIR=%s\nQEMU_TARGET_LIST=ppc-softmmu\n' "$fake_source" > "$legacy_build/.whp-config"
touch "$legacy_build/build.ninja"
BUILD_DIR="$legacy_build"
whp_refresh_homebrew_dependency_identity
if ! grep -Fq 'WHP_HOMEBREW_DEPENDENCIES_STALE=' "$BUILD_DIR/.whp-config"; then
    printf 'error: pre-manifest build tree was not marked stale on first refresh\n' >&2
    exit 1
fi

# MacPorts must refresh Meson dependency identity after installed-port changes.
ports="$TMP_ROOT/ports.txt"
fake_port="$TMP_ROOT/port"
cat > "$fake_port" <<'EOF'
#!/bin/sh
[ "$1" = -q ] && [ "$2" = installed ] || exit 2
cat "$WHP_TEST_MACPORTS_INSTALLED"
EOF
chmod +x "$fake_port"
export WHP_TEST_MACPORTS_INSTALLED="$ports"
export WHP_MACPORTS_PORT="$fake_port"
printf '%s\n' '  glib2 @2.82.0_0 (active)' '  pixman @0.44.0_0 (active)' > "$ports"
WHP_MACOS_DEPENDENCY_PROVIDER=macports
MACPORTS_PREFIX=/opt/local
HOMEBREW_PREFIX=
PKG_CONFIG_PATH=/opt/local/lib/pkgconfig
PKG_CONFIG_PATH_FOR_BUILD="$PKG_CONFIG_PATH"
BUILD_DIR="$TMP_ROOT/macports-build"
mkdir -p "$BUILD_DIR"
whp_configure_validate_build_tree_owner
port_first="$(whp_macports_dependency_signature "$fake_port")"
whp_refresh_macos_dependency_identity
whp_configure_build
port_count_first="$(cat "$BUILD_DIR/configure-count")"
whp_refresh_macos_dependency_identity
whp_configure_build
port_count_stable="$(cat "$BUILD_DIR/configure-count")"
printf '%s\n' '  glib2 @2.84.0_0 (active)' '  pixman @0.44.0_0 (active)' > "$ports"
port_second="$(whp_macports_dependency_signature "$fake_port")"
whp_refresh_macos_dependency_identity
grep -Fq 'WHP_MACPORTS_DEPENDENCIES_STALE=' "$BUILD_DIR/.whp-config"
whp_configure_build
port_count_changed="$(cat "$BUILD_DIR/configure-count")"
if [[ "$port_first" == "$port_second" ||
      "$port_count_first" != 1 || "$port_count_stable" != 1 ||
      "$port_count_changed" != 2 ]]; then
    printf 'error: MacPorts inventory refresh did not reconfigure once\n' >&2
    exit 1
fi
if grep -Fq 'WHP_MACPORTS_DEPENDENCIES_STALE=' "$BUILD_DIR/.whp-config"; then
    printf 'error: MacPorts stale marker survived configure\n' >&2
    exit 1
fi
grep -Fq 'PACKAGE=  glib2 @2.84.0_0 (active)' "$BUILD_DIR/.whp-macports-deps"

printf 'Homebrew and MacPorts dependency refresh: PASS (%s -> %s)\n' \
    "$old_signature" "$new_signature"
