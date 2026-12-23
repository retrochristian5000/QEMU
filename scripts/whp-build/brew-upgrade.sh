# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced before the public launcher's first seed lock. No package manager
# operations are allowed in probes, menuconfig, or ordinary builds.

whp_prepare_homebrew_upgrade()
{
    case "${WHP_BREW_UPGRADE:-0}" in
        0|no|false|off) return 0 ;;
        1|yes|true|on) ;;
        *) printf 'error: WHP_BREW_UPGRADE must be 0 or 1\n' >&2; return 2 ;;
    esac
    case "${1:-}" in
        menuconfig|clean|distclean|--clean|--distclean|help|--help|--version|--dry-run|-n) return 0 ;;
    esac
    if [ "${WHP_SHELL_PROBE_ONLY:-0}" = 1 ] ||
       [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" = 1 ] ||
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" = 1 ] ||
       [ "${WHP_BREW_UPGRADE_DONE:-0}" = 1 ]; then
        return 0
    fi
    if [ "$(uname -s 2>/dev/null)" != Darwin ]; then
        printf '%s\n' 'error: WHP_BREW_UPGRADE is a macOS host maintenance setting' >&2
        return 1
    fi
    case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in
        auto|homebrew) ;;
        *)
            printf 'error: WHP_BREW_UPGRADE conflicts with dependency provider %s\n' \
                "$WHP_MACOS_DEPENDENCY_PROVIDER" >&2
            return 1 ;;
    esac
    # Resolve exactly once, preserve the selected provider across the source
    # refresh re-exec, and do not lock any compiler or other formula before
    # Homebrew has finished changing the available native dependencies.
    WHP_HOMEBREW_BREW=$(/bin/sh "$SEEDS_DIR/brew.sh" --print-seed) || return 1
    HOMEBREW_PREFIX=$("$WHP_HOMEBREW_BREW" --prefix) || return 1
    export WHP_HOMEBREW_BREW HOMEBREW_PREFIX
    /bin/sh "$SEEDS_DIR/brew.sh" --upgrade-formulae >&2 || return $?
    WHP_BREW_UPGRADE_DONE=1
    export WHP_BREW_UPGRADE_DONE
}
