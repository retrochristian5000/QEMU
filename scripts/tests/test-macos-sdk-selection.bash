#!/usr/bin/env bash

set -euo pipefail

SOURCE_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/whp-macos-sdk-test.XXXXXX")"
trap 'rm -rf "$TEST_DIR"' EXIT
# Expose the exact failed assertion instead of an empty CI exit status.
trap 'status=$?; printf "error: macOS SDK selection check failed at line %s (exit %s): %s\\n" "$LINENO" "$status" "$BASH_COMMAND" >&2' ERR

# Test tools and SDKs must belong to the selected Apple developer root,
# rather than being rejected before compiler/SDK validation can run.
DEVELOPER_DIR_FIXTURE="$TEST_DIR/Developer"
FAKE_BIN="$DEVELOPER_DIR_FIXTURE/usr/bin"
ACTIVE_SDK="$DEVELOPER_DIR_FIXTURE/SDKs/MacOSX15.0.sdk"
SELECTED_SDK="$DEVELOPER_DIR_FIXTURE/SDKs/MacOSX13.3.sdk"
BETA_SDK="$DEVELOPER_DIR_FIXTURE/SDKs/MacOSX16.0.sdk"
IPHONE_SDK="$DEVELOPER_DIR_FIXTURE/SDKs/iPhoneOS18.0.sdk"
SIMULATOR_SDK="$DEVELOPER_DIR_FIXTURE/SDKs/iPhoneSimulator18.0.sdk"
CLANG="$FAKE_BIN/clang"
CLANGXX="$FAKE_BIN/clang++"
STRIP="$FAKE_BIN/strip"
FAKE_LD="$FAKE_BIN/ld"
FAKE_LIPO="$FAKE_BIN/lipo"

mkdir -p "$FAKE_BIN" "$ACTIVE_SDK" "$SELECTED_SDK" "$BETA_SDK" \
    "$IPHONE_SDK" "$SIMULATOR_SDK" "$DEVELOPER_DIR_FIXTURE"
: > "$ACTIVE_SDK/SDKSettings.json"
: > "$SELECTED_SDK/SDKSettings.json"
: > "$BETA_SDK/SDKSettings.json"
# The developer-tools layer validates real SDK header provenance before
# checking compiler flags. Keep the fake macOS SDKs complete enough to reach
# the intended target/flag assertions, without substituting host headers.
for macos_sdk in "$ACTIVE_SDK" "$SELECTED_SDK" "$BETA_SDK"; do
    mkdir -p "$macos_sdk/usr/include/sys"
    for header in stdio.h stdlib.h unistd.h sys/types.h TargetConditionals.h; do
        : > "$macos_sdk/usr/include/$header"
    done
done

cat > "$FAKE_BIN/uname" <<'EOF'
#!/usr/bin/env bash
case "${1:-}" in
    -s) printf 'Darwin\n' ;;
    -m) printf 'arm64\n' ;;
    *) printf 'Darwin\n' ;;
esac
EOF

cat > "$FAKE_BIN/xcode-select" <<'EOF'
#!/usr/bin/env bash
if [[ "${1:-}" == "-p" ]]; then
    printf '%s\n' "$TEST_DEVELOPER_DIR"
    exit 0
fi
exit 1
EOF

cat > "$FAKE_BIN/sw_vers" <<'EOF'
#!/usr/bin/env bash
if [[ "${1:-}" == "-productVersion" ]]; then
    printf '15.0\n'
    exit 0
fi
exit 1
EOF

cat > "$FAKE_BIN/xcrun" <<'EOF'
#!/usr/bin/env bash
sdk="${SDKROOT:-macosx}"
if [[ "${1:-}" == "--sdk" ]]; then
    sdk="$2"
    shift 2
fi
if [[ "$sdk" == macosx && "${TEST_MISSING_ACTIVE_SDK:-0}" == 1 ]]; then
    exit 1
fi

case "${1:-}" in
    --show-sdk-path)
        case "$sdk" in
            macosx)
                if [[ -n "${TEST_CACHED_SDK:-}" && "${xcrun_nocache:-}" != 1 ]]; then
                    printf '%s\n' "$TEST_CACHED_SDK"
                else
                    printf '%s\n' "$TEST_ACTIVE_SDK"
                fi
                ;;
            *) printf '%s\n' "$sdk" ;;
        esac
        ;;
    --show-sdk-version)
        case "$sdk" in
            "$TEST_SELECTED_SDK") printf '13.3\n' ;;
            "$TEST_BETA_SDK") printf '%s\n' "${TEST_BETA_VERSION:-16.0 beta 2}" ;;
            macosx|"$TEST_ACTIVE_SDK") printf '15.0\n' ;;
            *) exit 1 ;;
        esac
        ;;
    --show-sdk-build-version)
        printf '%s\n' "${TEST_SDK_BUILD_VERSION:-24A123b}"
        ;;
    --find)
        case "${2:-}" in
            clang) printf '%s\n' "$TEST_CLANG" ;;
            clang++) printf '%s\n' "$TEST_CLANGXX" ;;
            strip) printf '%s\n' "$TEST_STRIP" ;;
            ld) printf '%s\n' "$TEST_LD" ;;
            ar) printf '/usr/bin/ar\n' ;;
            ranlib) printf '/usr/bin/ranlib\n' ;;
            nm) printf '/usr/bin/nm\n' ;;
            lipo) printf '%s\n' "$TEST_LIPO" ;;
            *) exit 1 ;;
        esac
        ;;
    lipo)
        exit 1
        ;;
    *)
        exit 1
        ;;
