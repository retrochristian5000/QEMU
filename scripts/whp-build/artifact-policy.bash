# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by builder.bash at its ordered build-stage boundary.

# QEMU's Meson build owns the host optimization baseline. Strip inherited shell
# optimization, sanitizer, coverage, and anti-optimization flags here, after
# firmware/tool bootstraps, so they cannot silently slow the QEMU host binary.
whp_strip_inherited_host_performance_overrides
# Give Meson one optimization level for QEMU host sources. Spell out the
# project default for auto so a reused Meson tree does not retain a prior -O3.
qemu_meson_optimization="$QEMU_HOST_OPTIMIZATION"
if [[ "$qemu_meson_optimization" == auto ]]; then
    qemu_meson_optimization=2
fi
configure_args+=("-Doptimization=$qemu_meson_optimization")
unset qemu_meson_optimization
# The pinned SDL3 fallback is a shared library. A QEMU binary launched from
# BUILD_DIR (including after moving the build tree) must find it without
# a global install. QEMU modules can be one directory below the executable.
# Meson drops its own build rpath on install, so add the private prefix too:
# like the managed GLib, an installed QEMU then works while BUILD_DIR exists.
# Keep these paths QEMU-only; firmware/toolchain links must not inherit them.
if [[ "${WHP_BOOTSTRAP_RUNTIME_PREFIX:-0}" == 1 && -n "${WHP_SDL_PREFIX:-}" &&
      "$WHP_SDL_PREFIX" == "${PREFIX:-}" ]]; then
    configure_args+=("--extra-ldflags=-Wl,-rpath,$WHP_SDL_PREFIX/lib")
elif [[ -n "${WHP_SDL_PREFIX:-}" ]]; then
    case "$HOST_OS" in
        Darwin)
            configure_args+=(
                '--extra-ldflags=-Wl,-rpath,@loader_path/deps/sdl3/lib'
                '--extra-ldflags=-Wl,-rpath,@loader_path/../deps/sdl3/lib'
                "--extra-ldflags=-Wl,-rpath,$WHP_SDL_PREFIX/lib"
            )
            ;;
        Linux|FreeBSD|NetBSD|OpenBSD|DragonFly|SunOS)
            configure_args+=(
                '--extra-ldflags=-Wl,-rpath,$ORIGIN/deps/sdl3/lib'
                '--extra-ldflags=-Wl,-rpath,$ORIGIN/../deps/sdl3/lib'
                "--extra-ldflags=-Wl,-rpath,$WHP_SDL_PREFIX/lib"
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
