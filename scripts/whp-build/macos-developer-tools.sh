#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Resolve the selected Apple developer installation. Full Xcode and standalone
# Command Line Tools (CLT) are separate roots and must not be mixed.

whp_apple_developer_root()
(
    if [ -n "${DEVELOPER_DIR:-}" ]; then
        developer=$DEVELOPER_DIR
        origin=DEVELOPER_DIR
    else
        origin=xcode-select
        command -v xcode-select >/dev/null 2>&1 || {
            printf '%s\n' 'error: xcode-select is unavailable' >&2
            exit 1
        }
        developer=$(xcode-select -p 2>/dev/null) || {
            printf '%s\n' 'error: no active Apple developer directory (xcode-select -p failed)' >&2
            printf '%s\n' '  Select an installed Xcode or Command Line Tools directory before building.' >&2
            exit 1
        }
    fi
    # DEVELOPER_DIR can name the Xcode.app bundle instead of Contents/Developer.
    case "$developer" in *.app) developer=$developer/Contents/Developer ;; esac
    [ -d "$developer" ] || {
        printf 'error: selected Apple developer directory does not exist: %s (source: %s)\n' \
            "$developer" "$origin" >&2
        printf '%s\n' '  The selected Xcode/CLT installation may have been moved or removed.' >&2
        printf '%s\n' '  Select an installed developer root (xcode-select --switch), or set DEVELOPER_DIR for this build.' >&2
        exit 1
    }
    CDPATH= cd -P -- "$developer" && pwd -P
)

whp_apple_developer_kind()
{
    case "$1" in
        /Library/Developer/CommandLineTools) printf '%s\n' clt ;;
        */Contents/Developer) printf '%s\n' xcode ;;
        *) printf '%s\n' other ;;
    esac
}