esac
EOF

cat > "$FAKE_BIN/plutil" <<'EOF'
#!/usr/bin/env bash
if [[ "${1:-}" != "-extract" || "${3:-}" != "raw" ]]; then
    exit 1
fi
key="$2"
settings_file="${!#}"
case "$settings_file:$key" in
    "$TEST_SELECTED_SDK/SDKSettings.json:SupportedTargets.macosx.DefaultDeploymentTarget")
        printf '13.3\n' ;;
    "$TEST_SELECTED_SDK/SDKSettings.json:SupportedTargets.macosx.MinimumDeploymentTarget")
        printf '11.0\n' ;;
    "$TEST_SELECTED_SDK/SDKSettings.json:SupportedTargets.macosx.MaximumDeploymentTarget")
        printf '13.3.99\n' ;;
    "$TEST_ACTIVE_SDK/SDKSettings.json:SupportedTargets.macosx.DefaultDeploymentTarget")
        printf '15.0\n' ;;
    "$TEST_ACTIVE_SDK/SDKSettings.json:SupportedTargets.macosx.MinimumDeploymentTarget")
        printf '11.0\n' ;;
    "$TEST_ACTIVE_SDK/SDKSettings.json:SupportedTargets.macosx.MaximumDeploymentTarget")
        printf '15.0.99\n' ;;
    "$TEST_BETA_SDK/SDKSettings.json:SupportedTargets.macosx.DefaultDeploymentTarget")
        printf '16.0\n' ;;
    "$TEST_BETA_SDK/SDKSettings.json:SupportedTargets.macosx.MinimumDeploymentTarget")
        printf '11.0\n' ;;
    "$TEST_BETA_SDK/SDKSettings.json:SupportedTargets.macosx.MaximumDeploymentTarget")
        printf '16.0.99\n' ;;
    *) exit 1 ;;
esac
EOF

cat > "$CLANG" <<'EOF'
#!/usr/bin/env bash
if [[ "${TEST_REJECT_CXX_SDK_PROBE:-0}" == 1 ]]; then
    has_cxx=0
    has_syntax=0
    previous=
    for arg in "$@"; do
        if [[ "$previous" == -x && "$arg" == c++ ]]; then
            has_cxx=1
        fi
        [[ "$arg" == -fsyntax-only ]] && has_syntax=1
        previous="$arg"
    done
    if [[ "$has_cxx" == 1 && "$has_syntax" == 1 ]]; then
        exit 2
    fi
fi
for arg in "$@"; do
    case "$arg" in
        -Wl,--read-workers=*)
            if [[ "${TEST_LLD_READ_WORKERS:-accept}" == reject ]]; then
                exit 1
            fi
            ;;
        -Wl,-threads|-Wl,-threads=*|-Wl,--threads|-Wl,--threads=*)
            if [[ "${TEST_LLD_THREADS:-accept}" == reject ]]; then
                exit 1
            fi
            ;;
    esac
done
case "${1:-}" in
    -dM)
        # Emulate the production preprocessor-only compiler-family probe;
        # subsequent tests must still reject a non-Darwin target triple.
        [[ "$*" == '-dM -E -x c -' ]] || exit 1
        printf '%s\n' '#define __clang__ 1'
        ;;
    --version) printf 'Apple clang version 16.0.0\n' ;;
    -dumpmachine|-print-target-triple)
        printf '%s\n' "${TEST_TARGET_TRIPLE:-arm64-apple-darwin24.0.0}"
        ;;
    -print-resource-dir) printf '/tmp\n' ;;
    *)
        # Native seed admission checks require compile, link and execution.
        # Do not report success for a link that produces no executable.
        output=
        previous=
        object_only=0
        for arg in "$@"; do
            case "$arg" in -c|-E|-fsyntax-only) object_only=1 ;; esac
            if [[ "$previous" == -o ]]; then output="$arg"; fi
            previous="$arg"
        done
        if [[ -n "$output" && "$output" != /dev/null ]]; then
            if [[ "$object_only" == 1 ]]; then
                printf 'fixture native object\n' > "$output"
            else
                printf '#!/bin/sh\nexit 0\n' > "$output"
                chmod +x "$output"
            fi
        fi
        exit 0
        ;;
esac
EOF
cp "$CLANG" "$CLANGXX"
cat > "$STRIP" <<'EOF'
#!/usr/bin/env bash
exit 0
EOF
cat > "$FAKE_LIPO" <<'EOF'
#!/usr/bin/env bash
exit 1
EOF
cat > "$FAKE_LD" <<'EOF'
#!/usr/bin/env bash
output=
previous=
for arg in "$@"; do
    if [[ "$previous" == -o ]]; then output="$arg"; fi
    previous="$arg"
done
[[ -n "$output" ]] || exit 1
printf 'fixture relocatable object\n' > "$output"
EOF

cat > "$FAKE_BIN/build-bash" <<EOF
#!/usr/bin/env bash
for argument in "\$@"; do
    if [[ "\$argument" == "$SOURCE_DIR/builder.sh" ]]; then
        printf 'LDFLAGS=%s\n' "\${LDFLAGS:-}"
        printf 'builder reached\n'
        exit 0
    fi
done
exec /bin/bash "\$@"
EOF

chmod +x "$FAKE_BIN/uname" "$FAKE_BIN/xcode-select" \
    "$FAKE_BIN/sw_vers" "$FAKE_BIN/xcrun" "$FAKE_BIN/plutil" \
    "$FAKE_BIN/build-bash" "$CLANG" "$CLANGXX" "$STRIP" "$FAKE_LD" "$FAKE_LIPO"

