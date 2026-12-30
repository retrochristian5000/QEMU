#!/usr/bin/env bash

set -euo pipefail

SOURCE_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/whp-macos-toolchain-cache-test.XXXXXX")"
trap 'rm -rf "$TEST_DIR"' EXIT

FAKE_BIN="$TEST_DIR/bin"
SDKROOT_FIXTURE="$TEST_DIR/MacOSX15.0.sdk"
RESOURCE_DIR="$TEST_DIR/clang-resource"
MANIFEST="$TEST_DIR/build/.whp-macos-toolchain"
PROBE_DIR="$TEST_DIR/build/.whp-macos-toolchain.d"
COMPILE_LOG="$TEST_DIR/compiler-probes.log"
CLANG="$FAKE_BIN/clang"
CLANGXX="$FAKE_BIN/clang++"

mkdir -p "$FAKE_BIN" "$SDKROOT_FIXTURE" "$RESOURCE_DIR" "$(dirname "$MANIFEST")"
: > "$COMPILE_LOG"

cat > "$FAKE_BIN/uname" <<'EOF'
#!/usr/bin/env bash
case "${1:-}" in
    -m) printf 'arm64\n' ;;
    -s) printf 'Darwin\n' ;;
    *) printf 'Darwin\n' ;;
esac
EOF

cat > "$FAKE_BIN/xcrun" <<'EOF'
#!/usr/bin/env bash
if [[ "${1:-}" == "--sdk" ]]; then
    sdk="$2"
    shift 2
else
    sdk=macosx
fi

case "${1:-}" in
    --show-sdk-version)
        printf '15.0\n'
        ;;
    otool)
        if [[ "$2" != -arch || "$3" != "${TEST_OUTPUT_ARCH:-arm64}" || "$4" != -l ]]; then
            exit 1
        fi
        minos="${TEST_LINKED_MINOS:-15.0}"
        if [[ "${5##*/}" == "${TEST_WRONG_ROLE:-}" ]]; then
            minos="$TEST_WRONG_MINOS"
        fi
        if [[ "${TEST_LEGACY_VERSION_COMMAND:-0}" == 1 ]]; then
            printf '      cmd LC_VERSION_MIN_MACOSX\n  cmdsize 16\n  version %s\n' \
                "$minos"
        elif [[ "${TEST_MISSING_VERSION_COMMAND:-0}" != 1 ]]; then
            printf '      cmd LC_BUILD_VERSION\n  cmdsize 32\n platform %s\n    minos %s\n      sdk 27.3\n' \
                "${TEST_LINKED_PLATFORM:-macos}" "$minos"
        fi
        ;;
    lipo)
        if [[ "${2:-}" == "-archs" ]]; then
            if [[ "${3##*/}" == CC_FOR_BUILD ]]; then
                printf 'arm64\n'
            else
                printf '%s\n' "${TEST_OUTPUT_ARCH:-arm64}"
            fi
            exit 0
        fi
        exit 1
        ;;
    *)
        exit 1
        ;;
esac
EOF

cat > "$CLANG" <<'EOF'
#!/usr/bin/env bash

no_default_config=0
for argument in "$@"; do
    [[ "$argument" != --no-default-config ]] || no_default_config=1
done
for argument in "$@"; do
    case "$argument" in
        --version)
            printf '%s\n' "${TEST_COMPILER_VERSION:-Apple clang version 16.0.0}"
            exit 0
            ;;
        -print-target-triple|-dumpmachine)
            if [[ "$no_default_config" == 1 ]]; then
                printf '%s\n' "${TEST_NO_CONFIG_TARGET:-arm64-apple-darwin24.0.0}"
            else
                printf '%s\n' "${TEST_CONFIG_TARGET:-arm64-apple-darwin24.0.0}"
            fi
            exit 0
            ;;
        -print-resource-dir)
            printf '%s\n' "$TEST_RESOURCE_DIR"
            exit 0
            ;;
    esac
done

