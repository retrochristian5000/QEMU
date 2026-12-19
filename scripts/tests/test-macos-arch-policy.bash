#!/usr/bin/env bash

set -euo pipefail

# Keep the actual failed assertion visible even for bare [[ ]] checks
# that normally exit silently under set -e.
trap 'status=$?; printf "macOS ABI policy regression at line %s: %s (exit %s)\n" "$LINENO" "$BASH_COMMAND" "$status" >&2' ERR

SOURCE_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/whp-macos-arch-test.XXXXXX")"
trap 'rm -rf "$TEST_DIR"' EXIT

FAKE_CLANG="$TEST_DIR/clang"
TEST_COMPILER_LOG="$TEST_DIR/compiler.log"
export TEST_COMPILER_LOG

cat > "$FAKE_CLANG" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
printf '%s\n' "$*" >> "${TEST_COMPILER_LOG:?}"
source_text="$(cat)"
# The fake driver cannot preprocess, so require the regression fixture to
# contain ABI feature checks before simulating Clang's accept/reject decision.
[[ "$source_text" == *'__arm64e__'* &&
   "$source_text" == *'__PTRAUTH__'* &&
   "$source_text" == *'__has_feature(ptrauth_calls)'* &&
   "$source_text" == *'int (*volatile callback)(void)'* ]] || exit 1
if [[ " $* " == *' -arch arm64e '* &&
      "${TEST_ARM64E_PTRAUTH:-1}" != 1 ]]; then
    exit 1
fi
if [[ " $* " == *' -arch arm64e '* && "${TEST_ARM64E_SUPPORTED:-1}" != 1 ]]; then
    exit 1
fi
if [[ " $* " == *' -x c++ '* && "${TEST_ARM64E_CXX_SUPPORTED:-1}" != 1 ]]; then
    exit 1
