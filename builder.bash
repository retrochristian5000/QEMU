#!/usr/bin/env bash

set -euo pipefail

# Preserve the public build.sh policy boundary even if this Bash runner
# is called through a symlink in another directory.
whp_entry=${BASH_SOURCE[0]}
case "$whp_entry" in
    */*) ;;
    *)
        if [ -f "$whp_entry" ]; then
            # Explicit interpreter calls can supply a bare local script filename.
            whp_entry=./$whp_entry
        else
            whp_entry=$(command -v "$whp_entry") || exit 1
        fi
        ;;
esac
whp_depth=0
while [[ -L "$whp_entry" ]]; do
    whp_depth=$((whp_depth + 1))
    if (( whp_depth > 16 )); then
        printf 'error: QEMU Bash runner symlink loop: %s\n' "${BASH_SOURCE[0]}" >&2
        exit 1
    fi
    whp_link=$(readlink "$whp_entry") || exit 1
    case "$whp_link" in
        /*) whp_entry=$whp_link ;;
        *) whp_entry=${whp_entry%/*}/$whp_link ;;
    esac
done
SOURCE_DIR="$(CDPATH= cd -P -- "$(dirname -- "$whp_entry")" && pwd -P)"
[ -f "$SOURCE_DIR/build.sh" ] || {
    printf 'error: Bash runner does not resolve to a QEMU checkout: %s\n' "$SOURCE_DIR" >&2
    exit 1
}
unset whp_entry whp_depth whp_link
BUILD_SYSTEM_DIR="$SOURCE_DIR/scripts/whp-build"

# builder.sh is the normalized stage runner, not a second public entry point.
# Redirect accidental direct invocations through build.sh so host policy cannot
# be bypassed.
if [[ "${WHP_BUILD_ENTRY_NORMALIZED:-0}" != 1 ]]; then
    exec "$SOURCE_DIR/build.sh" "$@"
fi

# Exhaustive cross-platform syntax validation belongs in CI. Making every
# runtime build parse every macOS/firmware helper would let an irrelevant
# optional path reject an otherwise viable QEMU host. Keep the old validation
# available as an explicit diagnostic switch.
case "${WHP_RUNTIME_PREFLIGHT:-0}" in
    0) ;;
    1)
        source "$BUILD_SYSTEM_DIR/preflight.bash"
        whp_validate_build_scripts
        ;;
    *)
        printf 'error: WHP_RUNTIME_PREFLIGHT must be 0 or 1\n' >&2
        exit 1
        ;;
esac

# Keep module loading beside the execution order so the build has one
# production orchestrator. Load the shared shell helpers again in this
# Bash process, since the launcher's exec discards its function definitions.
source "$BUILD_SYSTEM_DIR/shell-functions.sh"
source "$BUILD_SYSTEM_DIR/common.bash"
source "$BUILD_SYSTEM_DIR/prepare-build.bash"
source "$BUILD_SYSTEM_DIR/diagnostics.bash"
source "$BUILD_SYSTEM_DIR/prepare-sources.bash"
source "$BUILD_SYSTEM_DIR/prepare-seabios-grub.bash"
source "$BUILD_SYSTEM_DIR/prepare-mold.bash"
source "$BUILD_SYSTEM_DIR/host-cpu-tuning.bash"
source "$BUILD_SYSTEM_DIR/configure.bash"
source "$BUILD_SYSTEM_DIR/homebrew-deps.bash"

# CPU tuning belongs to QEMU host objects only. Remove inherited copies before
# any preparation stage so they cannot leak into firmware or bootstrap tools.
whp_strip_inherited_host_cpu_tuning

# The public entry and whp_prepare_host_tools own native *_FOR_BUILD
# compiler selection. QEMU host artifact CC/CXX can change after LLVM
# promotion without changing the already-selected bootstrap tools.
# Preparation must see the requested build outputs.  A command such as
# `./build.sh qemu-system-ppc` is a run-specific request and must be able to
# expand an existing incremental build even when the saved PPC toggle is off.
whp_prepare_build "$@"

source "$BUILD_SYSTEM_DIR/target-policy.bash"
source "$BUILD_SYSTEM_DIR/macos-dependency-policy.bash"
whp_prepare_seabios_grub_sources
whp_prepare_mold
source "$BUILD_SYSTEM_DIR/artifact-policy.bash"
printf '%s\n' 'WHP phase: configure (Meson)'
whp_configure_build
# Configuration arguments are not needed by the compilation or test stages.
unset configure_args
source "$BUILD_SYSTEM_DIR/build-targets.bash"
printf 'WHP phase: build (jobs=%s)\n' "$JOBS"
whp_build_targets "$@"

printf '%s\n' 'WHP phase: verify build outputs'
source "$BUILD_SYSTEM_DIR/post-build.bash"
whp_verify_build_outputs "$@"