for argument in "$@"; do
    if [[ "$argument" == -### ]]; then
        exit 0
    fi
done

output=""
previous=""
for argument in "$@"; do
    if [[ "$previous" == -o ]]; then
        output="$argument"
        break
    fi
    previous="$argument"
done

if [[ -n "$output" ]]; then
    mkdir -p "$(dirname "$output")"
    printf 'fake Mach-O output\n' > "$output"
    chmod +x "$output"
    printf 'compile\n' >> "$TEST_COMPILE_LOG"
fi
exit 0
EOF
cp "$CLANG" "$CLANGXX"

chmod +x "$FAKE_BIN/uname" "$FAKE_BIN/xcrun" "$CLANG" "$CLANGXX"

export PATH="$FAKE_BIN:$PATH"
export TEST_RESOURCE_DIR="$RESOURCE_DIR"
export TEST_COMPILE_LOG="$COMPILE_LOG"
export TEST_COMPILER_VERSION='Apple clang version 16.0.0'

run_verifier()
{
    local output_file="$1"
    shift
    env \
        CC="$CLANG" \
        CXX="$CLANGXX" \
        OBJC="$CLANG" \
        CC_FOR_BUILD="$CLANG" \
        SDKROOT="$SDKROOT_FIXTURE" \
        MACOS_SDK_VERSION=15.0 \
        MACOSX_DEPLOYMENT_TARGET=15.0 \
        MACOS_COMPILER_MANIFEST="$MANIFEST" \
        MACOS_COMPILER_PROBE_DIR="$PROBE_DIR" \
        "$@" \
        bash "$SOURCE_DIR/scripts/verify-macos-toolchain.sh" \
        >"$output_file" 2>&1
}

probe_count()
{
    wc -l < "$COMPILE_LOG" | tr -d '[:space:]'
}

first_output="$TEST_DIR/first.out"
run_verifier "$first_output"
first_count="$(probe_count)"
if [[ "$first_count" != 4 ]]; then
    printf 'error: initial macOS toolchain verification ran %s compile probes, expected 4\n' \
        "$first_count" >&2
    cat "$first_output" >&2
    exit 1
fi

second_output="$TEST_DIR/second.out"
run_verifier "$second_output"
second_count="$(probe_count)"
if [[ "$second_count" != "$first_count" ]]; then
    printf '%s\n' \
        'error: unchanged macOS toolchain verification reran compile/link probes.' \
        "first probe count:  $first_count" \
        "second probe count: $second_count" >&2
    cat "$second_output" >&2
    exit 1
fi
if ! grep -Fq 'Reused cached macOS compiler toolchain verification:' "$second_output"; then
    printf 'error: unchanged macOS toolchain verification did not report a cache hit\n' >&2
    cat "$second_output" >&2
    exit 1
fi

# Probe executables are diagnostics, not cache identity. Removing them must not
# turn an unchanged verified compiler/SDK tuple into another expensive probe.
rm -rf "$PROBE_DIR"
third_output="$TEST_DIR/third.out"
run_verifier "$third_output"
third_count="$(probe_count)"
if [[ "$third_count" != "$first_count" ]]; then
    printf 'error: missing diagnostic probe outputs invalidated the toolchain cache\n' >&2
    cat "$third_output" >&2
    exit 1
fi

flags_output="$TEST_DIR/flags.out"
run_verifier "$flags_output" CFLAGS=-DWHPCacheInvalidation=1
flags_count="$(probe_count)"
if [[ "$flags_count" -le "$third_count" ]]; then
    printf 'error: changed CFLAGS did not invalidate the macOS toolchain cache\n' >&2
    cat "$flags_output" >&2
    exit 1
fi

export TEST_COMPILER_VERSION='Apple clang version 16.0.1'
version_output="$TEST_DIR/version.out"
run_verifier "$version_output" CFLAGS=-DWHPCacheInvalidation=1
version_count="$(probe_count)"
if [[ "$version_count" -le "$flags_count" ]]; then
    printf 'error: changed compiler version did not invalidate the macOS toolchain cache\n' >&2
    cat "$version_output" >&2
    exit 1
fi

# A manifest without its matching verified-input identity must fail closed and
# re-probe rather than trusting an incomplete cache record.
rm -f "$MANIFEST.inputs"
missing_identity_output="$TEST_DIR/missing-identity.out"
run_verifier "$missing_identity_output" CFLAGS=-DWHPCacheInvalidation=1
missing_identity_count="$(probe_count)"
if [[ "$missing_identity_count" -le "$version_count" ]]; then
    printf 'error: missing macOS toolchain cache identity did not force verification\n' >&2
    cat "$missing_identity_output" >&2
    exit 1
fi

# Clang's configured and no-config triples may encode the same macOS ABI
# using different Darwin kernel/product versions and CPU aliases.
for pair in \
    'arm64-apple-darwin24.0.0 aarch64-apple-macosx15.0' \
    'aarch64-apple-macosx15.0 arm64-apple-darwin24' \
    'arm64-apple-macos15.0 aarch64-apple-macosx15.0.0' \
    'arm64e-apple-darwin24.0.0 arm64e-apple-macosx15.0'; do
    read -r configured unconfigured <<< "$pair"
    output="$TEST_DIR/abi-equivalent.out"
    if ! run_verifier "$output" "TEST_CONFIG_TARGET=$configured" \
        "TEST_NO_CONFIG_TARGET=$unconfigured"; then
        printf 'error: equivalent macOS compiler triples were rejected: %s\n' "$pair" >&2
        cat "$output" >&2
        exit 1
    fi
done

for pair in \
    'arm64-apple-darwin24.0.0 arm64-apple-macosx15.1' \
    'arm64e-apple-macosx15.0 arm64-apple-macosx15.0' \
    'arm64-apple-macosx15.0 arm64e-apple-macosx15.0' \
    'arm64-apple-macosx15.0 arm64-apple-ios15.0' \
    'arm64-apple-macosx15.0 arm64-unknown-apple-macosx15.0'; do
    read -r configured unconfigured <<< "$pair"
    output="$TEST_DIR/abi-mismatch.out"
    if run_verifier "$output" "TEST_CONFIG_TARGET=$configured" \
        "TEST_NO_CONFIG_TARGET=$unconfigured"; then
        printf 'error: different target ABIs were accepted: %s\n' "$pair" >&2
        exit 1
    fi
    if ! grep -Fq 'default Clang configuration changes' "$output"; then
        printf 'error: wrong failure reason for target ABI mismatch: %s\n' "$pair" >&2
        cat "$output" >&2
        exit 1
    fi
done

# A configured compiler must use an actual Apple macOS triple, even if its
# unconfigured spelling is identically malformed.
output="$TEST_DIR/invalid-configured-target.out"
if run_verifier "$output" \
    TEST_CONFIG_TARGET=arm64-unknown-apple-macosx15.0 \
    TEST_NO_CONFIG_TARGET=arm64-unknown-apple-macosx15.0; then
    printf 'error: malformed configured macOS target was accepted\n' >&2
    exit 1
fi
grep -Fq 'invalid macOS target triple' "$output"

# Native Apple driver tests keep raw Darwin/product equivalence, but a
# matching raw identity cannot excuse a different actual deployment floor.
for triple in arm64e-apple-darwin27.2 arm64e-apple-macosx27.2; do
    rm -f "$MANIFEST.inputs"
    output="$TEST_DIR/arm64e-matching-minos.out"
    run_verifier "$output" WHP_MACOS_ARCH=arm64e TEST_OUTPUT_ARCH=arm64e \
        MACOSX_DEPLOYMENT_TARGET=27.2 TEST_LINKED_MINOS=27.2.0 \
        "TEST_CONFIG_TARGET=$triple" "TEST_NO_CONFIG_TARGET=$triple"
    grep -Fqx 'CC_OUTPUT_MIN_MACOS=27.2.0' "$MANIFEST"
done

for role in CC CXX OBJC; do
    rm -f "$MANIFEST.inputs"
    output="$TEST_DIR/$role-wrong-minos.out"
    if run_verifier "$output" WHP_MACOS_ARCH=arm64e TEST_OUTPUT_ARCH=arm64e \
        MACOSX_DEPLOYMENT_TARGET=27.2 "TEST_WRONG_ROLE=$role" \
        TEST_LINKED_MINOS=27.2 TEST_WRONG_MINOS=27.3; then
        printf 'error: %s produced macOS 27.3 for a macOS 27.2 build\n' "$role" >&2
        exit 1
    fi
    grep -Fq "$role produced Mach-O minimum macOS 27.3, expected 27.2" "$output"
done

for setting in TEST_LINKED_PLATFORM=ios TEST_MISSING_VERSION_COMMAND=1; do
    rm -f "$MANIFEST.inputs"
    output="$TEST_DIR/invalid-macho-version.out"
    if run_verifier "$output" "$setting"; then
        printf 'error: invalid Mach-O deployment was accepted: %s\n' "$setting" >&2
        exit 1
    fi
    grep -Fq 'no usable macOS deployment load command' "$output"
done

rm -f "$MANIFEST.inputs"
run_verifier "$TEST_DIR/legacy-minos.out" TEST_LEGACY_VERSION_COMMAND=1
grep -Fqx 'CC_OUTPUT_MIN_MACOS=15.0' "$MANIFEST"

printf 'macOS toolchain cache tests: passed\n'