whp_apple_require_under_root()
(
    candidate=$1
    label=$2
    developer=$(whp_apple_developer_root) || exit 1
    [ -d "$candidate" ] || {
        printf 'error: %s directory does not exist: %s\n' "$label" "$candidate" >&2
        exit 1
    }
    actual=$(CDPATH= cd -P -- "$candidate" && pwd -P) || exit 1
    case "$actual" in
        "$developer"|"$developer"/*) ;;
        *)
            printf 'error: %s is outside the selected Apple developer directory\n' "$label" >&2
            printf '  selected: %s\n  supplied: %s\n' "$developer" "$actual" >&2
            exit 1
            ;;
    esac
)

# Reject non-macOS platform subtrees even if a misplaced SDK is named
# MacOSX.sdk or a compiler executable has the expected name.
whp_apple_require_macos_platform()
(
    whp_apple_path=$1
    case "$whp_apple_path" in
        */Platforms/MacOSX.platform/Developer/*) ;;
        */Platforms/*)
            printf 'error: non-macOS Apple platform in native bootstrap: %s\n' \
                "$whp_apple_path" >&2
            exit 1
            ;;
    esac
)

whp_apple_find_tool()
(
    name=$1
    tool_class=${2:-developer}
    # /usr/bin carries legitimate Apple shims for native system utilities.
    # Accept those only for a narrow allowlist, never for compiler drivers.
    case "$tool_class" in
        developer) ;;
        system)
            case "$name" in ar|ranlib|nm|strip|lipo|ld) ;;
                *) printf 'error: unsupported Apple system tool: %s\n' "$name" >&2; exit 1 ;;
            esac
            ;;
        *) printf 'error: invalid Apple tool class: %s\n' "$tool_class" >&2; exit 1 ;;
    esac
    # Validate the selected installation before invoking xcrun: an obsolete
    # xcode-select entry must not silently choose a different Xcode/CLT.
    developer=$(whp_apple_developer_root) || exit 1
    sdk=macosx
    if [ -n "${SDKROOT:-}" ]; then
        sdk=$(DEVELOPER_DIR="$developer" whp_apple_select_sdk) || exit 1
    fi
    whp_xcrun_tool=${WHP_XCRUN_SEED:-xcrun}
    command -v "$whp_xcrun_tool" >/dev/null 2>&1 || {
        printf '%s\n' 'error: xcrun is unavailable' >&2
        exit 1
    }
    # Archive tools may move when Xcode/CLT updates; bypass stale xcrun
    # paths only for these lookup operations, not every compiler call.
    case "$name" in ar|ranlib) export xcrun_nocache=1 ;; esac
    tool=$(DEVELOPER_DIR="$developer" "$whp_xcrun_tool" --sdk "$sdk" --find "$name" 2>/dev/null) || {
        printf 'error: selected Apple developer directory has no %s tool: %s\n' "$name" "$developer" >&2
        exit 1
    }
    [ -x "$tool" ] || {
        printf 'error: selected Apple tool is not executable: %s\n' "$tool" >&2
        exit 1
    }
    # xcrun --find may resolve an Apple system shim outside the selected
    # developer root. An exact /usr/bin/name is valid only for system tools.
    if [ "$tool_class" = system ] && [ "$tool" = "/usr/bin/$name" ]; then
        printf '%s\n' "$tool"
        exit 0
    fi
    whp_apple_require_under_root "${tool%/*}" "$name tool" || exit 1
    whp_apple_require_macos_platform "$tool" || exit 1
    printf '%s\n' "$tool"
)

whp_apple_check_sdkroot()
(
    sdk=$1
    [ -d "$sdk" ] || {
        printf 'error: selected macOS SDK does not exist: %s\n' "$sdk" >&2
        printf '%s\n' '  If SDKROOT refers to an uninstalled SDK, unset it before starting a new build.' >&2
        exit 1
    }
    # Check the requested path as well as the resolved one: an alias inside
    # iPhoneOS.platform must not launder an otherwise valid MacOSX.sdk.
    whp_apple_require_macos_platform "$sdk" || exit 1
    canonical=$(CDPATH= cd -P -- "$sdk" && pwd -P) || exit 1
    case "${canonical##*/}" in
        MacOSX*.sdk) ;;
        *)
            printf 'error: not a native macOS SDK: %s\n' "$canonical" >&2
            exit 1
            ;;
    esac
    whp_apple_require_under_root "$canonical" "macOS SDK" || exit 1
    whp_apple_require_macos_platform "$canonical" || exit 1
    # A directory named MacOSX.sdk is not sufficient: bootstrap components
    # consume POSIX, C library, and Apple platform headers before QEMU builds.
    # Validate their source in the selected SDK rather than searching /usr/include
    # (which is intentionally absent on current macOS installations).
    if [ ! -d "$canonical/usr/include" ]; then
        printf 'error: selected macOS SDK is missing include directory: %s/usr/include\n' "$canonical" >&2
        exit 1
    fi
    for header in stdio.h stdlib.h unistd.h sys/types.h TargetConditionals.h; do
        if [ ! -f "$canonical/usr/include/$header" ] || [ ! -r "$canonical/usr/include/$header" ]; then
            printf 'error: selected macOS SDK is missing system header %s: %s\n' \
                "$header" "$canonical/usr/include/$header" >&2
            exit 1
        fi
    done
)

whp_apple_find_sdk()
(
    # Confirm the selected root before asking xcrun for an SDK. Pin that
    # root only for discovery and verification; do not change global state.
    developer=$(whp_apple_developer_root) || exit 1
    whp_xcrun_tool=${WHP_XCRUN_SEED:-xcrun}
    command -v "$whp_xcrun_tool" >/dev/null 2>&1 || {
        printf '%s\n' 'error: xcrun is unavailable' >&2
        exit 1
    }
    # SDK installations can disappear or change while xcrun retains a path.
    # Bypass only this lookup; do not purge the system-wide tool cache.
    sdk=$(SDKROOT= xcrun_nocache=1 DEVELOPER_DIR="$developer" \
        "$whp_xcrun_tool" --sdk macosx --show-sdk-path 2>/dev/null) || {
        printf 'error: selected Apple developer directory has no macOS SDK: %s\n' "$developer" >&2
        exit 1
    }
    DEVELOPER_DIR="$developer" whp_apple_check_sdkroot "$sdk" || exit 1
    # Return the same physical SDK path that was actually validated.
    CDPATH= cd -P -- "$sdk" && pwd -P
)