fi
out=''
while (($#)); do
    if [[ "$1" == -o && $# -ge 2 ]]; then
        out="$2"
        shift 2
        continue
    fi
    shift
done
if [[ -n "$out" && "$out" != /dev/null ]]; then
    printf '%s\n' '#!/bin/sh' 'exit "${TEST_ARM64E_RUNTIME:-0}"' > "$out"
    chmod +x "$out"
fi
EOF
chmod +x "$FAKE_CLANG"

# The selector is intentionally sourceable: the macOS wrapper and the native
# LLVM bootstrap can share one Apple architecture policy without conflating
# arm64e with a separate LLVM backend.
source "$SOURCE_DIR/scripts/macos-arch-policy.bash"

# Default auto uses the process's native ABI with no speculative probing.
: > "$TEST_COMPILER_LOG"
selected="$(WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]
[[ ! -s "$TEST_COMPILER_LOG" ]]

# Optional ARM64e promotion requires C and C++ PAC compile/link/run probes.
: > "$TEST_COMPILER_LOG"
selected="$(WHP_MACOS_AUTO_ARM64E=1 TEST_ARM64E_SUPPORTED=1 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64e ]]
grep -Fq -- '-x c -' "$TEST_COMPILER_LOG"
grep -Fq -- '-x c++ -' "$TEST_COMPILER_LOG"

# A malformed opt-in must fail instead of silently changing ABI policy.
if WHP_MACOS_AUTO_ARM64E=invalid WHP_MACOS_ARCH=auto \
        whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 \
        >"$TEST_DIR/invalid-auto.out" 2>"$TEST_DIR/invalid-auto.err"; then
    printf 'error: invalid ARM64e auto preference was accepted\n' >&2
    exit 1
fi
grep -Fq 'WHP_MACOS_AUTO_ARM64E must be 0 or 1' "$TEST_DIR/invalid-auto.err"

# An unusable macOS runtime must fall back even if compilation works.
selected="$(WHP_MACOS_AUTO_ARM64E=1 TEST_ARM64E_RUNTIME=1 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]

# An incorrect ABI on either compiler must also fall back.
selected="$(WHP_MACOS_AUTO_ARM64E=1 TEST_ARM64E_PTRAUTH=0 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]
selected="$(WHP_MACOS_AUTO_ARM64E=1 TEST_ARM64E_CXX_SUPPORTED=0 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]

# An LLD linker without the authenticated-fixup opt-in is never auto-selected.
: > "$TEST_COMPILER_LOG"
selected="$(WHP_MACOS_AUTO_ARM64E=1 NATIVE_LLVM_LDFLAG=-fuse-ld=lld WHP_ARM64E_USE_LLD=0 \
    WHP_MACOS_ARCH=auto whp_select_macos_arch \
    "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]
[[ ! -s "$TEST_COMPILER_LOG" ]]

# ASan retains the established arm64 lane in automatic mode.
: > "$TEST_COMPILER_LOG"
selected="$(WHP_MACOS_AUTO_ARM64E=1 QEMU_ASAN=1 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]
[[ ! -s "$TEST_COMPILER_LOG" ]]

# UBSan also requires a matching compiler-rt runtime, unlike an ordinary
# arm64e C/C++ link. Do not promote auto to arm64e under UBSan.
: > "$TEST_COMPILER_LOG"
selected="$(WHP_MACOS_AUTO_ARM64E=1 QEMU_UBSAN=1 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64 ]]
[[ ! -s "$TEST_COMPILER_LOG" ]]

# A requested arm64e UBSan ABI must have a matching Clang runtime slice.
UBSAN_RESOURCE="$TEST_DIR/clang-resource"
UBSAN_RUNTIME="$UBSAN_RESOURCE/lib/darwin/libclang_rt.ubsan_osx_dynamic.dylib"
mkdir -p "$(dirname "$UBSAN_RUNTIME")"
printf 'fake compiler-rt dylib\n' > "$UBSAN_RUNTIME"
FAKE_RESOURCE_CLANG="$TEST_DIR/ubsan-resource-clang"
cat > "$FAKE_RESOURCE_CLANG" <<'EOF'
#!/bin/sh
test "$1" = -print-resource-dir || exit 1
printf '%s\n' "$UBSAN_RESOURCE"
EOF
chmod +x "$FAKE_RESOURCE_CLANG"
FAKE_LIPO="$TEST_DIR/ubsan-lipo"
cat > "$FAKE_LIPO" <<'EOF'
#!/bin/sh
test "$1" = -archs || exit 1
printf '%s\n' "$UBSAN_TEST_SLICES"
EOF
chmod +x "$FAKE_LIPO"
export UBSAN_RESOURCE
UBSAN_TEST_SLICES=arm64e whp_macos_verify_ubsan_abi \
    "$FAKE_RESOURCE_CLANG" "$FAKE_LIPO" arm64e
if UBSAN_TEST_SLICES=arm64 whp_macos_verify_ubsan_abi \
        "$FAKE_RESOURCE_CLANG" "$FAKE_LIPO" arm64e \
        >"$TEST_DIR/ubsan.out" 2>"$TEST_DIR/ubsan.err"; then
    printf '%s\n' 'error: arm64e UBSan wrongly accepted arm64-only runtime' >&2
    exit 1
fi
grep -Fq 'UBSan runtime lacks arm64e ABI' "$TEST_DIR/ubsan.err"
rm "$UBSAN_RUNTIME"
if UBSAN_TEST_SLICES=arm64e whp_macos_verify_ubsan_abi \
        "$FAKE_RESOURCE_CLANG" "$FAKE_LIPO" arm64e \
        >"$TEST_DIR/ubsan.out" 2>"$TEST_DIR/ubsan.err"; then
    printf '%s\n' 'error: arm64e UBSan wrongly accepted a missing runtime' >&2
    exit 1
fi
grep -Fq 'matching compiler-rt UBSan dylib is missing' "$TEST_DIR/ubsan.err"

# Explicit arm64e requires both frontends but remains link-only.
: > "$TEST_COMPILER_LOG"
selected="$(TEST_ARM64E_SUPPORTED=1 TEST_ARM64E_RUNTIME=1 WHP_MACOS_ARCH=arm64e \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64e ]]
grep -Fq -- '-arch arm64e' "$TEST_COMPILER_LOG"
grep -Fq -- '-x c -' "$TEST_COMPILER_LOG"
grep -Fq -- '-x c++ -' "$TEST_COMPILER_LOG"

if TEST_ARM64E_CXX_SUPPORTED=0 WHP_MACOS_ARCH=arm64e \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG" \
        >"$TEST_DIR/explicit-cxx.out" 2>"$TEST_DIR/explicit-cxx.err"; then
    printf 'error: explicit arm64e accepted an incompatible C++ compiler\n' >&2
    exit 1
fi
grep -Fq 'selected C++ compiler cannot link it' "$TEST_DIR/explicit-cxx.err"

# A driver accepting -arch arm64e without the arm64e call-authentication ABI
# is not a valid compiler for the explicit development lane.
if TEST_ARM64E_PTRAUTH=0 WHP_MACOS_ARCH=arm64e \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 \
        >"$TEST_DIR/no-ptrauth.out" 2>"$TEST_DIR/no-ptrauth.err"; then
    printf '%s\n' 'error: arm64e without authenticated calls unexpectedly succeeded' >&2
    exit 1
fi
grep -Fq 'requested arm64e' "$TEST_DIR/no-ptrauth.err"

if TEST_ARM64E_SUPPORTED=0 WHP_MACOS_ARCH=arm64e \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 \
        >"$TEST_DIR/explicit.out" 2>"$TEST_DIR/explicit.err"; then
    printf '%s\n' 'error: explicit arm64e unexpectedly succeeded' >&2
    exit 1
fi
grep -Fq 'requested arm64e' "$TEST_DIR/explicit.err"

: > "$TEST_COMPILER_LOG"
selected="$(TEST_ARM64E_SUPPORTED=1 WHP_MACOS_ARCH=auto \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 x86_64 "$FAKE_CLANG")"
[[ "$selected" == x86_64 ]]
[[ ! -s "$TEST_COMPILER_LOG" ]]

if WHP_MACOS_ARCH=bogus \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 \
        >/dev/null 2>"$TEST_DIR/invalid.err"; then
    printf '%s\n' 'error: invalid architecture policy unexpectedly succeeded' >&2
    exit 1
fi
grep -Fq 'WHP_MACOS_ARCH must be auto, arm64, arm64e, or x86_64' \
    "$TEST_DIR/invalid.err"

: > "$TEST_COMPILER_LOG"
selected="$(NATIVE_LLVM_LDFLAG=-fuse-ld=lld \
    TEST_ARM64E_SUPPORTED=1 WHP_MACOS_ARCH=arm64e \
    whp_select_macos_arch "$FAKE_CLANG" /tmp/MacOSX.sdk 15.0 arm64 "$FAKE_CLANG")"
[[ "$selected" == arm64e ]]
grep -Fq -- '-fuse-ld=lld' "$TEST_COMPILER_LOG"

# Validate both Clang driver commands and flags against one selected linker.
# Each fixture uses an isolated environment: no user's compiler flags leak in.
audit_linker_flags()
{
    (
        local kind="$1"
        local variable="${2:-}"
        local setting="${3:-}"
        CC=clang
        CXX=clang++
        OBJC=clang
        CFLAGS=
        CXXFLAGS=
        OBJCFLAGS=
        CPPFLAGS=
        LDFLAGS=
        QEMU_ASAN=n
        NATIVE_LLVM_DIR=/mock/llvm
        if [[ "$kind" == lld ]]; then
            LD=/mock/llvm/bin/ld64.lld
            NATIVE_LLVM_LDFLAG=-fuse-ld=lld
            WHP_MACOS_ARCH=arm64
        else
            LD=/mock/Apple/ld
            NATIVE_LLVM_LDFLAG=
            WHP_MACOS_ARCH=arm64e
        fi
        if [[ -n "$variable" ]]; then
            printf -v "$variable" '%s' "$setting"
        fi
        whp_macos_audit_linker_driver_flags
    )
}

audit_linker_flags apple
# Inherited Homebrew LD does not override the Clang driver.
audit_linker_flags apple LD '/opt/homebrew/bin/ld64.lld'
audit_linker_flags apple LD 'ld64.lld'
# Managed native LLD must still match its own installation exactly.
if audit_linker_flags lld LD '/opt/homebrew/bin/ld64.lld' \
    >"$TEST_DIR/linker.out" 2>"$TEST_DIR/linker.err"; then
    printf 'error: native LLD accepted an unrelated Homebrew LD\n' >&2
    exit 1
fi
grep -Fq 'disagrees with LD' "$TEST_DIR/linker.err"
audit_linker_flags lld LDFLAGS '-fuse-ld=lld'
audit_linker_flags lld CC 'clang -fuse-ld=lld'
audit_linker_flags lld CXX 'clang++ --ld-path=/mock/llvm/bin/ld64.lld'
for variable in CC CXX CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS LDFLAGS; do
    case "$variable" in
        CC) override='clang -fuse-ld=lld' ;;
        CXX) override='clang++ -fuse-ld=lld' ;;
        *) override='-fuse-ld=lld' ;;
    esac
    if audit_linker_flags apple "$variable" "$override" >"$TEST_DIR/linker.out" 2>"$TEST_DIR/linker.err"; then
        printf 'error: Apple ld accepted LLVM override via %s\n' "$variable" >&2
        exit 1
    fi
    grep -Fq "$variable" "$TEST_DIR/linker.err"

    if audit_linker_flags apple "$variable" '--ld-path=/mock/other/ld' >"$TEST_DIR/linker.out" 2>"$TEST_DIR/linker.err"; then
        printf 'error: Apple ld accepted --ld-path via %s\n' "$variable" >&2
        exit 1
    fi
    grep -Fq "$variable" "$TEST_DIR/linker.err"

    if audit_linker_flags lld "$variable" '-fuse-ld=ld' >"$TEST_DIR/linker.out" 2>"$TEST_DIR/linker.err"; then
        printf 'error: Mach-O LLD accepted Apple override via %s\n' "$variable" >&2
        exit 1
    fi
    grep -Fq "$variable" "$TEST_DIR/linker.err"