export PATH="$FAKE_BIN:$PATH"
export TEST_ACTIVE_SDK="$ACTIVE_SDK"
export TEST_SELECTED_SDK="$SELECTED_SDK"
export TEST_BETA_SDK="$BETA_SDK"
export TEST_DEVELOPER_DIR="$DEVELOPER_DIR_FIXTURE"
export TEST_CLANG="$CLANG"
export TEST_CLANGXX="$CLANGXX"
export TEST_STRIP="$STRIP"
export TEST_LD="$FAKE_LD"
export TEST_LIPO="$FAKE_LIPO"
# Test the normalized macOS wrapper, not build.sh's real Linux bootstrap.
export WHP_BUILD_ENTRY_NORMALIZED=1
# Existing compatibility fixtures deliberately exercise macOS 13.3. Tests of
# the default active-SDK policy override this per invocation.
export WHP_MACOS_ALLOW_OLDER_SDK=1

# Check the early POSIX launcher policy using the same SDK fixtures as the wrapper.
(
    source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    SDKROOT="$SELECTED_SDK"
    MACOS_SDK_VERSION=13.3
    unset MACOSX_DEPLOYMENT_TARGET
    [[ "$(whp_apple_resolve_deployment 15.0.1)" == '13.3|sdk-default' ]]
    [[ "$(MACOSX_DEPLOYMENT_TARGET=13.2 whp_apple_resolve_deployment 15.0)" == '13.2|user' ]]
    if MACOSX_DEPLOYMENT_TARGET=14.0 whp_apple_resolve_deployment 15.0; then
        printf 'error: early launcher accepted deployment above SDK maximum\n' >&2
        exit 1
    fi
    SDKROOT="$BETA_SDK"
    MACOS_SDK_VERSION=16.0
    [[ "$(whp_apple_resolve_deployment 15.0.1)" == '15.0|host' ]]
)

# Automatic discovery must ignore a cached path, whether the old SDK
# still exists or has been uninstalled. Explicit selection stays strict.
(
    source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    unset SDKROOT xcrun_nocache
    removed_sdk="$DEVELOPER_DIR_FIXTURE/SDKs/MacOSX12.0.sdk"
    [[ ! -e "$removed_sdk" ]]
    for stale_sdk in "$SELECTED_SDK" "$removed_sdk"; do
        # Prove that the mock would return the stale path without bypass.
        [[ "$(TEST_CACHED_SDK="$stale_sdk" xcrun --sdk macosx --show-sdk-path)" == "$stale_sdk" ]]
        [[ "$(TEST_CACHED_SDK="$stale_sdk" whp_apple_find_sdk)" == "$ACTIVE_SDK" ]]
        [[ "$(TEST_CACHED_SDK="$stale_sdk" whp_apple_select_sdk)" == "$ACTIVE_SDK" ]]
    done
    [[ "$(SDKROOT="$SELECTED_SDK" whp_apple_select_sdk)" == "$SELECTED_SDK" ]]
    if SDKROOT="$removed_sdk" whp_apple_select_sdk >"$TEST_DIR/removed-sdk.log" 2>&1; then
        printf 'error: explicit removed SDK silently fell back to another SDK\n' >&2
        exit 1
    fi
    grep -Fq 'selected macOS SDK does not exist' "$TEST_DIR/removed-sdk.log"
)

non_darwin_output="$TEST_DIR/non-darwin-output"
if TEST_TARGET_TRIPLE=arm64-unknown-linux-gnu \
   CC="$CLANG" CXX="$CLANGXX" OBJC="$CLANG" \
   CC_FOR_BUILD="$CLANG" CXX_FOR_BUILD="$CLANGXX" \
   bash --noprofile --norc -c \
       'source "$1/scripts/macos-compiler-policy.bash"' _ "$SOURCE_DIR" \
       >"$non_darwin_output" 2>&1; then
    printf '%s\n' \
        'error: macOS compiler policy accepted an arm64 non-Darwin target triple.' >&2
    cat "$non_darwin_output" >&2
    exit 1
fi
if ! grep -Fq 'Darwin/macOS target triple' "$non_darwin_output"; then
    printf '%s\n' \
        'error: macOS compiler policy did not diagnose the non-Darwin target ABI.' >&2
    cat "$non_darwin_output" >&2
    exit 1
fi

# The vendor field changes Clang's Mach-O toolchain choice, but not the
# grammatical validity of a Darwin triple. Reject malformed OS/environment
# fields without imposing Apple's vendor name on Darwin-compatible clones.
for invalid_triple in \
    arm64-unknown-linux-gnu \
    arm64--darwin24.0.0 \
    arm64-apple-ios18.0 \
    arm64e-apple-ios18.0 \
    arm64e-unknown-linux-gnu \
    arm64-apple-macosish15.0 \
    arm64-unknown-darwin24.0.0-ios \
    arm64-pc-macosx15.0-simulator \
    arm64-apple-macosx15.0-macabi \
    arm64-unknown-macosx15.0.0.0; do
    invalid_target_output="$TEST_DIR/rejected-apple-target.log"
    if TEST_TARGET_TRIPLE="$invalid_triple" \
       CC="$CLANG" CXX="$CLANGXX" OBJC="$CLANG" \
       CC_FOR_BUILD="$CLANG" CXX_FOR_BUILD="$CLANGXX" \
       bash --noprofile --norc -c \
           'source "$1/scripts/macos-compiler-policy.bash"' _ "$SOURCE_DIR" \
           >"$invalid_target_output" 2>&1; then
        printf 'error: accepted invalid Darwin target: %s\n' "$invalid_triple" >&2
        exit 1
    fi
    if ! grep -Fq 'Darwin/macOS target triple' "$invalid_target_output"; then
        printf 'error: missing Darwin target diagnostic: %s\n' "$invalid_triple" >&2
        cat "$invalid_target_output" >&2
        exit 1
    fi