# Resolve the SDK once for consumers that build from another directory.
# No caller should have to interpret a relative SDKROOT or re-resolve a
# symlink after the developer-root and header checks have completed.
whp_apple_select_sdk()
(
    sdk=${SDKROOT:-}
    if [ -n "$sdk" ]; then
        whp_apple_check_sdkroot "$sdk" || exit 1
        CDPATH= cd -P -- "$sdk" && pwd -P
    else
        whp_apple_find_sdk
    fi
)

# Enforce active SDK precedence at build entry points, not on every
# compiler-seed lookup. Deliberately older SDKs require an explicit opt-in.
# Accept numeric SDK releases with an optional printable prerelease/build
# qualifier. Only the numeric release participates in deployment arithmetic.
# Examples: 27.3beta2, 27.3 beta 2, 27.3-rc.1, 27.3 (Developer Preview).
whp_apple_sdk_numeric_version()
{
    printf '%s\n' "$1" | LC_ALL=C awk '
        NR == 1 {
            if (!match($0, /^[0-9]+([.][0-9]+)?([.][0-9]+)?/)) exit 1
            base = substr($0, 1, RLENGTH)
            suffix = substr($0, RLENGTH + 1)
            sub(/^[ ]+/, "", suffix)
            if (suffix != "" &&
                suffix !~ /^([A-Za-z]|[-+][A-Za-z0-9]|[(][A-Za-z])[A-Za-z0-9 ._+()-]*$/)
                exit 1
        }
        END { if (NR != 1 || base == "" || (suffix != "" &&
            suffix !~ /^([A-Za-z]|[-+][A-Za-z0-9]|[(][A-Za-z])[A-Za-z0-9 ._+()-]*$/)) exit 1
            print base
        }
    '
}

whp_apple_sdk_version_is_older()
(
    selected=$(whp_apple_sdk_numeric_version "$1") || exit 2
    active=$(whp_apple_sdk_numeric_version "$2") || exit 2
    awk -v selected="$selected" -v active="$active" '
        BEGIN {
            n = split(selected, s, /[.]/)
            m = split(active, a, /[.]/)
            if (n < 1 || n > 3 || m < 1 || m > 3) exit 2
            for (i = 1; i <= n; i++) if (s[i] !~ /^[0-9]+$/) exit 2
            for (i = 1; i <= m; i++) if (a[i] !~ /^[0-9]+$/) exit 2
            for (i = 1; i <= 3; i++) {
                left = i <= n ? s[i] + 0 : 0
                right = i <= m ? a[i] + 0 : 0
                if (left < right) exit 0
                if (left > right) exit 1
            }
            exit 1
        }
    '
)

whp_apple_require_current_sdk()
(
    selected_sdk=$1
    case "${WHP_MACOS_ALLOW_OLDER_SDK:-0}" in
        0) ;;
        1) exit 0 ;;
        *)
            printf 'error: WHP_MACOS_ALLOW_OLDER_SDK must be 0 or 1\n' >&2
            exit 1
            ;;
    esac

    # Compare only against the active SDK in the selected Xcode/CLT root.
    # Never select a different developer installation implicitly.
    active_sdk=$(SDKROOT= whp_apple_find_sdk 2>/dev/null || true)
    [ -n "$active_sdk" ] || exit 0
    [ "$selected_sdk" = "$active_sdk" ] && exit 0

    developer=$(whp_apple_developer_root) || exit 1
    whp_xcrun_tool=${WHP_XCRUN_SEED:-xcrun}
    selected_version=$(DEVELOPER_DIR="$developer" "$whp_xcrun_tool" \
        --sdk "$selected_sdk" --show-sdk-version 2>/dev/null) || {
        printf 'error: cannot read the selected macOS SDK version: %s\n' \
            "$selected_sdk" >&2
        exit 1
    }
    active_version=$(DEVELOPER_DIR="$developer" "$whp_xcrun_tool" \
        --sdk "$active_sdk" --show-sdk-version 2>/dev/null) || {
        printf 'error: cannot read the active macOS SDK version: %s\n' \
            "$active_sdk" >&2
        exit 1
    }

    if whp_apple_sdk_version_is_older "$selected_version" "$active_version"; then
        printf '%s\n' \
            "error: selected macOS SDK $selected_version is older than active SDK $active_version." \
            "  selected: $selected_sdk" \
            "  active:   $active_sdk" \
            'Unset stale SDKROOT to use the active SDK, or set' \
            'WHP_MACOS_ALLOW_OLDER_SDK=1 for an intentional compatibility build.' >&2
        exit 1
    else
        status=$?
        if [ "$status" -ne 1 ]; then
            printf 'error: invalid macOS SDK version comparison: %s versus %s\n' \
                "$selected_version" "$active_version" >&2
            exit 1
        fi
    fi
)