done

for bad in '-Wl,-O2' '--ld-path=/mock/other/ld'; do
    if audit_linker_flags lld CXXFLAGS "$bad" >"$TEST_DIR/linker.out" 2>"$TEST_DIR/linker.err"; then
        printf 'error: Mach-O LLD accepted conflicting C++ link flag %s\n' "$bad" >&2
        exit 1
    fi
done
if audit_linker_flags apple CXXFLAGS '-Wl,--read-workers=8'         >"$TEST_DIR/linker.out" 2>"$TEST_DIR/linker.err"; then
    printf 'error: Apple ld accepted Mach-O LLD worker flags\n' >&2
    exit 1
fi

# Explicit ARM64e LLD cannot accidentally become the default.
if (
    LD=/mock/llvm/bin/ld64.lld
    NATIVE_LLVM_DIR=/mock/llvm
    NATIVE_LLVM_LDFLAG=-fuse-ld=lld
    WHP_MACOS_ARCH=arm64e
    WHP_ARM64E_USE_LLD=0
    QEMU_ASAN=n
    CC=clang CXX=clang++ OBJC=clang
    CFLAGS= CXXFLAGS= OBJCFLAGS= CPPFLAGS= LDFLAGS=
    whp_macos_audit_linker_driver_flags
) >"$TEST_DIR/disabled-lld.out" 2>"$TEST_DIR/disabled-lld.err"; then
    printf 'error: ARM64e LLD unexpectedly enabled without opt-in\n' >&2
    exit 1