done

# Preserve Apple Clang's native spelling and allow other Darwin vendors to
# reach the real SDK, compiler and linker compatibility probes. Admission of
# a vendor name is not certification that its objects/runtime are compatible.
for valid_triple in \
    arm64-apple-darwin24.0.0 \
    arm64-apple-macosx15.0 \
    arm64e-apple-macosx27.2 \
    arm64e-apple-darwin24.0.0 \
    arm64-unknown-darwin24.0.0 \
    arm64-pc-darwin24.0.0 \
    arm64-unknown-macosx15.0; do
    valid_target_output="$TEST_DIR/accepted-apple-target.log"
    if ! TEST_TARGET_TRIPLE="$valid_triple" \
         CC="$CLANG" CXX="$CLANGXX" OBJC="$CLANG" \
         CC_FOR_BUILD="$CLANG" CXX_FOR_BUILD="$CLANGXX" \
         bash --noprofile --norc -c \
             'source "$1/scripts/macos-compiler-policy.bash" &&
              [[ "$MACOS_CC_TARGET_TRIPLE" == "$TEST_TARGET_TRIPLE" &&
                 "$MACOS_CXX_TARGET_TRIPLE" == "$TEST_TARGET_TRIPLE" &&
                 "$MACOS_OBJC_TARGET_TRIPLE" == "$TEST_TARGET_TRIPLE" &&
                 "$MACOS_BUILD_CC_TARGET_TRIPLE" == "$TEST_TARGET_TRIPLE" &&
                 "$MACOS_BUILD_CXX_TARGET_TRIPLE" == "$TEST_TARGET_TRIPLE" ]]' _ "$SOURCE_DIR" \
             >"$valid_target_output" 2>&1; then
        printf 'error: rejected well-formed Darwin target: %s\n' "$valid_triple" >&2
        cat "$valid_target_output" >&2
        exit 1
    fi
    grep -Fq "$valid_triple" "$valid_target_output"
done

# Family admission must not allow an x86_64 compiler on an ARM host.
wrong_family_output="$TEST_DIR/wrong-family.log"
if TEST_TARGET_TRIPLE=x86_64-apple-macosx27.2 \
   CC="$CLANG" CXX="$CLANGXX" OBJC="$CLANG" \
   CC_FOR_BUILD="$CLANG" CXX_FOR_BUILD="$CLANGXX" \
   bash --noprofile --norc -c \
       'source "$1/scripts/macos-compiler-policy.bash"' _ "$SOURCE_DIR" \
       >"$wrong_family_output" 2>&1; then
    printf 'error: accepted x86_64 compiler on ARM host\n' >&2
    exit 1
fi
grep -Fq 'target architecture does not match the macOS host' "$wrong_family_output"

# The compiler's default triple is not enough: inherited compile flags
# must not override the selected macOS target after that identity check.
for conflicting_flag in '-target arm64-apple-ios' '--target=arm64-apple-ios' '-arch=x86_64'; do
    target_override_output="$TEST_DIR/target-override.log"
    if CFLAGS="$conflicting_flag" SDKROOT="$ACTIVE_SDK" \
       MACOSX_DEPLOYMENT_TARGET=15.0 \
       BUILD_DIR="$TEST_DIR/target-override-build" \
       WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
       bash "$SOURCE_DIR/scripts/macos-builder.bash" \
           >"$target_override_output" 2>&1; then
        printf 'error: accepted overriding macOS compiler target: %s\n' \
            "$conflicting_flag" >&2
        exit 1
    fi
    if ! grep -Fq 'already selects a managed macOS SDK' "$target_override_output"; then
        printf 'error: target override lacked a specific diagnostic: %s\n' \
            "$conflicting_flag" >&2
        cat "$target_override_output" >&2
        exit 1
    fi
done

# A pre-existing iOS/iPad SDKROOT may be valid for cross-compilation, but
# cannot become CMAKE_OSX_SYSROOT for the macOS build-machine tools.
for non_macos_sdk in "$IPHONE_SDK" "$SIMULATOR_SDK"; do
    sdk_bleed_output="$TEST_DIR/sdk-bleed-${non_macos_sdk##*/}.out"
    if SDKROOT="$non_macos_sdk" \
       BUILD_DIR="$TEST_DIR/sdk-bleed-build" \
       WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
       bash "$SOURCE_DIR/scripts/macos-builder.bash" \
           >"$sdk_bleed_output" 2>&1; then
        printf 'error: iOS SDK reached macOS host bootstrap: %s\n' "$non_macos_sdk" >&2
        exit 1
    fi
    # The developer-root guard rejects the foreign SDK before the later
    # macOS builder suffix guard can run; either stage must identify it.
    if ! grep -Eq 'not a native macOS SDK|host build requires a MacOSX.sdk' "$sdk_bleed_output"; then
        printf 'error: non-macOS SDK rejection lacked an SDK-specific diagnostic: %s\n' "$non_macos_sdk" >&2
        cat "$sdk_bleed_output" >&2
        exit 1
    fi
