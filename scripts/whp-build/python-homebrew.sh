# SPDX-License-Identifier: GPL-2.0-or-later
# Native, read-only discovery before CPython's configure and cache lookup.
whp_python_brew_query()
{
    HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_ANALYTICS=1 "$python_brew" "$@"
}

whp_python_brew_mpdec()
(
    # Canonicalize the installed keg, not just its stable opt symlink.
    keg=$(whp_python_brew_query --prefix --installed mpdecimal 2>/dev/null) || exit 1
    case "$keg" in "$python_brew_prefix"/opt/*|"$python_brew_prefix"/Cellar/*) ;; *) exit 1 ;; esac
    keg=$(CDPATH= cd -P -- "$keg" && pwd -P) || exit 1
    case "$keg" in "$python_brew_prefix"/Cellar/*|"$python_brew_prefix"/opt/*) ;; *) exit 1 ;; esac
    case "$keg" in *[!a-zA-Z0-9_./+-]*) exit 1 ;; esac
    [ -r "$keg/include/mpdecimal.h" ] || exit 1
    if [ -f "$keg/lib/libmpdec.dylib" ]; then
        library=$keg/lib/libmpdec.dylib
    elif [ -f "$keg/lib/libmpdec.a" ]; then
        library=$keg/lib/libmpdec.a
    else
        exit 1
    fi
    # A prefix convention alone cannot establish ABI compatibility.
    probe=$(mktemp -d "${TMPDIR:-/tmp}/whp-python-mpdec.XXXXXXXX") || exit 1
    trap 'rm -rf "$probe"' 0
    trap 'exit 1' 1 2 3 15
    cat > "$probe/probe.c" <<'C'
#include <mpdecimal.h>
#if !defined(MPD_VERSION_HEX) || MPD_VERSION_HEX < 0x02050000
#error unsupported mpdecimal
#endif
int main(void) {
    mpd_t *d = mpd_qnew();
    if (d) mpd_del(d);
    return mpd_version() == 0;
}
C
    set --
    if [ -n "${SDKROOT:-}" ]; then set -- "$@" -isysroot "$SDKROOT"; fi
    if [ "$python_darwin_arch" != native ]; then set -- "$@" -arch "$python_darwin_arch"; fi
    "$bootstrap_cc" "$@" "-I$keg/include" "$probe/probe.c" "$library" -lm -o "$probe/probe" >&2 || exit 1
    printf '%s\n' "$keg" "$library"
)

# GNU Readline is keg-only on macOS; the SDK's -lreadline may be libedit.
# Only resolve a keg for an explicitly selected GNU backend with no overrides.
whp_python_brew_readline()
(
    keg=$(whp_python_brew_query --prefix --installed readline 2>/dev/null) || exit 1
    case "$keg" in "$python_brew_prefix"/opt/*|"$python_brew_prefix"/Cellar/*) ;; *) exit 1 ;; esac
    keg=$(CDPATH= cd -P -- "$keg" && pwd -P) || exit 1
    case "$keg" in "$python_brew_prefix"/Cellar/*|"$python_brew_prefix"/opt/*) ;; *) exit 1 ;; esac
    case "$keg" in *[!a-zA-Z0-9_./+-]*) exit 1 ;; esac
    [ -r "$keg/include/readline/readline.h" ] &&
        [ -r "$keg/include/readline/history.h" ] &&
        [ -f "$keg/lib/libreadline.dylib" ] || exit 1
    printf '%s\n' "$keg"
)

whp_python_homebrew_prepare()
{
    [ "$host_kernel" = Darwin ] || return 0
    case "${WHP_PYTHON_HOMEBREW_MPDEC:-0}" in
        0|n) python_brew_mpdec_enabled=0 ;;
        1|y) python_brew_mpdec_enabled=1 ;;
        *) fail 'WHP_PYTHON_HOMEBREW_MPDEC must be 0 or 1' ;;
    esac
    case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in
        system|macports) return 0 ;;
        auto|homebrew) ;;
        *) fail 'invalid WHP_MACOS_DEPENDENCY_PROVIDER' ;;
    esac
    if ! python_brew=$(HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_ANALYTICS=1 \
        /bin/sh "$SEEDS_DIR/brew.sh" --print-seed 2>/dev/null); then
        if [ "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" = homebrew ] ||
           [ -n "${WHP_BREW_SEED:-}${WHP_HOMEBREW_BREW:-}${HOMEBREW_PREFIX:-}" ]; then
            fail 'explicit Homebrew provider unavailable for bundled Python'
        fi
        return 0
    fi
    python_brew_prefix=$(whp_python_brew_query --prefix) || fail 'cannot query Homebrew prefix'
    case "$host_arch:$python_brew_prefix" in
        arm64:/usr/local|arm64e:/usr/local|x86_64:/opt/homebrew)
            if [ "${MACOS_ALLOW_MIXED_HOMEBREW:-0}" != 1 ]; then
                fail "Homebrew prefix $python_brew_prefix conflicts with native Python architecture $host_arch"
            fi ;;
    esac
    case "$python_brew_prefix" in /*) ;; *) fail 'Homebrew prefix must be absolute' ;; esac
    printf 'WHP Python Homebrew discovery: %s\n' "$python_brew_prefix" >&2

    # Respect explicit metadata scopes, including deliberately empty values.
    # Do not append host paths to an explicitly selected sysroot or libdir.
    if [ "${PKG_CONFIG_PATH_FOR_BUILD+x}${PKG_CONFIG_LIBDIR_FOR_BUILD+x}${PKG_CONFIG_SYSROOT_DIR_FOR_BUILD+x}${PKG_CONFIG_PATH+x}${PKG_CONFIG_LIBDIR+x}${PKG_CONFIG_SYSROOT_DIR+x}" != '' ]; then
        return 0
    fi
    if [ "${python_readline:-default}" = readline ] &&
       [ "${LIBREADLINE_CFLAGS+x}${LIBREADLINE_LIBS+x}" = '' ]; then
        if python_brew_readline=$(whp_python_brew_readline); then
            LIBREADLINE_CFLAGS="-I$python_brew_readline/include"
            LIBREADLINE_LIBS="$python_brew_readline/lib/libreadline.dylib -Wl,-rpath,$python_brew_readline/lib"
            export LIBREADLINE_CFLAGS LIBREADLINE_LIBS
            printf 'WHP Python GNU Readline provider: %s\n' "$python_brew_readline" >&2
        fi
    fi
    if [ -z "${WHP_PKG_CONFIG_SEED:-}${PKG_CONFIG_FOR_BUILD:-}${PKG_CONFIG:-}" ]; then
        for python_brew_pc in "$python_brew_prefix/bin/pkg-config" "$python_brew_prefix/bin/pkgconf"; do
            if [ -x "$python_brew_pc" ] && WHP_PKG_CONFIG_SEED="$python_brew_pc" \
                /bin/sh "$SEEDS_DIR/pkg-config.sh" --check >/dev/null 2>&1; then
                PKG_CONFIG_FOR_BUILD=$python_brew_pc
                export PKG_CONFIG_FOR_BUILD
                break
            fi
        done
    fi
    python_brew_pcpath=
    for python_brew_pcdir in "$python_brew_prefix/lib/pkgconfig" "$python_brew_prefix/share/pkgconfig"; do
        [ -d "$python_brew_pcdir" ] || continue
        python_brew_pcpath=${python_brew_pcpath:+$python_brew_pcpath:}$python_brew_pcdir
    done
    if [ -n "$python_brew_pcpath" ]; then
        PKG_CONFIG_PATH_FOR_BUILD=$python_brew_pcpath
        export PKG_CONFIG_PATH_FOR_BUILD
    fi
    # Opt in to probing/pinning an unlinked mpdecimal keg. Normal CPython
    # pkg-config and linker discovery remains available without this step.
    [ "$python_brew_mpdec_enabled" = 1 ] || return 0
    # The installed mpdecimal keg may not be linked into the shared prefix.
    # Explicit flags always win, including an explicitly empty pair.
    if [ "${LIBMPDEC_CFLAGS+x}${LIBMPDEC_LIBS+x}" = '' ]; then
        if python_brew_mpdec=$(whp_python_brew_mpdec); then
            # The probe emits exactly two lines; split without word splitting.
            python_brew_keg=${python_brew_mpdec%%'
'*}
            python_brew_library=${python_brew_mpdec##*'
'}
            LIBMPDEC_CFLAGS="-I$python_brew_keg/include"
            LIBMPDEC_LIBS="$python_brew_library -lm"
            export LIBMPDEC_CFLAGS LIBMPDEC_LIBS
            printf 'WHP Python mpdecimal provider: %s\n' "$python_brew_keg" >&2
        fi
    fi
}
