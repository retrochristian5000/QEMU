# WHP QEMU-linked host library preparation.
# Defines whp_prepare_qemu_host_libraries(); build.sh controls when it runs.

whp_prepare_zlib_phase()
{
    WHP_ZLIB_ROLE=${1:-}
    case "$WHP_ZLIB_ROLE" in
        bootstrap|artifact) ;;
        *) printf 'error: internal zlib role must be bootstrap or artifact: %s\n' "${WHP_ZLIB_ROLE:-<empty>}" >&2; exit 1 ;;
    esac

    BOOTSTRAP_ZLIB=${BOOTSTRAP_ZLIB:-auto}
    BOOTSTRAP_ZLIB=$(whp_normalize_auto_switch BOOTSTRAP_ZLIB "$BOOTSTRAP_ZLIB") || exit 1
    export BOOTSTRAP_ZLIB

    if [ "$WHP_ZLIB_ROLE" = bootstrap ]; then
        unset WHP_GIT_ZLIB_PREFIX
    fi

    if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
       [ "$BOOTSTRAP_ZLIB" != 0 ]; then
        ZLIB_BOOTSTRAP_MODE=auto
        [ "$BOOTSTRAP_ZLIB" != 1 ] || ZLIB_BOOTSTRAP_MODE=force

        if [ "$WHP_ZLIB_ROLE" = bootstrap ]; then
            WHP_ZLIB_PHASE_PREFIX=$(
                "$PYTHON" "$SOURCE_DIR/scripts/ensure-zlib.py" \
                    --build-dir "$BUILD_DIR" --mode "$ZLIB_BOOTSTRAP_MODE" \
                    --role bootstrap --cc "$CC_FOR_BUILD"
            ) || exit 1
        elif [ "${BOOTSTRAP_NATIVE_LLVM:-0}" != 1 ] &&
             [ -n "${WHP_GIT_ZLIB_PREFIX:-}" ]; then
            WHP_ZLIB_PHASE_PREFIX=$WHP_GIT_ZLIB_PREFIX
        else
            WHP_ZLIB_PHASE_PREFIX=$(
                "$PYTHON" "$SOURCE_DIR/scripts/ensure-zlib.py" \
                    --build-dir "$BUILD_DIR" --mode "$ZLIB_BOOTSTRAP_MODE" \
                    --role artifact
            ) || exit 1
        fi
        unset ZLIB_BOOTSTRAP_MODE

        if [ "$WHP_ZLIB_ROLE" = bootstrap ]; then
            if [ -n "$WHP_ZLIB_PHASE_PREFIX" ]; then
                WHP_GIT_ZLIB_PREFIX=$WHP_ZLIB_PHASE_PREFIX
                export WHP_GIT_ZLIB_PREFIX
            fi
            unset WHP_ZLIB_PHASE_PREFIX WHP_ZLIB_ROLE
            return 0
        fi

        WHP_ZLIB_PREFIX=$WHP_ZLIB_PHASE_PREFIX
        unset WHP_ZLIB_PHASE_PREFIX
        if [ -n "$WHP_ZLIB_PREFIX" ]; then
            WHP_ZLIB_PC_PATH=
            for WHP_ZLIB_PC_DIR in "$WHP_ZLIB_PREFIX/lib/pkgconfig" "$WHP_ZLIB_PREFIX/lib64/pkgconfig" "$WHP_ZLIB_PREFIX/libdata/pkgconfig" "$WHP_ZLIB_PREFIX/share/pkgconfig"; do
                [ ! -d "$WHP_ZLIB_PC_DIR" ] || WHP_ZLIB_PC_PATH="${WHP_ZLIB_PC_PATH:+$WHP_ZLIB_PC_PATH:}$WHP_ZLIB_PC_DIR"
            done
            if [ -n "$WHP_ZLIB_PC_PATH" ]; then
                PKG_CONFIG_PATH="$WHP_ZLIB_PC_PATH${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
                export PKG_CONFIG_PATH
            fi
            CMAKE_PREFIX_PATH="$WHP_ZLIB_PREFIX${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
            ZLIB_ROOT="$WHP_ZLIB_PREFIX"
            export WHP_ZLIB_PREFIX CMAKE_PREFIX_PATH ZLIB_ROOT
            unset WHP_ZLIB_PC_PATH WHP_ZLIB_PC_DIR
        fi
    fi
    unset WHP_ZLIB_ROLE
}

whp_prepare_bootstrap_zlib()
{
    whp_prepare_zlib_phase bootstrap
}