done

# A valid MacOSX.sdk can still have incompatible C++ headers; make sure a
# failing C++ probe aborts before the generic builder is called.
bad_cxx_sdk="$TEST_DIR/sdk-bad-cxx.out"
if TEST_REJECT_CXX_SDK_PROBE=1 SDKROOT="$SELECTED_SDK" \
   MACOSX_DEPLOYMENT_TARGET=13.0 \
   BUILD_DIR="$TEST_DIR/sdk-bad-cxx-build" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" >"$bad_cxx_sdk" 2>&1; then
    printf 'error: macOS wrapper accepted failing C++ SDK probe\n' >&2
    exit 1
fi
if ! grep -Fq 'macOS host C++ SDK/libc++ probe failed' "$bad_cxx_sdk"; then
    printf 'error: failing C++ SDK probe was rejected for the wrong reason:\n' >&2
    cat "$bad_cxx_sdk" >&2
    exit 1
fi

wrapper_output="$TEST_DIR/wrapper-output"
if SDKROOT="$SELECTED_SDK" \
   MACOSX_DEPLOYMENT_TARGET=14.0 \
   BUILD_DIR="$TEST_DIR/wrapper-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/wrapper-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$wrapper_output" 2>&1; then
    printf '%s\n' \
        'error: macOS wrapper accepted a deployment target newer than the selected SDK.' >&2
    cat "$wrapper_output" >&2
    exit 1
fi
if ! grep -Fq \
    'deployment target 14.0 is newer than the selected SDK maximum 13.3.99' \
    "$wrapper_output"; then
    printf '%s\n' \
        'error: macOS wrapper did not diagnose the selected SDK deployment range.' >&2
    cat "$wrapper_output" >&2
    exit 1
fi

# An inherited SDKROOT must not downgrade normal builds when the active
# developer installation exposes a newer macOS SDK.
downgrade_output="$TEST_DIR/sdk-downgrade-blocked.log"
if WHP_MACOS_ALLOW_OLDER_SDK=0 SDKROOT="$SELECTED_SDK" \
   MACOSX_DEPLOYMENT_TARGET= \
   BUILD_DIR="$TEST_DIR/sdk-downgrade-blocked-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/sdk-downgrade-blocked-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$downgrade_output" 2>&1; then
    printf '%s\n' 'error: inherited old SDKROOT silently downgraded the build.' >&2
    exit 1
fi
grep -Fq 'selected macOS SDK 13.3 is older than active SDK 15.0' "$downgrade_output"
grep -Fq 'WHP_MACOS_ALLOW_OLDER_SDK=1' "$downgrade_output"

# The active SDK succeeds without an override.
active_sdk_output="$TEST_DIR/active-sdk.log"
if ! WHP_MACOS_ALLOW_OLDER_SDK=0 SDKROOT="$ACTIVE_SDK" \
   MACOSX_DEPLOYMENT_TARGET= \
   BUILD_DIR="$TEST_DIR/active-sdk-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/active-sdk-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$active_sdk_output" 2>&1; then
    printf '%s\n' 'error: active SDK was rejected without an override.' >&2
    cat "$active_sdk_output" >&2
    exit 1
fi
grep -Fq 'macOS SDK version:       15.0' "$active_sdk_output"

# When the running OS is newer than an explicitly selected older SDK, the
# automatic deployment target should clamp to the SDK default. The explicitly
# selected SDK works even if xcrun cannot locate the default SDK.
older_sdk_output="$TEST_DIR/older-sdk-output"
if ! TEST_MISSING_ACTIVE_SDK=1 SDKROOT="$SELECTED_SDK" \
   MACOSX_DEPLOYMENT_TARGET= \
   BUILD_DIR="$TEST_DIR/older-sdk-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/older-sdk-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$older_sdk_output" 2>&1; then
    printf '%s\n' \
        'error: macOS wrapper rejected an older SDK on a newer host.' >&2
    cat "$older_sdk_output" >&2
    exit 1
fi
grep -Fq 'macOS deployment target: 13.3 (sdk-default)' "$older_sdk_output"
grep -Fq 'builder reached' "$older_sdk_output"

# A beta/newer SDK on an older host should keep the host runtime as the
# automatic deployment target so build-time executables remain runnable.
beta_sdk_output="$TEST_DIR/beta-sdk-output"
if ! WHP_MACOS_ALLOW_OLDER_SDK=0 SDKROOT="$BETA_SDK" \
   MACOSX_DEPLOYMENT_TARGET= \
   BUILD_DIR="$TEST_DIR/beta-sdk-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/beta-sdk-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$beta_sdk_output" 2>&1; then
    printf '%s\n' \
        'error: macOS wrapper rejected a newer SDK on an older host.' >&2
    cat "$beta_sdk_output" >&2
    exit 1
fi
grep -Fq 'macOS SDK version:       16.0 beta 2' "$beta_sdk_output"
grep -Fq 'macOS SDK numeric base:  16.0' "$beta_sdk_output"
grep -Fq 'macOS deployment target: 15.0 (host)' "$beta_sdk_output"
grep -Fq 'builder reached' "$beta_sdk_output"