fi
grep -Fq 'WHP_ARM64E_USE_LLD=1' "$TEST_DIR/disabled-lld.err"

# Check selected output ABI separately from the executing process ABI.
toolchain_verifier="$SOURCE_DIR/scripts/verify-macos-toolchain.bash"
grep -Fq 'link_arch="${WHP_MACOS_ARCH:-$host_arch}"' "$toolchain_verifier"
grep -Fq 'compile_c_probe CC "$CC" "$link_arch"' "$toolchain_verifier"
grep -Fq 'require_output_arch CXX "$output" "$link_arch"' "$toolchain_verifier"
grep -Fq 'require_output_arch OBJC "$output" "$link_arch"' "$toolchain_verifier"
grep -Fq 'compile_arm64e_cxx_unwind_probe()' "$toolchain_verifier"
grep -Fq 'throw std::runtime_error("arm64e-lld")' "$toolchain_verifier"
grep -Fq 'require_output_arch CXX_UNWIND "$output" "$link_arch"' "$toolchain_verifier"
grep -Fq 'if [[ "$link_arch" == arm64e && "${WHP_ARM64E_USE_LLD:-0}" == 1 ]]; then' "$toolchain_verifier"

# Integration contract: the macOS QEMU wrapper owns the final Apple -arch
# choice and applies it consistently to C, C++, Objective-C, and links.
macos_builder="$SOURCE_DIR/scripts/macos-builder.bash"
grep -Fq 'source "$SCRIPT_DIR/macos-arch-policy.bash"' "$macos_builder"
grep -Fq 'whp_select_macos_arch "$CC" "$SDKROOT"' "$macos_builder"
grep -Fq 'whp_macos_verify_ubsan_abi "$CC" "$LIPO" "$WHP_MACOS_ARCH"' "$macos_builder"
grep -Fq '"$process_arch" "$CXX")"' "$macos_builder"
grep -Fq 'whp_append_flag "$variable" "-arch $WHP_MACOS_ARCH"' "$macos_builder"
# The wrapper's multi-alternative case pattern guards both split and
# joined -arch forms. Do not require the obsolete single-alternative suffix.
grep -Fq "*' -arch '*|*' -arch='*" "$macos_builder"
grep -Fq "*' -target '*|*' -target='*" "$macos_builder"

