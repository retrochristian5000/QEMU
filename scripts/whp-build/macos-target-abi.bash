#!/usr/bin/env bash

# Keep grouped EREs in variables: early Bash 3.2 cannot parse inline groups.
# Read the installed OS, not an SDK or compiler's default deployment target.
# Disable the Big Sur compatibility spelling and bypass developer-tool PATH.
macos_system_product_version()
{
    local version
    local seed_root module_path module_dir
    # Prefer the checkout already resolved by the calling build entry.
    if [[ -n "${SOURCE_DIR:-}" ]]; then
        seed_root="$SOURCE_DIR"
    else
        module_path="${BASH_SOURCE[0]}"
        case "$module_path" in
            */*) module_dir="${module_path%/*}" ;;
            *) module_dir=. ;;
        esac
        seed_root="$(CDPATH= cd -P -- "$module_dir/../.." && pwd -P)" || return 1
    fi
    if [[ "$seed_root" != /* || ! -f "$seed_root/scripts/whp-build/shell-functions.sh" ]]; then
        printf 'error: invalid QEMU SOURCE_DIR for macOS version probe: %s\n' "$seed_root" >&2
        return 1
    fi
    version="$(
        source "$seed_root/scripts/whp-build/shell-functions.sh" || exit 1
        whp_select_seed_directory "$seed_root" || exit 1
        /bin/sh "$SEEDS_DIR/sw_vers.sh" -productVersion
    )" || return 1
    local version_re='^[0-9]+(\.[0-9]+){1,2}$'
    if [[ ! "$version" =~ $version_re ]]; then
        printf 'error: invalid system macOS product version: %s\n' "$version" >&2
        return 1
    fi
    printf '%s\n' "$version"
}

# Keep the established major.minor deployment default without losing the
# full product version in the independent system identity.
macos_default_deployment_version()
{
    local version="$1"
    local version_re='^([0-9]+\.[0-9]+)(\.[0-9]+)?$'
    [[ "$version" =~ $version_re ]] || return 1
    printf '%s\n' "${BASH_REMATCH[1]}"
}

# Construct a macOS triple from the selected process/output ABI and version.
# The caller supplies either the real OS version or the deployment minimum;
# neither value is inferred from a compiler's configured target.
macos_native_triple()
{
    local selected_arch="$1" version="$2" output_arch
    case "$selected_arch" in
        arm64|aarch64) output_arch=aarch64 ;;
        arm64e) output_arch=arm64e ;;
        x86_64) output_arch=x86_64 ;;
        *) return 1 ;;
    esac
    local version_re='^[0-9]+(\.[0-9]+){1,2}$'
    [[ "$version" =~ $version_re ]] || return 1
    if [[ "$output_arch" != x86_64 ]] && (( 10#${version%%.*} < 11 )); then
        return 1
    fi
    printf '%s-apple-macosx%s\n' "$output_arch" "$version"
}

# Identify a Darwin-family target without assuming the vendor must be Apple.
# Keep the original OS spelling/version: Darwin-compatible clones need not
# share Apple's SDK, linker, deployment-version mapping, or runtime ABI.
# This is syntax/identity validation, NOT proof of ABI compatibility.
darwin_target_identity()
{
    local target="$1"
    local target_arch arch vendor rest os_name

    [[ "$target" == *-*-* ]] || return 1
    target_arch="${target%%-*}"
    rest="${target#*-}"
    vendor="${rest%%-*}"
    os_name="${rest#*-}"
    [[ "$vendor" =~ ^[a-zA-Z0-9_]+$ ]] || return 1
    case "$target_arch" in
        arm64|aarch64) arch=aarch64 ;;
        arm64e) arch=arm64e ;;
        x86_64|amd64) arch=x86_64 ;;
        *) return 1 ;;
    esac
    # Reject iOS, Catalyst, simulator, and additional target components.
    local os_re='^(darwin|macosx|macos)([0-9]+(\.[0-9]+){0,2})?$'
    [[ "$os_name" =~ $os_re ]] || return 1
    printf '%s-%s-%s\n' "$arch" "$vendor" "$os_name"
}

# Normalize the explicitly Apple-SDK macOS host ABI for C/C++ comparisons.
# Preserve the reported triple elsewhere; Darwin kernel and macOS product
# versions are not interchangeable as literal toolchain settings.
# This Apple-specific check must not become a generic Darwin compatibility
# rule; use darwin_target_identity() for vendor-independent admission.
macos_target_abi_key()
{
    local target="$1"
    local target_arch arch os_name os_kind version major minor patch

    target_arch="${target%%-*}"
    [[ "$target" == "$target_arch-apple-"* ]] || return 1
    arch="$target_arch"
    case "$arch" in
        arm64|aarch64) arch=aarch64 ;;
        arm64e) arch=arm64e ;;
        x86_64|amd64) arch=x86_64 ;;
        *) return 1 ;;
    esac
    os_name="${target#*-apple-}"
    # Reject iOS/simulator/Mac Catalyst and malformed extra target fields.
    local os_re='^(darwin|macosx|macos)([0-9]+(\.[0-9]+){0,2})?$'
    [[ "$os_name" =~ $os_re ]] || return 1
    os_kind="${BASH_REMATCH[1]}"
    version="${BASH_REMATCH[2]:-}"
    if [[ -z "$version" ]]; then
        printf '%s-apple-macosx\n' "$arch"
        return 0
    fi

    IFS=. read -r major minor patch <<< "$version"
    major=$((10#$major))
    minor=$((10#${minor:-0}))
    patch=$((10#${patch:-0}))
    if [[ "$os_kind" == darwin ]]; then
        if (( major < 4 )); then
            return 1
        elif (( major <= 19 )); then
            # Darwin 19.6 is macOS 10.15.6, not macOS 19.6.
            patch=$minor
            minor=$((major - 4))
            major=10
        elif (( major <= 24 )); then
            major=$((major - 9))
        elif (( major <= 26 )); then
            major=$((major + 1))
        fi
        # The WHP Darwin 27+ spelling uses the same major as macOS.
    fi
    printf '%s-apple-macosx%d.%d.%d\n' "$arch" "$major" "$minor" "$patch"
}

# Upgrade a validated Apple native C/C++ seed identity to the configured
# macOS *product* target. A Darwin seed version describes the kernel, not the
# deployment minimum; CMake and the MacOSX SDK own that minimum. For explicit
# arm64e, retain the pointer-authentication ABI in the upgraded triple.
# The caller must first prove the requested effective ABI with explicit
# architecture, SDK, deployment, compile/link/run probes. A seed's default
# triple is not evidence that it can produce pointer-authenticated code.
# This is deliberately NOT a generic Darwin-clone rewrite.
macos_upgrade_native_llvm_triple()
{
    local seed_triple="$1" selected_arch="$2" deployment="$3"
    local seed_abi

    seed_abi="$(macos_target_abi_key "$seed_triple")" || return 1
    case "$selected_arch" in
        arm64|aarch64)
            [[ "$seed_abi" == aarch64-apple-macosx* ]] || return 1
            ;;
        arm64e)
            case "$seed_abi" in
                aarch64-apple-macosx*|arm64e-apple-macosx*) ;;
                *) return 1 ;;
            esac
            ;;
        x86_64)
            [[ "$seed_abi" == x86_64-apple-macosx* ]] || return 1
            ;;
        *) return 1 ;;
    esac
    macos_native_triple "$selected_arch" "$deployment"
}