# The generic stage consumes macOS policy resolved by the wrapper; it no longer
# rediscovers SDK/compiler identity.  Supply that resolved state explicitly.
stage_output="$TEST_DIR/stage-output"
SDKROOT="$SELECTED_SDK" \
MACOS_SDK_VERSION=13.3 \
MACOSX_DEPLOYMENT_TARGET=13.0 \
DEVELOPER_DIR="$DEVELOPER_DIR_FIXTURE" \
CC="$CLANG" CXX="$CLANGXX" OBJC="$CLANG" \
CC_FOR_BUILD="$CLANG" CXX_FOR_BUILD="$CLANGXX" OBJC_FOR_BUILD="$CLANG" \
STRIP_FOR_BUILD="$STRIP" \
BUILD_DIR="$TEST_DIR/stage-build" \
OPENBIOS_TOOLS_DIR="$TEST_DIR/stage-tools" \
SOURCE_DIR="$SOURCE_DIR" \
bash --noprofile --norc -c '
    source "$SOURCE_DIR/scripts/whp-build/stages.bash"
    whp_prepare_build
    printf "selected SDK version: %s\n" "$MACOS_SDK_VERSION"
' >"$stage_output" 2>&1
if ! grep -Fq 'selected SDK version: 13.3' "$stage_output"; then
    printf '%s\n' \
        'error: build stages changed the SDK identity resolved by the wrapper.' >&2
    cat "$stage_output" >&2
    exit 1
fi

legacy_build="$TEST_DIR/legacy-owned-build"
mkdir -p "$legacy_build"
cat > "$legacy_build/.whp-macos-build-identity" <<EOF
SCHEMA=3
SOURCE_DIR=$SOURCE_DIR
BUILD_DIR=$legacy_build
PROCESS_ARCH=aarch64
HOST_ARCH=aarch64
EOF

if ! SOURCE_DIR="$SOURCE_DIR" LEGACY_BUILD="$legacy_build" \
    bash --noprofile --norc -c '
        source "$SOURCE_DIR/scripts/macos-build-hygiene.bash"
        whp_build_tree_owned "$LEGACY_BUILD"
        [[ "$(whp_recorded_host_arch "$LEGACY_BUILD/.whp-macos-build-identity")" == arm64 ]]
    '; then
    printf '%s\n' \
        'error: legacy macOS WHP ownership identity was not accepted for arm64 migration.' >&2
    exit 1
fi

foreign_build="$TEST_DIR/foreign-build"
mkdir -p "$foreign_build"
cat > "$foreign_build/.whp-macos-build-identity" <<EOF
SCHEMA=3
SOURCE_DIR=$TEST_DIR/not-this-checkout
HOST_ARCH=arm64
EOF
if SOURCE_DIR="$SOURCE_DIR" FOREIGN_BUILD="$foreign_build" \
    bash --noprofile --norc -c '
        source "$SOURCE_DIR/scripts/macos-build-hygiene.bash"
        whp_build_tree_owned "$FOREIGN_BUILD"
    '; then
    printf '%s\n' \
        'error: macOS ownership guard accepted an identity from another source checkout.' >&2
    exit 1
fi

# A non-bootstrap Clang installation may carry its own LLVM archive tools.
# Prefer them only when the complete archive family is available beside the
# selected compiler.  A partial family must fall back to Apple's tools instead
# of mixing object/archive toolchains.
for tool in llvm-ar llvm-ranlib llvm-nm; do
    cat > "$FAKE_BIN/$tool" <<'EOF'
#!/usr/bin/env bash
exit 0
EOF
    chmod +x "$FAKE_BIN/$tool"
done

llvm_archive_output="$TEST_DIR/llvm-archive-output"
if ! AR= RANLIB= NM= \
   SDKROOT="$SELECTED_SDK" \
   MACOSX_DEPLOYMENT_TARGET=13.0 \
   BUILD_DIR="$TEST_DIR/llvm-archive-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/llvm-archive-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$llvm_archive_output" 2>&1; then
    printf '%s\n' \
        'error: macOS wrapper rejected a complete sibling LLVM archive family.' >&2
    cat "$llvm_archive_output" >&2
    exit 1
fi
grep -Fq "QEMU archiver:           $FAKE_BIN/llvm-ar" "$llvm_archive_output"
grep -Fq "QEMU archive indexer:    $FAKE_BIN/llvm-ranlib" "$llvm_archive_output"
grep -Fq "QEMU symbol reader:      $FAKE_BIN/llvm-nm" "$llvm_archive_output"

rm -f "$FAKE_BIN/llvm-ranlib"
partial_archive_output="$TEST_DIR/partial-archive-output"
if ! AR= RANLIB= NM= \
   SDKROOT="$SELECTED_SDK" \
   MACOSX_DEPLOYMENT_TARGET=13.0 \
   BUILD_DIR="$TEST_DIR/partial-archive-build" \
   OPENBIOS_TOOLS_DIR="$TEST_DIR/partial-archive-tools" \
   WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
   bash "$SOURCE_DIR/scripts/macos-builder.bash" \
       >"$partial_archive_output" 2>&1; then
    printf '%s\n' \
        'error: macOS wrapper rejected the portable archive-tool fallback.' >&2
    cat "$partial_archive_output" >&2
    exit 1
fi
grep -Fq 'QEMU archiver:           /usr/bin/ar' "$partial_archive_output"
grep -Fq 'QEMU archive indexer:    /usr/bin/ranlib' "$partial_archive_output"
grep -Fq 'QEMU symbol reader:      /usr/bin/nm' "$partial_archive_output"