# Verify all three frontends against the final, absolute linker selection.
(
    NATIVE_LLVM_DIR="$TEST_DIR/managed-llvm"
    mkdir -p "$NATIVE_LLVM_DIR/bin"
    LD="$NATIVE_LLVM_DIR/bin/ld64.lld"
    touch "$LD"
    chmod +x "$LD"
    NATIVE_LLVM_LDFLAG=-fuse-ld=lld
    export LD
    driver="$TEST_DIR/final-driver"
    cat > "$driver" <<'EOF'
#!/bin/sh
case " $* " in
    *" --ld-path=$LD "*) ;;
    *) exit 3 ;;
esac
printf ' "%s" "-o" "/dev/null"\n' "${TEST_WRONG_LD:-$LD}"
EOF
    chmod +x "$driver"
    CC="$driver" CXX="$driver" OBJC="$driver"
    CFLAGS="-arch arm64" CXXFLAGS="$CFLAGS" OBJCFLAGS="$CFLAGS"
    CPPFLAGS=
    LDFLAGS="-fuse-ld=lld --ld-path=$LD"
    whp_macos_verify_managed_lld_handoff
    if TEST_WRONG_LD=/other/ld64.lld whp_macos_verify_managed_lld_handoff; then
        printf 'error: foreign final linker accepted\n' >&2
        exit 1
    fi
    LDFLAGS="-fuse-ld=lld"
    if whp_macos_verify_managed_lld_handoff; then
        printf 'error: missing linker handoff flags accepted\n' >&2
        exit 1
    fi
)

# Managed libraries are built before the QEMU ABI is selected. An arm64
# library must not end up linked into arm64e QEMU, where dyld refuses it.
(
    source "$SOURCE_DIR/scripts/macos-arch-policy.bash"
    managed="$TEST_DIR/managed"
    mkdir -p "$managed/sdl" "$managed/jack"
    printf 'SDL_MACOS_ARCH=arm64e\n' > "$managed/sdl/.whp-sdl-bootstrap"
    printf 'WHP_MACOS_ARCH=arm64\n' > "$managed/jack/.whp-jack-bootstrap"
    WHP_SDL_PREFIX="$managed/sdl"
    unset WHP_JACK_PREFIX WHP_ZLIB_PREFIX WHP_LIBISOFS_PREFIX

    [[ "$(whp_macos_reconcile_managed_library_arch arm64e arm64e)" == arm64e ]]
    [[ "$(whp_macos_reconcile_managed_library_arch arm64 auto)" == arm64 ]]

    WHP_JACK_PREFIX="$managed/jack"
    # Auto promotion keeps the documented arm64 fallback.
    [[ "$(whp_macos_reconcile_managed_library_arch arm64e auto 2>/dev/null)" == arm64 ]]
    # An explicit arm64e request fails and names the library.
    if message="$(whp_macos_reconcile_managed_library_arch arm64e arm64e 2>&1 >/dev/null)"; then
        printf 'error: arm64 JACK accepted for explicit arm64e\n' >&2
        exit 1
    fi
    [[ "$message" == *'managed JACK was built for arm64, not arm64e'* ]]

    # The SDL marker records its own field name.
    printf 'WHP_MACOS_ARCH=arm64e\n' > "$managed/jack/.whp-jack-bootstrap"
    printf 'SDL_MACOS_ARCH=arm64\n' > "$managed/sdl/.whp-sdl-bootstrap"
    if whp_macos_reconcile_managed_library_arch arm64e arm64e >/dev/null 2>&1; then
        printf 'error: arm64 SDL3 accepted for explicit arm64e\n' >&2
        exit 1
    fi
)
grep -Fq 'whp_macos_reconcile_managed_library_arch' "$SOURCE_DIR/scripts/macos-builder.bash"

printf 'macOS architecture policy tests: passed\n'