# Only suppress automatic acquisition; Meson still discovers installed backends.
whp_optional_media_bootstrap_needed()
{
    case "$1:$2" in
        *:1) return 0 ;;
        *:0) return 1 ;;
    esac

    case "$1" in
        sdl)
            case "${QEMU_ENABLE_SDL:-auto}:${QEMU_ENABLE_SDL_AUDIO:-auto}" in
                0:0|0:n|n:0|n:n) return 1 ;;
                1:*|y:*|*:1|*:y) return 0 ;;
            esac
            if [ "$WHP_HOST_OS" = macos ]; then
                case "${MACOS_ENABLE_COCOA:-auto}:${MACOS_ENABLE_COREAUDIO:-auto}" in
                    1:1|1:y|y:1|y:y) return 1 ;;
                esac
            fi
            ;;
        jack)
            case "${QEMU_ENABLE_JACK:-auto}" in
                0|n) return 1 ;;
                1|y) return 0 ;;
            esac
            if [ "$WHP_HOST_OS" = macos ]; then
                case "${MACOS_ENABLE_COREAUDIO:-auto}" in
                    1|y) return 1 ;;
                esac
            fi
            ;;
    esac
    return 0
}

whp_prepare_qemu_host_libraries()
{
    # These prefixes are results of this build's managed bootstraps, not
    # caller overrides. A skipped stage must not leave a previous result
    # for macOS hygiene to restore from a different build or shared prefix.
    if [ -n "${WHP_SDL_PREFIX:-}" ] && [ "${SDL3_ROOT:-}" = "$WHP_SDL_PREFIX" ]; then
        unset SDL3_ROOT
    fi
    if [ -n "${WHP_ZLIB_PREFIX:-}" ] && [ "${ZLIB_ROOT:-}" = "$WHP_ZLIB_PREFIX" ]; then
        unset ZLIB_ROOT
    fi
    unset WHP_SDL_PREFIX WHP_JACK_PREFIX WHP_ZLIB_PREFIX

    # Artifact zlib is compiler-selected. Reuse bootstrap zlib only when native
    # LLVM did not promote CC; otherwise keep the two prefixes isolated.
    whp_prepare_zlib_phase artifact

    # GLib's independent host-library stage runs in configure after the final
    # SDK/ABI, compiler and Meson/Ninja selection, before QEMU machine files
    # and DTC. Native macOS SDL3 does not enter its non-Apple Unix PulseAudio
    # detection branch; SDL3/JACK below have no mandatory private GLib edge.
    # A future GLib-consuming source bootstrap must run after that stage,
    # not be added to this early independent-library phase.

    BOOTSTRAP_SDL=${BOOTSTRAP_SDL:-auto}
    case "$BOOTSTRAP_SDL" in
        y) BOOTSTRAP_SDL=1 ;;
        n) BOOTSTRAP_SDL=0 ;;
        auto|0|1) ;;
        *)
            printf 'error: BOOTSTRAP_SDL must be auto, 0, or 1\n' >&2
            exit 1
            ;;
    esac
    export BOOTSTRAP_SDL

    # SDL3 is a normal QEMU host dependency, so keep QEMU's Meson dependency
    # detection authoritative. The WHP bootstrap only provides a pinned private
    # prefix and makes it visible through pkg-config/CMake. auto keeps a usable
    # host SDL3, otherwise it falls back to the pinned SDL fork when the bootstrap
    # prerequisites are available. 1 forces the fork; 0 disables only the bundled
    # fallback and leaves normal host dependency discovery untouched.
    if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
       whp_optional_media_bootstrap_needed sdl "$BOOTSTRAP_SDL"; then
        SDL_BOOTSTRAP_MODE=auto
        if [ "$BOOTSTRAP_SDL" = 1 ]; then
            SDL_BOOTSTRAP_MODE=force
        fi
        # An inherited runtime prefix is not permission to use it.
        SDL_RUNTIME_PREFIX=
        if [ "${WHP_BOOTSTRAP_RUNTIME_PREFIX:-0}" = 1 ]; then
            SDL_RUNTIME_PREFIX=${PREFIX:-}
        fi
        WHP_SDL_PREFIX=$(
            "$PYTHON" "$SOURCE_DIR/scripts/ensure-sdl.py" \
                --build-dir "$BUILD_DIR" --install-prefix="$SDL_RUNTIME_PREFIX" --mode "$SDL_BOOTSTRAP_MODE"
        ) || exit 1
        unset SDL_BOOTSTRAP_MODE SDL_RUNTIME_PREFIX

        if [ -n "$WHP_SDL_PREFIX" ]; then
            WHP_SDL_PC_PATH=
            for WHP_SDL_PC_DIR in \
                "$WHP_SDL_PREFIX/lib/pkgconfig" \
                "$WHP_SDL_PREFIX/lib64/pkgconfig" \
                "$WHP_SDL_PREFIX/libdata/pkgconfig" \
                "$WHP_SDL_PREFIX/share/pkgconfig"; do
                if [ -d "$WHP_SDL_PC_DIR" ]; then
                    WHP_SDL_PC_PATH="${WHP_SDL_PC_PATH:+$WHP_SDL_PC_PATH:}$WHP_SDL_PC_DIR"
                fi
            done
            if [ -n "$WHP_SDL_PC_PATH" ]; then
                PKG_CONFIG_PATH="$WHP_SDL_PC_PATH${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
                export PKG_CONFIG_PATH
            fi
            CMAKE_PREFIX_PATH="$WHP_SDL_PREFIX${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
            SDL3_ROOT="$WHP_SDL_PREFIX"
            export WHP_SDL_PREFIX CMAKE_PREFIX_PATH SDL3_ROOT

            # The pinned SDL3 library is now shared. Keep configure probes,
            # build-tree QEMU, and QEMU tests able to locate it without
            # installing into the host's system directories. The QEMU linker
            # also receives a build-tree-relative runpath in builder.bash.
            if [ -d "$WHP_SDL_PREFIX/lib" ]; then
                case "$WHP_HOST_OS" in
                    macos)
                        DYLD_FALLBACK_LIBRARY_PATH="$WHP_SDL_PREFIX/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
                        export DYLD_FALLBACK_LIBRARY_PATH
                        ;;
                    linux|freebsd|netbsd|openbsd|dragonfly|solaris)
                        LD_LIBRARY_PATH="$WHP_SDL_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
                        export LD_LIBRARY_PATH
                        ;;
                esac
            fi
            if [ "$WHP_HOST_OS" = windows ] &&
               [ -d "$WHP_SDL_PREFIX/bin" ]; then
                PATH="$WHP_SDL_PREFIX/bin:$PATH"
                export PATH
            fi
            unset WHP_SDL_PC_PATH WHP_SDL_PC_DIR
        fi
    fi

    BOOTSTRAP_JACK=${BOOTSTRAP_JACK:-auto}
    case "$BOOTSTRAP_JACK" in
        y) BOOTSTRAP_JACK=1 ;;
        n) BOOTSTRAP_JACK=0 ;;
        auto|0|1) ;;
        *)
            printf 'error: BOOTSTRAP_JACK must be auto, 0, or 1\n' >&2
            exit 1
            ;;
    esac
    export BOOTSTRAP_JACK

    # JACK remains a normal QEMU Meson dependency. The WHP bootstrap only stages
    # the pinned client library and development files into a private prefix, then
    # exposes that prefix through pkg-config. auto keeps a usable host JACK,
    # 1 forces the fork, and 0 disables only the bundled fallback.
    if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
       whp_optional_media_bootstrap_needed jack "$BOOTSTRAP_JACK"; then
        JACK_BOOTSTRAP_MODE=auto
        if [ "$BOOTSTRAP_JACK" = 1 ]; then
            JACK_BOOTSTRAP_MODE=force
        fi
        WHP_JACK_PREFIX=$(
            "$PYTHON" "$SOURCE_DIR/scripts/ensure-jack.py" \
                --build-dir "$BUILD_DIR" --mode "$JACK_BOOTSTRAP_MODE"
        ) || exit 1
        unset JACK_BOOTSTRAP_MODE

        if [ -n "$WHP_JACK_PREFIX" ]; then
            WHP_JACK_PC_PATH=
            for WHP_JACK_PC_DIR in \
                "$WHP_JACK_PREFIX/lib/pkgconfig" \
                "$WHP_JACK_PREFIX/lib64/pkgconfig" \
                "$WHP_JACK_PREFIX/libdata/pkgconfig" \
                "$WHP_JACK_PREFIX/share/pkgconfig"; do
                if [ -d "$WHP_JACK_PC_DIR" ]; then
                    WHP_JACK_PC_PATH="${WHP_JACK_PC_PATH:+$WHP_JACK_PC_PATH:}$WHP_JACK_PC_DIR"
                fi
            done
            if [ -n "$WHP_JACK_PC_PATH" ]; then
                PKG_CONFIG_PATH="$WHP_JACK_PC_PATH${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
                export PKG_CONFIG_PATH
            fi

            # The private JACK bootstrap is intentionally dynamic on POSIX hosts.
            # Keep build-tree QEMU and its tests able to resolve that exact library
            # without installing the dependency globally.
            if [ -d "$WHP_JACK_PREFIX/lib" ]; then
                case "$WHP_HOST_OS" in
                    macos)
                        DYLD_FALLBACK_LIBRARY_PATH="$WHP_JACK_PREFIX/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
                        export DYLD_FALLBACK_LIBRARY_PATH
                        ;;
                    linux|freebsd|netbsd|openbsd|dragonfly|solaris)
                        LD_LIBRARY_PATH="$WHP_JACK_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
                        export LD_LIBRARY_PATH
                        ;;
                esac
            fi
            export WHP_JACK_PREFIX
            unset WHP_JACK_PC_PATH WHP_JACK_PC_DIR
        fi
    fi

}