# Darwin's late Meson native file used to force /usr/bin/ar, nm, and ranlib
# after build.sh had selected a coherent native LLVM tool family.  Keep Apple
# tools as PATH-independent fallbacks in the wrapper, preserve explicit
# selections, and allow a complete compiler-sibling LLVM archive family to win.
# The later native file must remain unable to overwrite that decision.
macos_builder="$SOURCE_DIR/scripts/macos-builder.bash"
darwin_native="$SOURCE_DIR/configs/meson/darwin.txt"
for expected in \
    'AR="$(whp_apple_find_tool ar system)"' \
    'NM="$(whp_apple_find_tool nm system)"' \
    'RANLIB="$(whp_apple_find_tool ranlib system)"' \
    'STRIP="$(whp_apple_find_tool strip system)"' \
    'LIPO="$(whp_apple_find_tool lipo system)"'; do
    if ! grep -Fq "$expected" "$macos_builder"; then
        printf 'error: missing Darwin tool default: %s\n' "$expected" >&2
        exit 1
    fi
done
if grep -Eq '^(ar|nm|ranlib|strip)[[:space:]]*=' "$darwin_native"; then
    printf '%s\n' \
        'error: Darwin native file overrides configure-selected archive tools.' >&2
    cat "$darwin_native" >&2
    exit 1
fi

# Configure must not inherit optional LLD prefetch-worker flags.
# The Ninja/LLVM parallel job budget is independent of linker options.
native_tools="$TEST_DIR/native-llvm"
mkdir -p "$native_tools/bin"
printf '#!/bin/sh\nexit 0\n' > "$native_tools/bin/ld64.lld"
chmod +x "$native_tools/bin/ld64.lld"

linker_env=(
    SDKROOT="$SELECTED_SDK"
    MACOSX_DEPLOYMENT_TARGET=13.0
    WHP_BUILD_BASH="$FAKE_BIN/build-bash"
    NATIVE_LLVM_DIR="$native_tools"
    LD="$native_tools/bin/ld64.lld"
    NATIVE_LLVM_LDFLAG=-fuse-ld=lld
    CC="$CLANG"
    CXX="$CLANGXX"
)
link_default="$TEST_DIR/llvm-no-config-workers"
env "${linker_env[@]}" NATIVE_LLVM_READ_WORKERS=2 JOBS=3 \
    BUILD_DIR="$TEST_DIR/linker-no-workers-build" \
    OPENBIOS_TOOLS_DIR="$TEST_DIR/linker-no-workers-tools" \
    bash "$SOURCE_DIR/scripts/macos-builder.bash" > "$link_default" 2>&1
grep -Fq 'NATIVE_LLVM_READ_WORKERS is ignored' "$link_default"
grep '^LDFLAGS=' "$link_default" | grep -Fq -- '-Wl,-dead_strip'
if grep '^LDFLAGS=' "$link_default" | grep -Eq -- '(--read-workers|-Wl,-O2)'; then
    printf 'error: unportable worker or Apple linker option reached QEMU configure\n' >&2
    exit 1
fi

for bad_flag in '-Wl,--read-workers=2' '-Xlinker --read-workers=2'; do
    link_invalid="$TEST_DIR/llvm-invalid-workers"
    if env "${linker_env[@]}" LDFLAGS="$bad_flag" \
        BUILD_DIR="$TEST_DIR/linker-invalid-workers-build" \
        OPENBIOS_TOOLS_DIR="$TEST_DIR/linker-invalid-workers-tools" \
        bash "$SOURCE_DIR/scripts/macos-builder.bash" > "$link_invalid" 2>&1; then
        printf 'error: configure accepted unsupported worker flags: %s\n' "$bad_flag" >&2
        exit 1
    fi
    grep -Fq 'cannot appear in global LDFLAGS during QEMU configure' "$link_invalid"
done

# Complete threads options are normalized to the canonical linker spelling.
# Comma-separated values and -Xlinker misuse remain unsupported.
bad_thread_flags=(
    '-Wl,-threads,2'
    '-Wl,--threads,2'
    '-Xlinker -threads'
    '-Xlinker=--threads'
)
for i in "${!bad_thread_flags[@]}"; do
    bad_flag="${bad_thread_flags[$i]}"
    bad_output="$TEST_DIR/invalid-thread-option-$i.log"
    if env "${linker_env[@]}" LDFLAGS="$bad_flag" \
        BUILD_DIR="$TEST_DIR/invalid-thread-option-$i" \
        OPENBIOS_TOOLS_DIR="$TEST_DIR/invalid-thread-tools-$i" \
        bash "$SOURCE_DIR/scripts/macos-builder.bash" > "$bad_output" 2>&1; then
        printf 'error: invalid Mach-O thread flag accepted: %s\n' "$bad_flag" >&2
        exit 1
    fi
    grep -Eq 'unsupported Mach-O linker thread flag (in LDFLAGS|after -Xlinker)' "$bad_output"
done