# Capture the SDK version before any native bootstrap, and reject changes
# within a build invocation. The deployment target is independent.
whp_apple_sdk_version()
(
    sdk=$1
    developer=$(whp_apple_developer_root) || exit 1
    tool=${WHP_XCRUN_SEED:-xcrun}
    version=$(DEVELOPER_DIR="$developer" "$tool" --sdk "$sdk" --show-sdk-version) || exit 1
    if ! whp_apple_sdk_numeric_version "$version" >/dev/null; then
        printf 'error: invalid macOS SDK version: %s\n' "$version" >&2
        exit 1
    fi
    printf '%s\n' "$version"
)

# xcrun may report the same numeric version for multiple SDK seeds.
# Older tool installations can lack this query; do not reject them solely
# for that reason, but preserve the identifier whenever it is available.
whp_apple_sdk_build_version()
(
    sdk=$1
    developer=$(whp_apple_developer_root) || exit 1
    tool=${WHP_XCRUN_SEED:-xcrun}
    build=$(DEVELOPER_DIR="$developer" "$tool" --sdk "$sdk" --show-sdk-build-version 2>/dev/null) || exit 0
    if [ -n "$build" ]; then
        case "$build" in
            *[!a-zA-Z0-9._-]*)
                printf 'error: invalid macOS SDK build version: %s\n' "$build" >&2
                exit 1 ;;
        esac
    fi
    printf '%s\n' "$build"
)

whp_apple_verify_sdk_identity()
(
    sdk=$1
    raw=$(whp_apple_sdk_version "$sdk") || exit 1
    version=$(whp_apple_sdk_numeric_version "$raw") || exit 1
    build=$(whp_apple_sdk_build_version "$sdk") || exit 1
    developer=$(whp_apple_developer_root) || exit 1
    if [ -n "${WHP_PINNED_MACOS_SDKROOT:-}" ] &&
       { [ "$sdk" != "$WHP_PINNED_MACOS_SDKROOT" ] ||
         [ "$version" != "${WHP_PINNED_MACOS_SDK_VERSION:-}" ] ||
         [ "$raw" != "${WHP_PINNED_MACOS_SDK_VERSION_RAW:-${WHP_PINNED_MACOS_SDK_VERSION:-}}" ] ||
         [ "$build" != "${WHP_PINNED_MACOS_SDK_BUILD_VERSION:-}" ] ||
         [ "$developer" != "${WHP_PINNED_MACOS_DEVELOPER_DIR:-}" ]; }; then
        printf 'error: macOS SDK identity changed during build\n  pinned: %s (%s; build %s), %s\n  actual: %s (%s; build %s), %s\n' \
            "$WHP_PINNED_MACOS_SDKROOT" "${WHP_PINNED_MACOS_SDK_VERSION_RAW:-${WHP_PINNED_MACOS_SDK_VERSION:-}}" "${WHP_PINNED_MACOS_SDK_BUILD_VERSION:-}" "${WHP_PINNED_MACOS_DEVELOPER_DIR:-}" \
            "$sdk" "$raw" "$build" "$developer" >&2
        exit 1
    fi
    printf '%s|%s\n' "$raw" "$build"
)

