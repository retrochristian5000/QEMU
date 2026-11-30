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

# Host optimization is a QEMU-only policy. Saved configuration is validated by
# config.py, but environment overrides bypass that parser and must be checked
# here before any expensive firmware/tool preparation starts. Keep the normal
# default aligned with QEMU/Meson's -O2 policy; -O3 remains an explicit opt-in.
QEMU_HOST_OPTIMIZATION="${QEMU_HOST_OPTIMIZATION:-2}"
case "$QEMU_HOST_OPTIMIZATION" in
    auto|0|1|2|3|g|s) ;;
    *)
        printf '%s\n' \
            'error: QEMU_HOST_OPTIMIZATION must be one of: auto, 0, 1, 2, 3, g, s' >&2
        exit 1
        ;;
esac
export QEMU_HOST_OPTIMIZATION

BUILD_QEMU_SYSTEM_SPARC="${BUILD_QEMU_SYSTEM_SPARC:-0}"
whp_require_boolean_values BUILD_QEMU_SYSTEM_SPARC
if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_SPARC" == 1 ]]; then
    whp_qemu_target_list_add sparc-softmmu
    whp_prepare_configure_args
fi
whp_apply_qemu_diagnostics
if [[ "$HOST_OS" == Darwin ]]; then
    whp_refresh_macos_dependency_identity
fi
# Explicit system GTK cannot consume the private GLib provider. Fail before
# GTK's transitive GLib probes rather than discovering the conflict in Meson.
if [[ "$HOST_OS" == Darwin && "$MACOS_ENABLE_GTK" == 1 ]]; then
    case "${BOOTSTRAP_GLIB:-0}:${BOOTSTRAP_GTK:-0}" in
        1:0|1:n|y:0|y:n)
            printf '%s\n' 'error: MACOS_ENABLE_GTK=1 conflicts with BOOTSTRAP_GLIB=1; select installed GLib or disable GTK' >&2
            exit 1
            ;;
    esac
fi
if [[ "$HOST_OS" == Darwin && "$MACOS_ENABLE_GTK" == 1 &&
      "${BOOTSTRAP_GTK:-0}" != 1 && "${BOOTSTRAP_GTK:-0}" != y ]]; then
    source "$SOURCE_DIR/scripts/macos-gtk-environment.bash"
    "$WHP_BUILD_BASH" --noprofile --norc \
        "$SOURCE_DIR/scripts/verify-macos-gtk.sh"
fi
whp_prepare_seabios_grub_sources
whp_prepare_mold
# QEMU's Meson build owns the host optimization baseline. Strip inherited shell
# optimization, sanitizer, coverage, and anti-optimization flags here, after
# firmware/tool bootstraps, so they cannot silently slow the QEMU host binary.
whp_strip_inherited_host_performance_overrides
# Override Meson's upstream -O2 baseline through QEMU's supported host-only
# EXTRA_CFLAGS path. This is intentionally applied after firmware/tool setup so
# an explicit optimization level cannot alter OpenBIOS, SeaBIOS, LLVM, or mold.
if [[ "$QEMU_HOST_OPTIMIZATION" != auto ]]; then
    configure_args+=(--extra-cflags="-O$QEMU_HOST_OPTIMIZATION")
fi
# The pinned SDL3 fallback is a shared library. A QEMU binary launched from
# BUILD_DIR (including after moving the build tree) must find it without
# a global install. QEMU modules can be one directory below the executable.
# Keep these paths QEMU-only; firmware/toolchain links must not inherit them.
if [[ -n "${WHP_SDL_PREFIX:-}" && "${WHP_SDL_PREFIX}" == "${WHP_RUNTIME_INSTALL_PREFIX:-}" ]]; then
    configure_args+=("--extra-ldflags=-Wl,-rpath,$WHP_SDL_PREFIX/lib")
elif [[ -n "${WHP_SDL_PREFIX:-}" ]]; then
    case "$HOST_OS" in
        Darwin)
            configure_args+=(
                '--extra-ldflags=-Wl,-rpath,@loader_path/deps/sdl3/lib'
                '--extra-ldflags=-Wl,-rpath,@loader_path/../deps/sdl3/lib'
            )
            ;;
        Linux|FreeBSD|NetBSD|OpenBSD|DragonFly|SunOS)
            configure_args+=(
                '--extra-ldflags=-Wl,-rpath,$ORIGIN/deps/sdl3/lib'
                '--extra-ldflags=-Wl,-rpath,$ORIGIN/../deps/sdl3/lib'
            )
            ;;
    esac
fi
# CPU code-generation flags belong to QEMU host objects only. Resolve and
# apply them after firmware/tool bootstraps so -march/-mcpu/-mtune cannot leak
# into SeaBIOS, OpenBIOS, LLVM bootstrap tools, or mold itself.
whp_prepare_host_cpu_tuning
whp_apply_host_cpu_tuning
if [[ "$HOST_OS" == Darwin ]]; then
    # Keep Homebrew's versioned Cellar kegs out of QEMU/Meson dependency state.
    # Apply this after firmware preparation so host pkg-config policy cannot
    # leak into SeaBIOS or OpenBIOS toolchains.
    whp_prepare_homebrew_pkg_config
fi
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