# The supported spelling families converge on -Wl,--threads[=N].
thread_options=(
    '-threads' '-threads=2' '--threads' '--threads=2'
    '-Wl,-threads' '-Wl,-threads=2'
    '-Wl,--threads' '-Wl,--threads=2'
)
for i in "${!thread_options[@]}"; do
    thread_flag="${thread_options[$i]}"
    normalized_flag="$thread_flag"
    case "$thread_flag" in
        -threads|--threads) normalized_flag='-Wl,--threads' ;;
        -threads=*|--threads=*) normalized_flag="-Wl,--threads=${thread_flag#*=}" ;;
    esac
    supported_log="$TEST_DIR/supported-thread-option-$i.log"
    env "${linker_env[@]}" TEST_LLD_THREADS=accept \
        LDFLAGS="$thread_flag" \
        BUILD_DIR="$TEST_DIR/supported-thread-option-$i" \
        OPENBIOS_TOOLS_DIR="$TEST_DIR/supported-thread-tools-$i" \
        bash "$SOURCE_DIR/scripts/macos-builder.bash" > "$supported_log" 2>&1
    grep '^LDFLAGS=' "$supported_log" | grep -Fq -- "$normalized_flag"

    rejected_log="$TEST_DIR/rejected-thread-option-$i.log"
    if env "${linker_env[@]}" TEST_LLD_THREADS=reject \
        LDFLAGS="$thread_flag" \
        BUILD_DIR="$TEST_DIR/rejected-thread-option-$i" \
        OPENBIOS_TOOLS_DIR="$TEST_DIR/rejected-thread-tools-$i" \
        bash "$SOURCE_DIR/scripts/macos-builder.bash" > "$rejected_log" 2>&1; then
        printf 'error: unsupported LLD accepted %s\n' "$thread_flag" >&2
        exit 1
    fi
    grep -Fq 'selected Mach-O linker does not accept' "$rejected_log"

    apple_log="$TEST_DIR/apple-thread-option-$i.log"
    if env SDKROOT="$SELECTED_SDK" MACOSX_DEPLOYMENT_TARGET=13.0 \
        WHP_BUILD_BASH="$FAKE_BIN/build-bash" \
        CC="$CLANG" CXX="$CLANGXX" LDFLAGS="$thread_flag" \
        NATIVE_LLVM_DIR= NATIVE_LLVM_LDFLAG= LD= \
        BUILD_DIR="$TEST_DIR/apple-thread-option-$i" \
        OPENBIOS_TOOLS_DIR="$TEST_DIR/apple-thread-tools-$i" \
        bash "$SOURCE_DIR/scripts/macos-builder.bash" > "$apple_log" 2>&1; then
        printf 'error: Apple linker accepted LLVM-only %s\n' "$thread_flag" >&2
        exit 1
    fi
    # The earlier driver guard may reject the same invalid Apple-ld flag
    # before the lower-level Mach-O linker probe sees it.
    grep -Eq 'selected Mach-O linker does not accept|uses Mach-O LLD worker option with Apple ld' "$apple_log"
done

# The first stage pins the SDK version, not merely its directory.
(
    source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    unset WHP_PINNED_MACOS_SDKROOT WHP_PINNED_MACOS_SDK_VERSION WHP_PINNED_MACOS_DEVELOPER_DIR
    unset WHP_PINNED_MACOS_SDK_VERSION_RAW WHP_PINNED_MACOS_SDK_BUILD_VERSION
    export SDKROOT="$SELECTED_SDK" DEVELOPER_DIR="$DEVELOPER_DIR_FIXTURE"
    whp_apple_pin_sdk
    test "$MACOS_SDK_VERSION" = 13.3
    whp_apple_pin_sdk
    if SDKROOT="$ACTIVE_SDK" whp_apple_pin_sdk; then
        echo "error: pinned SDK path changed" >&2
        exit 1
    fi
    if WHP_PINNED_MACOS_SDK_VERSION=13.2 whp_apple_pin_sdk; then
        echo "error: pinned SDK version changed at the same path" >&2
        exit 1
    fi
)

# Prerelease syntax must not enter numeric compiler deployment flags.
(
    source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    for version in '16.0alpha1' '16.0 beta 2' '16.0b3' '16.0-rc.1' \
        '16.0 (Developer Preview)' '16.0 Seed 4' '16.0-preview.2' \
        '16.0-nightly+build.7' '16.0'; do
        test "$(whp_apple_sdk_numeric_version "$version")" = 16.0
        if whp_apple_sdk_version_is_older "$version" 15.0; then
            echo "error: prerelease incorrectly considered older: $version" >&2
            exit 1
        else
            test "$?" = 1
        fi
    done
    for version in '16..0' '16.0.0.1' '16.0;bad' 'not-a-version'; do
        if whp_apple_sdk_numeric_version "$version"; then
            echo "error: accepted malformed version: $version" >&2
            exit 1
        fi
    done
    whp_apple_sdk_version_is_older '15.0 beta 1' '16.0 rc 1'
    unset WHP_PINNED_MACOS_SDKROOT WHP_PINNED_MACOS_SDK_VERSION WHP_PINNED_MACOS_DEVELOPER_DIR
    unset WHP_PINNED_MACOS_SDK_VERSION_RAW WHP_PINNED_MACOS_SDK_BUILD_VERSION
    export SDKROOT="$BETA_SDK" DEVELOPER_DIR="$DEVELOPER_DIR_FIXTURE"
    export TEST_BETA_VERSION='16.0 beta 2' TEST_SDK_BUILD_VERSION=24A123b
    whp_apple_pin_sdk
    test "$MACOS_SDK_VERSION" = 16.0
    test "$MACOS_SDK_VERSION_RAW" = '16.0 beta 2'
    test "$MACOS_SDK_BUILD_VERSION" = 24A123b
    if TEST_BETA_VERSION='16.0 rc 1' whp_apple_pin_sdk; then
        echo 'error: prerelease label changed within one build' >&2
        exit 1
    fi
    if TEST_SDK_BUILD_VERSION=24A124c whp_apple_pin_sdk; then
        echo 'error: SDK build version changed within one build' >&2
        exit 1
    fi
)
printf 'macOS SDK selection tests: passed\n'
