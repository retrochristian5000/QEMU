#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -P -- "$(dirname "$0")/../.." && pwd -P)
SEEDS_DIR=$root/seeds
. "$root/scripts/whp-build/archive-seed-session.sh"
unset AR_FOR_BUILD RANLIB_FOR_BUILD WHP_AR_SEED WHP_RANLIB_SEED
unset WHP_ARCHIVE_ROOT_AUTOMATIC WHP_ARCHIVE_ROOT_AR WHP_ARCHIVE_ROOT_RANLIB
unset WHP_GNU_AR_SEED WHP_LLVM_AR_SEED WHP_LLVM_RANLIB_SEED WHP_NATIVE_LLVM_ARCHIVE_PROVIDER
tmp=$(mktemp -d "${TMPDIR:-/tmp}/whp-ar-session.XXXXXX")
tmp=$(CDPATH= cd -P -- "$tmp" && pwd -P)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15
real_ar=$(/bin/sh "$SEEDS_DIR/ar.sh" --print-seed)
real_ranlib=$(WHP_AR_SEED="$real_ar" /bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed)
real_cc=$(/bin/sh "$SEEDS_DIR/cc.sh" --print-seed)
export WHP_TEST_AR=$real_ar WHP_TEST_RANLIB=$real_ranlib WHP_TEST_CC=$real_cc
mkdir "$tmp/first" "$tmp/second"
for dir in "$tmp/first" "$tmp/second"; do
    cat > "$dir/ar" <<'SH'
#!/bin/sh
exec "$WHP_TEST_AR" "$@"
SH
    cat > "$dir/ranlib" <<'SH'
#!/bin/sh
exec "$WHP_TEST_RANLIB" "$@"
SH
    cp "$dir/ar" "$dir/whp-test-ar"
    cp "$dir/ranlib" "$dir/whp-test-ranlib"
    chmod +x "$dir/"*
done
# Homebrew-style parent link may move, so resolve the directory now. Retain
# the executable's invocation basename, even for a multicall tool.
ln -s "$tmp/first" "$tmp/current"
WHP_AR_SEED="$tmp/current/ar" WHP_RANLIB_SEED="$tmp/current/ranlib"
export WHP_AR_SEED WHP_RANLIB_SEED
whp_archive_session_begin
[ "$AR_FOR_BUILD" = "$tmp/first/ar" ] && [ "$RANLIB_FOR_BUILD" = "$tmp/first/ranlib" ]
rm "$tmp/current"
ln -s "$tmp/second" "$tmp/current"
PATH="$tmp/second:$PATH"; export PATH
[ "$(/bin/sh "$SEEDS_DIR/ar.sh" --print-seed)" = "$tmp/first/ar" ]
[ "$(/bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed)" = "$tmp/first/ranlib" ]
[ "$WHP_ARCHIVE_ROOT_AUTOMATIC" = 0 ]

# A vanished selected executable cannot be silently replaced using PATH.
mv "$tmp/first/ar" "$tmp/first/ar.saved"
if /bin/sh "$SEEDS_DIR/ar.sh" --print-seed >/dev/null 2>&1; then exit 1; fi
mv "$tmp/first/ar.saved" "$tmp/first/ar"

# Explicit bare-name overrides are pinned before a later PATH prepend.
unset AR_FOR_BUILD RANLIB_FOR_BUILD
WHP_AR_SEED=whp-test-ar WHP_RANLIB_SEED=whp-test-ranlib
PATH="$tmp/first:$PATH"
whp_archive_session_begin
PATH="$tmp/second:$PATH"
[ "$(/bin/sh "$SEEDS_DIR/ar.sh" --print-seed)" = "$tmp/first/whp-test-ar" ]
[ "$(/bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed)" = "$tmp/first/whp-test-ranlib" ]

# An admitted automatic pair is reused even when a later compiler or PATH
# would otherwise choose a specialized provider.
unset WHP_AR_SEED WHP_RANLIB_SEED AR_FOR_BUILD RANLIB_FOR_BUILD
whp_archive_session_begin
[ "$WHP_ARCHIVE_ROOT_AUTOMATIC" = 1 ]
expected=$(printf '%s\n%s' "$AR_FOR_BUILD" "$RANLIB_FOR_BUILD")
cat > "$tmp/clang" <<'SH'
#!/bin/sh
if [ "${1:-}" = --version ]; then
    printf '%s\n' 'clang version 18.0.0'
    exit 0
fi
printf '%s\n' "$*" >> "$WHP_TEST_CC_LOG"
exec "$WHP_TEST_CC" "$@"
SH
chmod +x "$tmp/clang"
export WHP_TEST_CC_LOG="$tmp/compiler.log"
pair=$(/bin/sh "$root/scripts/whp-build/native-archive-pair.sh" "$tmp/clang")
[ "$expected" = "$pair" ]
grep -q -- '-c .*probe.c' "$WHP_TEST_CC_LOG"
grep -q -- 'libprobe.a' "$WHP_TEST_CC_LOG"
# Explicit specialist is a deliberate handoff, not an accidental conflict
# with the automatic generic pair.
cat > "$tmp/first/gar" <<'SH'
#!/bin/sh
if [ "${1:-}" = --version ]; then echo 'GNU ar (GNU Binutils) 2.44'; exit 0; fi
exec "$WHP_TEST_AR" "$@"
SH
cat > "$tmp/first/granlib" <<'SH'
#!/bin/sh
if [ "${1:-}" = --version ]; then echo 'GNU ranlib (GNU Binutils) 2.44'; exit 0; fi
exec "$WHP_TEST_RANLIB" "$@"
SH
chmod +x "$tmp/first/gar" "$tmp/first/granlib"
pair=$(WHP_GNU_AR_SEED="$tmp/first/gar" /bin/sh "$root/scripts/whp-build/native-archive-pair.sh" "$real_cc")
[ "$pair" = "$(printf '%s\n%s' "$tmp/first/gar" "$tmp/first/granlib")" ]
# A broken locked executable must fail instead of switching to PATH.
if WHP_AR_SEED="$tmp/does-not-exist" /bin/sh "$SEEDS_DIR/ar.sh" --print-seed >/dev/null 2>&1; then
    exit 1
fi

# With no root lock, forwarding follows the same admission rules as
# --print-seed. A broken first PATH entry cannot become the live archiver.
if [ "$(uname -s)" != Darwin ]; then
    unset WHP_AR_SEED WHP_RANLIB_SEED AR_FOR_BUILD RANLIB_FOR_BUILD
    mkdir "$tmp/broken"
    printf '#!/bin/sh\nexit 42\n' > "$tmp/broken/ar"
    chmod +x "$tmp/broken/ar"
    PATH="$tmp/broken:$PATH"
    printf 'int archive_session_test(void) { return 1; }\n' > "$tmp/member.c"
    "$real_cc" -c "$tmp/member.c" -o "$tmp/member.o"
    /bin/sh "$SEEDS_DIR/ar.sh" rcs "$tmp/probe.a" "$tmp/member.o"
    "$real_ar" t "$tmp/probe.a" | grep -q '^member.o$'
fi
printf '%s\n' 'Archive session: physical prefix, PATH handoff, actual compiler, specialist override and broken provider passed'