whp_apple_pin_sdk()
{
    DEVELOPER_DIR=$(whp_apple_developer_root) || return 1
    export DEVELOPER_DIR
    SDKROOT=$(whp_apple_select_sdk) || return 1
    export SDKROOT
    whp_sdk_identity=$(whp_apple_verify_sdk_identity "$SDKROOT") || return 1
    MACOS_SDK_VERSION_RAW=${whp_sdk_identity%|*}
    MACOS_SDK_BUILD_VERSION=${whp_sdk_identity##*|}
    MACOS_SDK_VERSION=$(whp_apple_sdk_numeric_version "$MACOS_SDK_VERSION_RAW") || return 1
    unset whp_sdk_identity
    WHP_PINNED_MACOS_SDKROOT=$SDKROOT
    WHP_PINNED_MACOS_SDK_VERSION=$MACOS_SDK_VERSION
    WHP_PINNED_MACOS_SDK_VERSION_RAW=$MACOS_SDK_VERSION_RAW
    WHP_PINNED_MACOS_SDK_BUILD_VERSION=$MACOS_SDK_BUILD_VERSION
    WHP_PINNED_MACOS_DEVELOPER_DIR=$DEVELOPER_DIR
    export MACOS_SDK_VERSION MACOS_SDK_VERSION_RAW MACOS_SDK_BUILD_VERSION
    export WHP_PINNED_MACOS_SDKROOT WHP_PINNED_MACOS_SDK_VERSION WHP_PINNED_MACOS_SDK_VERSION_RAW WHP_PINNED_MACOS_SDK_BUILD_VERSION WHP_PINNED_MACOS_DEVELOPER_DIR
}

# Resolve the runtime target before building any native dependency.
whp_apple_deployment_setting()
(
    name=$1
    for key in "SupportedTargets.macosx.$name" "$name"; do
        for file in "$SDKROOT/SDKSettings.json" "$SDKROOT/SDKSettings.plist"; do
            [ -f "$file" ] || continue
            value=$(plutil -extract "$key" raw -o - "$file" 2>/dev/null) || continue
            if printf '%s\n' "$value" | awk 'NR == 1 && /^[0-9]+([.][0-9]+)?([.][0-9]+)?$/ { ok=1 } END { exit !(NR==1 && ok) }'; then
                printf '%s\n' "$value"
                exit 0
            fi
        done
    done
    exit 1
)

whp_apple_resolve_deployment()
(
    host=$1
    case "$host" in
        *.*.*) host=${host%.*} ;;
    esac
    default=$(whp_apple_deployment_setting DefaultDeploymentTarget) || default=$MACOS_SDK_VERSION
    minimum=$(whp_apple_deployment_setting MinimumDeploymentTarget) || minimum=
    maximum=$(whp_apple_deployment_setting MaximumDeploymentTarget) || {
        major=${MACOS_SDK_VERSION%%.*}
        rest=${MACOS_SDK_VERSION#*.}
        [ "$rest" != "$MACOS_SDK_VERSION" ] || rest=0
        maximum="$major.${rest%%.*}.99"
    }
    target=${MACOSX_DEPLOYMENT_TARGET:-}
    if [ -n "$target" ]; then
        origin=user
    else
        target=$host
        origin=host
        if whp_apple_sdk_version_is_older "$maximum" "$target"; then
            target=$default
            origin=sdk-default
        fi
    fi
    if ! printf '%s\n' "$target" | awk 'NR == 1 && /^[0-9]+([.][0-9]+)?([.][0-9]+)?$/ { ok=1 } END { exit !(NR==1 && ok) }'; then
        printf 'error: invalid MACOSX_DEPLOYMENT_TARGET: %s\n' "$target" >&2
        exit 1
    fi
    if [ -n "$minimum" ] && whp_apple_sdk_version_is_older "$target" "$minimum"; then
        printf 'error: deployment target %s is older than the selected SDK minimum %s\n' "$target" "$minimum" >&2
        exit 1
    fi
    if whp_apple_sdk_version_is_older "$maximum" "$target"; then
        printf 'error: deployment target %s is newer than the selected SDK maximum %s\n' "$target" "$maximum" >&2
        exit 1
    fi
    printf '%s|%s\n' "$target" "$origin"
)
