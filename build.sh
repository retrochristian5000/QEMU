#!/bin/sh

set -eu

# The public launcher may be invoked from PATH or through a symlink
# outside this checkout. Resolve the SCRIPT, not just its containing directory,
# before deriving the absolute repository root used for seed/script lookups.
# Do not require GNU realpath or Python before bootstrap seeds exist.
whp_entry=$0
case "$whp_entry" in
    */*) ;;
    *)
        if [ -f "$whp_entry" ]; then
            # Explicit interpreter calls can supply a bare local script filename.
            whp_entry=./$whp_entry
        else
            whp_entry=$(command -v "$whp_entry") || {
                printf 'error: cannot locate QEMU build entry: %s\n' "$0" >&2
                exit 1
            }
        fi
        ;;
esac
whp_entry_depth=0
while [ -L "$whp_entry" ]; do
    whp_entry_depth=$((whp_entry_depth + 1))
    [ "$whp_entry_depth" -le 16 ] || {
        printf 'error: QEMU build entry symlink loop: %s\n' "$0" >&2
        exit 1
    }
    whp_link=$(readlink "$whp_entry") || {
        printf 'error: cannot read QEMU build entry symlink: %s\n' "$whp_entry" >&2
        exit 1
    }
    case "$whp_link" in
        /*) whp_entry=$whp_link ;;
        *) whp_entry=${whp_entry%/*}/$whp_link ;;
    esac
done
case "$whp_entry" in
    */*) whp_entry_dir=${whp_entry%/*}; [ -n "$whp_entry_dir" ] || whp_entry_dir=/ ;;
    *) whp_entry_dir=. ;;
esac
SOURCE_DIR=$(CDPATH= cd -P -- "$whp_entry_dir" && pwd -P) || exit 1
[ -f "$SOURCE_DIR/scripts/whp-build/shell-functions.sh" ] || {
    printf 'error: QEMU build entry does not resolve to a checkout: %s\n' "$SOURCE_DIR" >&2
    exit 1
}
# Re-enter the same public launcher after source refresh or PGO generation.
# In Zsh sh emulation, the sourced policy keeps build.zsh as the script name.
WHP_PUBLIC_BUILD_LAUNCHER="$SOURCE_DIR/build.sh"
if [ "${whp_entry##*/}" = build.zsh ] && [ -n "${ZSH_VERSION:-}" ]; then
    WHP_PUBLIC_BUILD_LAUNCHER="$SOURCE_DIR/build.zsh"
fi
unset whp_entry whp_entry_dir whp_entry_depth whp_link

# Seeds belong to this source checkout, not the caller's current directory
# or the build/output prefix. Reject an incomplete checkout before probing.
. "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
# Stabilize executable search before any seed selection.
PATH=$(whp_normalize_tool_path "${PATH-/usr/bin:/bin}") || exit 1
export PATH
hash -r
whp_select_seed_directory "$SOURCE_DIR" || exit 1
if [ ! -d "$SEEDS_DIR" ]; then
    printf 'error: QEMU seed directory is missing: %s\n' "$SEEDS_DIR" >&2
    exit 1
fi
printf 'QEMU seed directory: %s\n' "$SEEDS_DIR" >&2
printf 'QEMU repository seed directory: %s\n' "$WHP_SEED_DIR" >&2
if [ "${WHP_BREW_UPGRADE:-0}" != 0 ]; then
    . "$SOURCE_DIR/scripts/whp-build/brew-upgrade.sh"
    whp_prepare_homebrew_upgrade "$@" || exit 1
fi
. "$SOURCE_DIR/scripts/whp-build/compiler-seed-session.sh"
# A new launcher (including source-refresh re-exec) always admits anew.
whp_cc_session_clear
WHP_ACTIVE_TOOL_DIRS=
# Never inherit a previous build's shell admission.
WHP_BUILD_BASH_ADMITTED=0
export WHP_BUILD_BASH_ADMITTED
# Derived handoff from this launcher, never an inherited installation claim.
WHP_LIBTOOL_PREFIX=
WHP_AUTOMAKE_PREFIX=
WHP_AUTOCONF_PREFIX=
export WHP_ACTIVE_TOOL_DIRS WHP_LIBTOOL_PREFIX WHP_AUTOMAKE_PREFIX WHP_AUTOCONF_PREFIX

# Establish one POSIX AWK seed before source refresh, shell menuconfig, Python,
# and later compiler/firmware bootstraps. Keep literal awk calls and $AWK on
# the same validated interpreter; do not introduce an AWK self-bootstrap cycle.
if [ -z "${WHP_AWK_SEED:-}" ] && [ -n "${AWK:-}" ]; then
    WHP_AWK_SEED=$AWK
fi
WHP_AWK_SEED=$("$SEEDS_DIR/awk.sh" --print-seed) || exit 1
# Preserve the root dependency even after a managed Gawk is promoted.
WHP_AWK_BOOTSTRAP_SEED=$WHP_AWK_SEED
AWK=$WHP_AWK_SEED
WHP_AWK_BIN_DIR="$SOURCE_DIR/scripts/whp-build/seed-bin"
if [ ! -x "$WHP_AWK_BIN_DIR/awk" ]; then
    printf 'error: QEMU literal awk bridge is unavailable: %s\n' "$WHP_AWK_BIN_DIR/awk" >&2
    exit 1
fi
WHP_AWK_LOCKED=1
whp_publish_tool_path "$WHP_AWK_BIN_DIR" managed || exit 1
export WHP_AWK_BOOTSTRAP_SEED WHP_AWK_SEED WHP_AWK_LOCKED AWK PATH
printf 'QEMU seed awk: %s\n' "$WHP_AWK_SEED" >&2
unset WHP_AWK_BIN_DIR

# Pin one POSIX copy implementation before source refresh, tool generation,
# and LLVM bootstraps. Literal cp calls inherit the same selected executable.
WHP_CP_SEED=$("$SEEDS_DIR/cp.sh" --print-seed) || exit 1
WHP_CP_BRIDGE="$SOURCE_DIR/scripts/whp-build/seed-bin/cp"
if [ ! -x "$WHP_CP_BRIDGE" ]; then
    printf 'error: QEMU literal cp bridge is unavailable: %s\n' "$WHP_CP_BRIDGE" >&2
    exit 1
fi
WHP_CP_LOCKED=1
export WHP_CP_SEED WHP_CP_LOCKED
printf 'QEMU seed cp: %s\n' "$WHP_CP_SEED" >&2
unset WHP_CP_BRIDGE

# Validate a native host install before source refresh and third-party
# bootstraps. Literal install calls use the existing seed-bin PATH bridge.
# This does not overwrite Autotools' per-project INSTALL variables or run
# a make install target during bootstrap.
WHP_INSTALL_SEED=$("$SEEDS_DIR/install.sh" --print-seed) || exit 1
WHP_INSTALL_BRIDGE="$SOURCE_DIR/scripts/whp-build/seed-bin/install"
if [ ! -x "$WHP_INSTALL_BRIDGE" ]; then
    printf 'error: QEMU literal install bridge is unavailable: %s\n' "$WHP_INSTALL_BRIDGE" >&2
    exit 1
fi
WHP_INSTALL_LOCKED=1
export WHP_INSTALL_SEED WHP_INSTALL_LOCKED
printf 'QEMU seed install: %s\n' "$WHP_INSTALL_SEED" >&2
unset WHP_INSTALL_BRIDGE

# Lock one native ln before toolchain steps create symbolic and hard links.
# Literal ln commands use the existing seed-bin PATH; do not set LN_S,
# which Autoconf/Libtool may define as a full command or a copy fallback.
WHP_LN_SEED=$("$SEEDS_DIR/ln.sh" --print-seed) || exit 1
WHP_LN_BRIDGE="$SOURCE_DIR/scripts/whp-build/seed-bin/ln"
if [ ! -x "$WHP_LN_BRIDGE" ]; then
    printf 'error: QEMU literal ln bridge is unavailable: %s\n' "$WHP_LN_BRIDGE" >&2
    exit 1
fi
WHP_LN_LOCKED=1
export WHP_LN_SEED WHP_LN_LOCKED
printf 'QEMU seed ln: %s\n' "$WHP_LN_SEED" >&2
unset WHP_LN_BRIDGE

# Admit one chmod before tool generation and permission-sensitive installs.
WHP_CHMOD_SEED=$("$SEEDS_DIR/chmod.sh" --print-seed) || exit 1
WHP_CHMOD_BRIDGE="$SOURCE_DIR/scripts/whp-build/seed-bin/chmod"
if [ ! -x "$WHP_CHMOD_BRIDGE" ]; then
    printf 'error: QEMU literal chmod bridge is unavailable: %s\n' "$WHP_CHMOD_BRIDGE" >&2
    exit 1
fi
WHP_CHMOD_LOCKED=1
export WHP_CHMOD_SEED WHP_CHMOD_LOCKED
printf 'QEMU seed chmod: %s\n' "$WHP_CHMOD_SEED" >&2
unset WHP_CHMOD_BRIDGE

# Pin native uname independently of PATH before capturing the public host
# snapshot. Literal uname calls below and in later seed/LLVM stages resolve
# through the same locked seed-bin bridge, not a cross-target tool wrapper.
WHP_UNAME_SEED=$("$SEEDS_DIR/uname.sh" --print-seed) || exit 1
WHP_UNAME_BRIDGE="$SOURCE_DIR/scripts/whp-build/seed-bin/uname"
if [ ! -x "$WHP_UNAME_BRIDGE" ]; then
    printf 'error: QEMU literal uname bridge is unavailable: %s\n' "$WHP_UNAME_BRIDGE" >&2
    exit 1
fi
WHP_UNAME_LOCKED=1
export WHP_UNAME_SEED WHP_UNAME_LOCKED
printf 'QEMU seed uname: %s\n' "$WHP_UNAME_SEED" >&2
unset WHP_UNAME_BRIDGE

# Public host snapshot: capture once before Python, seed compilers and linkers.
# Ignore inherited WHP_HOST_*: these values describe the current build machine.
WHP_HOST_KERNEL=$(uname -s 2>/dev/null || printf unknown)
WHP_HOST_ARCH=$(uname -m 2>/dev/null || printf unknown)
case "$WHP_HOST_KERNEL" in
    Darwin)
        WHP_HOST_OS=macos
        WHP_HOST_NAME=macOS
        ;;
    Linux)
        WHP_HOST_OS=linux
        WHP_HOST_NAME=Linux
        ;;
    CYGWIN*|MINGW*|MSYS*)
        WHP_HOST_OS=windows
        WHP_HOST_NAME=Windows
        ;;
    FreeBSD)
        WHP_HOST_OS=freebsd
        WHP_HOST_NAME=FreeBSD
        ;;
    NetBSD)
        WHP_HOST_OS=netbsd
        WHP_HOST_NAME=NetBSD
        ;;
    OpenBSD)
        WHP_HOST_OS=openbsd
        WHP_HOST_NAME=OpenBSD
        ;;
    DragonFly)
        WHP_HOST_OS=dragonfly
        WHP_HOST_NAME=DragonFlyBSD
        ;;
    SunOS)
        WHP_HOST_OS=solaris
        WHP_HOST_NAME=Solaris
        ;;
    Haiku)
        WHP_HOST_OS=haiku
        WHP_HOST_NAME=Haiku
        ;;
    *)
        WHP_HOST_OS=other
        WHP_HOST_NAME="$WHP_HOST_KERNEL"
        ;;
esac
export WHP_HOST_OS WHP_HOST_KERNEL WHP_HOST_ARCH


# Normal local builds refresh the tracked QEMU branch before any tool or
# configuration discovery.  Probe/menu invocations stay side-effect free unless
# the caller explicitly sets WHP_SOURCE_UPDATE=1.
WHP_SOURCE_UPDATE=$(whp_require_auto_switch WHP_SOURCE_UPDATE "${WHP_SOURCE_UPDATE:-auto}") || exit 1

# The parent updater runs before Python and managed host tools. When a refresh
# is requested, bind and report the real seed Git before the updater starts.
# Other builds select it before the first actual Git consumer (bundled
# Python or host tools), leaving installed-Python menuconfig independent.
WHP_GIT_SEED_SELECTED=0
whp_select_seed_git()
{
    # A caller-supplied Git is a root candidate, not an unvalidated second
    # executable. An explicitly selected WHP_GIT_SEED retains priority.
    if [ -z "${WHP_GIT_SEED:-}" ] && [ -n "${GIT:-}" ]; then
        WHP_GIT_SEED=$GIT
        export WHP_GIT_SEED
    fi
    WHP_GIT_SEED=$("$SEEDS_DIR/git.sh" --print-seed) || return 1
    [ -n "$WHP_GIT_SEED" ] || {
        printf '%s\n' 'error: QEMU git.sh returned an empty Git seed' >&2
        return 1
    }
    WHP_GIT_SEED_SELECTED=1
    GIT="$WHP_GIT_SEED"
    # A helper path from a different installation can survive in a shell
    # environment even though the executable itself has been validated.
    unset GIT_EXEC_PATH
    export WHP_GIT_SEED GIT
    printf 'QEMU seed git: %s\n' "$WHP_GIT_SEED" >&2
}

WHP_SOURCE_UPDATE_SKIP=0
if [ "$WHP_SOURCE_UPDATE" = auto ]; then
    case "${1:-}" in
        menuconfig) WHP_SOURCE_UPDATE_SKIP=1 ;;
    esac
    if [ "${WHP_SHELL_PROBE_ONLY:-0}" = 1 ] ||
       [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" = 1 ] ||
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" = 1 ]; then
        WHP_SOURCE_UPDATE_SKIP=1
    fi
fi

if [ "${WHP_SOURCE_UPDATE_DONE:-0}" != 1 ] &&
   [ "$WHP_SOURCE_UPDATE" != 0 ] &&
   [ "$WHP_SOURCE_UPDATE_SKIP" != 1 ]; then
    whp_select_seed_git || exit 1
    WHP_SOURCE_REVISION_BEFORE=$(
        "$WHP_GIT_SEED" -C "$SOURCE_DIR" rev-parse HEAD 2>/dev/null || true
    )
    if ! WHP_SOURCE_UPDATE="$WHP_SOURCE_UPDATE" \
        /bin/sh "$SOURCE_DIR/scripts/whp-build/update-source.sh"; then
        printf '%s\n' 'error: QEMU parent source update failed' >&2
        exit 1
    fi
    WHP_SOURCE_REVISION_AFTER=$(
        "$WHP_GIT_SEED" -C "$SOURCE_DIR" rev-parse HEAD 2>/dev/null || true
    )

    WHP_SOURCE_UPDATE_DONE=1
    export WHP_SOURCE_UPDATE_DONE

    if [ -n "$WHP_SOURCE_REVISION_BEFORE" ] &&
       [ -n "$WHP_SOURCE_REVISION_AFTER" ] &&
       [ "$WHP_SOURCE_REVISION_BEFORE" != "$WHP_SOURCE_REVISION_AFTER" ]; then
        printf 'WHP source update: re-entering updated %s (%s -> %s)\n' \
            "${WHP_PUBLIC_BUILD_LAUNCHER##*/}" "$WHP_SOURCE_REVISION_BEFORE" "$WHP_SOURCE_REVISION_AFTER" >&2
        exec "$WHP_PUBLIC_BUILD_LAUNCHER" "$@"
    fi
    unset WHP_SOURCE_REVISION_BEFORE WHP_SOURCE_REVISION_AFTER
fi
unset WHP_SOURCE_UPDATE_SKIP
export WHP_SOURCE_UPDATE

WHP_CONFIG_TOOL="$SOURCE_DIR/scripts/whp-config/config.py"
WHP_MENUCONFIG_TOOL="$SOURCE_DIR/scripts/whp-config/menuconfig.py"
WHP_MENUCONFIG_SHELL="$SOURCE_DIR/scripts/whp-config/menuconfig.sh"
WHP_PORTABLE_BUILD_TOOL="$SOURCE_DIR/scripts/whp-build/portable-build-entry.py"
WHP_USER_CONFIG="$SOURCE_DIR/.whpconfig"

whp_config_bootstrap_python()
{
    [ -f "$WHP_USER_CONFIG" ] || return 1
    whp_bootstrap_python_value=
    while IFS= read -r whp_config_line || [ -n "$whp_config_line" ]; do
        case "$whp_config_line" in
            BOOTSTRAP_PYTHON=*)
                whp_bootstrap_python_value=${whp_config_line#BOOTSTRAP_PYTHON=}
                ;;
        esac
    done < "$WHP_USER_CONFIG"
    [ -n "$whp_bootstrap_python_value" ] || return 1
    printf '%s\n' "$whp_bootstrap_python_value"
}

if [ -z "${BOOTSTRAP_PYTHON:-}" ]; then
    BOOTSTRAP_PYTHON=$(whp_config_bootstrap_python 2>/dev/null || printf 'auto\n')
fi
BOOTSTRAP_PYTHON=$(whp_normalize_auto_switch BOOTSTRAP_PYTHON "$BOOTSTRAP_PYTHON") || exit 1
export BOOTSTRAP_PYTHON
unset whp_bootstrap_python_value whp_config_line

if [ -n "${WHP_BUILD_BASH:-}" ]; then
    WHP_BUILD_BASH_EXPLICIT=1
else
    WHP_BUILD_BASH_EXPLICIT=0
    WHP_BUILD_BASH=
fi

WHP_BUILD_SHELL=${WHP_BUILD_SHELL:-auto}
case "$WHP_BUILD_SHELL" in
    auto|bash|zsh) ;;
    portable)
        WHP_FORCE_PORTABLE_CORE=1
        ;;
    *)
        printf 'error: WHP_BUILD_SHELL must be auto, bash, zsh, or portable: %s\n' \
            "$WHP_BUILD_SHELL" >&2
        exit 1
        ;;
esac

whp_python_usable()
{
    [ -n "${1:-}" ] || return 1
    "$1" -c 'import sys; raise SystemExit(sys.version_info < (3, 9))' \
        >/dev/null 2>&1
}

PYTHON_EXPLICIT=0
HOST_PYTHON=
if [ -n "${PYTHON:-}" ]; then
    PYTHON_EXPLICIT=1
    HOST_PYTHON=$(/bin/sh "$SEEDS_DIR/python.sh" --print-seed) || exit 1
elif [ -n "${WHP_PYTHON_SEED:-}" ]; then
    HOST_PYTHON=$(/bin/sh "$SEEDS_DIR/python.sh" --print-seed) || exit 1
else
    # An absent host interpreter is normal: the pinned CPython fallback
    # remains available after the POSIX menuconfig and seed tool selection.
    HOST_PYTHON=$(/bin/sh "$SEEDS_DIR/python.sh" --print-seed 2>/dev/null || true)
fi
if [ -n "$HOST_PYTHON" ]; then
    # Keep this independent root when BOOTSTRAP_PYTHON=1 later promotes
    # the managed runtime. Never make the root depend on that runtime.
    WHP_PYTHON_BOOTSTRAP_SEED=$HOST_PYTHON
    export WHP_PYTHON_BOOTSTRAP_SEED
    printf 'QEMU seed python: %s\n' "$HOST_PYTHON" >&2
fi
# menuconfig must remain reachable before Python itself exists. Prefer the
# richer curses UI when a usable host interpreter is already present, but do
# not bootstrap Python merely to enter configuration: the POSIX-shell fallback
# reads and writes the same .whpconfig format.
if [ "${1:-}" = menuconfig ]; then
    shift
    if [ -n "$HOST_PYTHON" ]; then
        exec "$HOST_PYTHON" "$WHP_MENUCONFIG_TOOL" "$WHP_USER_CONFIG" "$@"
    fi
    exec /bin/sh "$WHP_MENUCONFIG_SHELL" "$WHP_USER_CONFIG" "$@"
fi
# Establish one validated grep implementation before Python, sed and the
# maintainer-source Autotools bootstraps. Do not bootstrap GNU grep here:
# grep is itself needed by those source bootstraps.
if [ -z "${WHP_GREP_SEED:-}" ] && [ -n "${GREP:-}" ]; then
    WHP_GREP_SEED=$GREP
fi
WHP_GREP_SEED=$("$SEEDS_DIR/grep.sh" --print-seed) || exit 1
GREP=$WHP_GREP_SEED
WHP_GREP_BIN_DIR="$SOURCE_DIR/scripts/whp-build/seed-bin"
if [ ! -x "$WHP_GREP_BIN_DIR/grep" ]; then
    printf 'error: QEMU literal grep bridge is unavailable: %s\n' "$WHP_GREP_BIN_DIR/grep" >&2
    exit 1
fi
WHP_GREP_LOCKED=1
# The AWK stage already published this shared bridge directory.
# Do not prepend it again when admitting another bridge.
export WHP_GREP_SEED WHP_GREP_LOCKED GREP
printf 'QEMU seed grep: %s\n' "$WHP_GREP_SEED" >&2
unset WHP_GREP_BIN_DIR

# Establish one validated seed sed before any bootstrap that needs sed.
# Managed GNU sed cannot occupy this slot because its maintainer-source
# bootstrap requires Automake, while the Python/Automake bootstraps already
# need a basic sed. Keep only the seed identity here; host-tools.sh later
# promotes the pinned GNU sed and exports it through SED/PATH.
if [ -z "${WHP_SED_SEED:-}" ] && [ -n "${SED:-}" ]; then
    WHP_SED_SEED=$SED
fi
WHP_SED_SEED=$("$SEEDS_DIR/sed.sh" --print-seed) || exit 1
# Freeze an explicit active sed before a nested bootstrap changes cwd.
if [ -n "${SED:-}" ]; then
    SED=$(WHP_SED_SEED="$SED" /bin/sh "$SEEDS_DIR/sed.sh" --print-seed) || exit 1
    export SED
fi
export WHP_SED_SEED
printf 'QEMU seed sed: %s\n' "$WHP_SED_SEED" >&2

# Resolve the seed GNU Make once before any bootstrap which consumes it.
# The pinned WHP Make fork is not promoted here yet because its maintainer
# source path still has a Make -> Make bootstrap cycle. MAKE_CMD and MAKE are
# exported together so Python, Automake, Bash, Libtool, libisofs, firmware, and
# the later QEMU stage cannot silently rediscover different Make executables.
. "$SOURCE_DIR/scripts/whp-build/gnu-make.sh"
WHP_MAKE_REQUESTED=${MAKE_CMD:-${MAKE:-}}
if [ -n "${WHP_MAKE_SEED:-}" ] || [ -n "$WHP_MAKE_REQUESTED" ]; then
    # Explicit choices must fail closed. The seed adapter shares this
    # resolver and keeps Make promotion after the bootstrap source stages.
    MAKE_CMD=$(/bin/sh "$SEEDS_DIR/make.sh" --print-seed) || exit 1
else
    # Preserve the existing no-Make bootstrap lane where it is supported.
    MAKE_CMD=$(/bin/sh "$SEEDS_DIR/make.sh" --print-seed 2>/dev/null || true)
fi
if [ -n "$MAKE_CMD" ]; then
    WHP_MAKE_SEED=$MAKE_CMD
    MAKE=$MAKE_CMD
    export WHP_MAKE_SEED MAKE_CMD MAKE
    printf 'QEMU seed make: %s\n' "$MAKE_CMD" >&2
fi
unset WHP_MAKE_REQUESTED

# Use the same SDK for seed checks and the native tools they bootstrap.
if [ "$WHP_HOST_OS" = macos ]; then
    # Capture the running OS before selecting Xcode or an SDK.
    WHP_SW_VERS_SEED=$(/bin/sh "$SEEDS_DIR/sw_vers.sh" --print-seed) || exit 1
    export WHP_SW_VERS_SEED
    WHP_MACOS_HOST_PRODUCT_VERSION=$(SYSTEM_VERSION_COMPAT=0 "$WHP_SW_VERS_SEED" -productVersion) || exit 1
    WHP_MACOS_HOST_BUILD_VERSION=$(SYSTEM_VERSION_COMPAT=0 "$WHP_SW_VERS_SEED" -buildVersion) || exit 1
    export WHP_MACOS_HOST_PRODUCT_VERSION WHP_MACOS_HOST_BUILD_VERSION
    printf 'QEMU seed sw_vers: %s (%s, build %s)\n' "$WHP_SW_VERS_SEED" "$WHP_MACOS_HOST_PRODUCT_VERSION" "$WHP_MACOS_HOST_BUILD_VERSION" >&2
    # Validate the Apple tool dispatcher before compiler or SDK discovery.
    # This is a macOS root dependency, never a non-Darwin prerequisite.
    WHP_XCRUN_SEED=$(/bin/sh "$SEEDS_DIR/xcrun.sh" --print-seed) || exit 1
    export WHP_XCRUN_SEED
    printf 'QEMU seed xcrun: %s\n' "$WHP_XCRUN_SEED" >&2
    . "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    whp_apple_pin_sdk || exit 1
    whp_apple_require_current_sdk "$SDKROOT" || exit 1
    whp_deployment=$(whp_apple_resolve_deployment "$WHP_MACOS_HOST_PRODUCT_VERSION") || exit 1
    MACOSX_DEPLOYMENT_TARGET=${whp_deployment%|*}
    WHP_PINNED_MACOS_DEPLOYMENT_TARGET=$MACOSX_DEPLOYMENT_TARGET
    WHP_MACOS_DEPLOYMENT_SOURCE=${whp_deployment##*|}
    export MACOSX_DEPLOYMENT_TARGET WHP_PINNED_MACOS_DEPLOYMENT_TARGET WHP_MACOS_DEPLOYMENT_SOURCE
    printf 'QEMU macOS deployment target: %s (%s)\n' "$MACOSX_DEPLOYMENT_TARGET" "$WHP_MACOS_DEPLOYMENT_SOURCE" >&2
    unset whp_deployment
fi

# Select a native build-machine C compiler before any compiled fallback can
# run. Target CC is intentionally excluded from this root dependency.
case "$WHP_HOST_OS" in
    windows)
        # Python's PCbuild path owns Visual Studio discovery on Windows.
        ;;
    *)
        if [ -z "${WHP_CC_SEED:-}" ] && [ -n "${CC_FOR_BUILD:-}" ]; then
            WHP_CC_SEED=$CC_FOR_BUILD
            export WHP_CC_SEED
        fi
        CC_FOR_BUILD=$("$SEEDS_DIR/cc.sh" --print-cc) || exit 1
        export CC_FOR_BUILD
        whp_cc_session_begin
        printf 'QEMU seed cc: %s\n' "$CC_FOR_BUILD" >&2
        ;;
esac

# Admit native archive tools before Python and the host-tool stages can
# change PATH. Keep cross-target AR/RANLIB separate and skip dry probes.
if [ "$WHP_HOST_OS" != windows ] &&
   [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" != 1 ]; then
    . "$SOURCE_DIR/scripts/whp-build/archive-seed-session.sh"
    whp_archive_session_begin || exit 1
fi

# Lock the native C preprocessor before Python and managed LLVM can replace
# toolchain selections. CPP_FOR_BUILD is a callable bridge; CPP (the target
# preprocessor, including firmware cross-CPP) remains untouched.
case "$WHP_HOST_OS" in
    windows) ;;
    *)
        case "${WHP_CPP_PREFER_HOMEBREW:-0}" in
            0|1) ;;
            *)
                printf 'error: WHP_CPP_PREFER_HOMEBREW must be 0 or 1: %s\n' \
                    "$WHP_CPP_PREFER_HOMEBREW" >&2
                exit 1 ;;
        esac
        # CPP_FOR_BUILD is a callable preprocessor, not a compiler command
        # string. If a caller selects a driver, validate the native executable
        # through cpp.sh, then publish the bridge that supplies -E. A bare
        # "clang" in CPP_FOR_BUILD must never compile instead of preprocess.
        WHP_CPP_ADAPTER="$SEEDS_DIR/cpp.sh"
        if [ -n "${CPP_FOR_BUILD:-}" ] &&
           [ "$CPP_FOR_BUILD" != "$WHP_CPP_ADAPTER" ]; then
            if [ -n "${WHP_CPP_SEED:-}" ]; then
                printf '%s\n' \
                    'error: choose WHP_CPP_SEED or CPP_FOR_BUILD, not both.' >&2
                exit 1
            fi
            case "$CPP_FOR_BUILD" in
                *[[:space:]]*)
                    printf 'error: CPP_FOR_BUILD must name one compiler driver (no -E): %s\n' \
                        "$CPP_FOR_BUILD" >&2
                    exit 1 ;;
            esac
            WHP_CPP_SEED=$CPP_FOR_BUILD
        fi
        # An explicit Homebrew CPP preference must reach cpp.sh discovery;
        # otherwise the default CC_FOR_BUILD lock would mask it.
        if [ -z "${WHP_CPP_SEED:-}" ] &&
           [ "${WHP_CPP_PREFER_HOMEBREW:-0}" != 1 ]; then
            WHP_CPP_SEED=$CC_FOR_BUILD
        fi
        WHP_CPP_SEED=$("$WHP_CPP_ADAPTER" --print-seed) || exit 1
        WHP_CPP_LOCKED=1
        CPP_FOR_BUILD=$WHP_CPP_ADAPTER
        unset WHP_CPP_ADAPTER
        export WHP_CPP_SEED WHP_CPP_LOCKED CPP_FOR_BUILD
        printf 'QEMU seed cpp: %s (-E, host only)\n' "$WHP_CPP_SEED" >&2
        ;;
esac

# Resolve a native relocatable linker once, without changing the QEMU/firmware
# artifact LD policy. Darwin ASan/arm64e and LLD selection still happen later.
case "$WHP_HOST_OS" in
    windows) ;;
    *)
        LD_FOR_BUILD=$("$SEEDS_DIR/ld.sh" --print-ld) || exit 1
        export LD_FOR_BUILD
        printf 'QEMU seed ld: %s\n' "$LD_FOR_BUILD" >&2
        ;;
esac

# Read only known Python bootstrap settings before Python can load the
# full menu configuration. The file is data, never sourced as shell code.
whp_config_python_setting()
{
    [ -f "$WHP_USER_CONFIG" ] || return 1
    python_config_value=
    while IFS= read -r python_config_line || [ -n "$python_config_line" ]; do
        case "$python_config_line" in
            *=*)
                python_config_key=${python_config_line%%=*}
                python_config_key=${python_config_key#"${python_config_key%%[![:space:]]*}"}
                python_config_key=${python_config_key%"${python_config_key##*[![:space:]]}"}
                if [ "$python_config_key" = "$1" ]; then
                    python_config_value=${python_config_line#*=}
                    python_config_value=${python_config_value#"${python_config_value%%[![:space:]]*}"}
                    python_config_value=${python_config_value%"${python_config_value##*[![:space:]]}"}
                fi
                ;;
        esac
    done < "$WHP_USER_CONFIG"
    [ -n "$python_config_value" ] || return 1
    printf '%s\n' "$python_config_value"
}

WHP_PYTHON_JOBS="${WHP_PYTHON_JOBS-$(whp_config_python_setting WHP_PYTHON_JOBS || printf 'auto\n')}"
export WHP_PYTHON_JOBS
WHP_PYTHON_COMPILEALL_JOBS="${WHP_PYTHON_COMPILEALL_JOBS-$(whp_config_python_setting WHP_PYTHON_COMPILEALL_JOBS || printf 'auto\n')}"
export WHP_PYTHON_COMPILEALL_JOBS
WHP_PYTHON_TEST_MODULES="${WHP_PYTHON_TEST_MODULES-$(whp_config_python_setting WHP_PYTHON_TEST_MODULES || printf 'auto\n')}"
export WHP_PYTHON_TEST_MODULES
WHP_PYTHON_ALLOCATOR="${WHP_PYTHON_ALLOCATOR-$(whp_config_python_setting WHP_PYTHON_ALLOCATOR || printf 'default\n')}"
export WHP_PYTHON_ALLOCATOR
WHP_PYTHON_DARWIN_ARCH="${WHP_PYTHON_DARWIN_ARCH-$(whp_config_python_setting WHP_PYTHON_DARWIN_ARCH || printf 'native\n')}"
export WHP_PYTHON_DARWIN_ARCH
WHP_PYTHON_READLINE="${WHP_PYTHON_READLINE-$(whp_config_python_setting WHP_PYTHON_READLINE || printf 'auto\n')}"
export WHP_PYTHON_READLINE
WHP_PYTHON_DBM="${WHP_PYTHON_DBM-$(whp_config_python_setting WHP_PYTHON_DBM || printf 'auto\n')}"
export WHP_PYTHON_DBM
WHP_PYTHON_SQLITE3="${WHP_PYTHON_SQLITE3-$(whp_config_python_setting WHP_PYTHON_SQLITE3 || printf 'auto\n')}"
export WHP_PYTHON_SQLITE3
WHP_PYTHON_ZSTD="${WHP_PYTHON_ZSTD-$(whp_config_python_setting WHP_PYTHON_ZSTD || printf 'lean\n')}"
export WHP_PYTHON_ZSTD
WHP_PYTHON_CURSES="${WHP_PYTHON_CURSES-$(whp_config_python_setting WHP_PYTHON_CURSES || printf 'lean\n')}"
export WHP_PYTHON_CURSES
WHP_PYTHON_TCLTK="${WHP_PYTHON_TCLTK-$(whp_config_python_setting WHP_PYTHON_TCLTK || printf 'lean\n')}"
export WHP_PYTHON_TCLTK
WHP_PYTHON_HOMEBREW_MPDEC="${WHP_PYTHON_HOMEBREW_MPDEC-$(whp_config_python_setting WHP_PYTHON_HOMEBREW_MPDEC || printf 'n\n')}"
export WHP_PYTHON_HOMEBREW_MPDEC

# If a usable independent Python already exists, admit the optional Binutils
# producer before a requested bundled CPython build. Otherwise CPython must
# use the root archive pair: the authenticated archive verifier needs Python,
# and requiring the managed pair here would create a dependency cycle.
BOOTSTRAP_NATIVE_BINUTILS=$(whp_require_binary_switch BOOTSTRAP_NATIVE_BINUTILS "${BOOTSTRAP_NATIVE_BINUTILS:-0}") || exit 1
export BOOTSTRAP_NATIVE_BINUTILS
if [ "$BOOTSTRAP_NATIVE_BINUTILS" = 1 ]; then
    . "$SOURCE_DIR/scripts/whp-build/native-binutils-handoff.sh"
    whp_early_llvm=${BOOTSTRAP_NATIVE_LLVM-$(whp_config_python_setting BOOTSTRAP_NATIVE_LLVM || printf 'n\n')}
    case "$whp_early_llvm" in y) whp_early_llvm=1 ;; n) whp_early_llvm=0 ;; esac
    if [ "$WHP_HOST_OS" != macos ] || [ "$whp_early_llvm" != 1 ]; then
        printf '%s\n' 'error: native Binutils archive bootstrap requires macOS and native LLVM' >&2
        exit 1
    fi
    unset whp_early_llvm
    if [ -n "$HOST_PYTHON" ] && [ "$BOOTSTRAP_PYTHON" = 1 ] &&
       [ "$PYTHON_EXPLICIT" = 0 ] &&
       [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" != 1 ]; then
        # Resolve and claim exactly the same build directory as the later
        # public launcher. Do not let an early bootstrap write unowned paths.
        BUILD_DIR=$("$HOST_PYTHON" "$WHP_PORTABLE_BUILD_TOOL" --print-build-dir) || exit 1
        export BUILD_DIR
        "$HOST_PYTHON" "$WHP_PORTABLE_BUILD_TOOL" --claim-build-dir || exit 1
        if [ "$WHP_GIT_SEED_SELECTED" != 1 ]; then
            whp_select_seed_git || exit 1
        fi
        whp_native_binutils_promote "$HOST_PYTHON" || exit 1
    fi
fi

# Explicit PYTHON remains authoritative. Otherwise BOOTSTRAP_PYTHON follows the
# same auto/force/disable policy as the other WHP-managed dependencies:
# auto uses a usable host Python and falls back to the pinned fork, 1 selects
# the fork (reusing its valid cache), and 0 requires a usable host interpreter.
# Only WHP_PYTHON_BOOTSTRAP_CLEAN=1 requests a clean native rebuild.
if [ "$PYTHON_EXPLICIT" = 1 ]; then
    PYTHON=$HOST_PYTHON
elif [ "$BOOTSTRAP_PYTHON" = 1 ]; then
    PYTHON=
else
    PYTHON=$HOST_PYTHON
fi

if [ -z "${PYTHON:-}" ]; then
    if [ "$BOOTSTRAP_PYTHON" = 0 ]; then
        printf '%s\n' \
            'error: Python 3.9 or newer is required, but BOOTSTRAP_PYTHON=0 disables the bundled fallback.' \
            'Install Python, set PYTHON, or enable the WHP Python bootstrap.' >&2
        exit 1
    fi
    # Bundled Python consumes pinned Git sources even when the parent
    # refresh was disabled or skipped. Publish the same root Git that
    # subsequent host tools will use, rather than rediscovering it.
    if [ "$WHP_GIT_SEED_SELECTED" != 1 ]; then
        whp_select_seed_git || exit 1
    fi
    PYTHON=$(/bin/sh "$SOURCE_DIR/scripts/bootstrap-python.sh") || exit $?
    # Isolate the managed runtime and its downstream virtual environments.
    # The bootstrap child cannot clear these variables in the parent shell.
    unset PYTHONHOME PYTHONPATH PYTHONUSERBASE
    PYTHONNOUSERSITE=1
    export PYTHONNOUSERSITE
    if ! whp_python_usable "$PYTHON"; then
        printf 'error: bundled WHP Python is not Python 3.9 or newer: %s\n' \
            "${PYTHON:-<missing>}" >&2
        exit 1
    fi
    whp_publish_tool_path "$(whp_command_dir "$PYTHON")" managed || exit 1
fi

if [ -z "${PYTHON:-}" ]; then
    printf 'error: Python 3.9 or newer is required by QEMU\n' >&2
    exit 1
fi
export PYTHON WHP_USER_CONFIG
unset HOST_PYTHON PYTHON_EXPLICIT

# Report the already captured host after Python bootstrap; no second uname.
printf 'WHP host: %s (%s/%s)\n' \
    "$WHP_HOST_NAME" "$WHP_HOST_KERNEL" "$WHP_HOST_ARCH" >&2
unset WHP_HOST_NAME

# Resolve BUILD_DIR exactly once before choosing the Bash or portable runner.
# This prevents shell availability from selecting a different QEMU build tree,
# makes relative overrides source-relative, and gives read-only source trees a
# writable cache fallback when possible.
BUILD_DIR=$("$PYTHON" "$WHP_PORTABLE_BUILD_TOOL" --print-build-dir) || exit 1
export BUILD_DIR

if [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" = 1 ]; then
    printf 'BUILD_DIR=%s\n' "$BUILD_DIR"
    exit 0
fi

# Saved configuration supplies portable policy defaults. Explicit environment
# variables remain one-run overrides and therefore take precedence. Load it
# before selecting Ninja so menuconfig can choose the build executor used by
# both the LLVM bootstrap and QEMU itself.
WHP_CONFIG_ENV=$("$PYTHON" "$WHP_CONFIG_TOOL" --shell "$WHP_USER_CONFIG") || exit 1
eval "$WHP_CONFIG_ENV"
unset WHP_CONFIG_ENV

case "${WHP_MACOS_ARCH:-auto}:$WHP_HOST_OS" in
    auto:*|arm64:macos|arm64e:macos|x86_64:macos) ;;
    arm64:*|arm64e:*|x86_64:*)
        printf 'error: WHP_MACOS_ARCH=%s requires a macOS host\n' "$WHP_MACOS_ARCH" >&2
        exit 1 ;;
    *)
        printf 'error: WHP_MACOS_ARCH must be auto, arm64, arm64e, or x86_64: %s\n' \
            "$WHP_MACOS_ARCH" >&2
        exit 1 ;;
esac

WHP_BOOTSTRAP_RUNTIME_PREFIX=$(whp_require_binary_switch WHP_BOOTSTRAP_RUNTIME_PREFIX "${WHP_BOOTSTRAP_RUNTIME_PREFIX:-0}") || exit 1
export WHP_BOOTSTRAP_RUNTIME_PREFIX
# All runners share the same installation root, independently of source and build paths.
PREFIX=$("$PYTHON" "$WHP_PORTABLE_BUILD_TOOL" --print-prefix) || exit 1
export PREFIX
if [ "$WHP_BOOTSTRAP_RUNTIME_PREFIX" = 1 ]; then
    case "$WHP_HOST_OS" in
        macos|linux) ;;
        *) printf 'error: managed runtime prefix supports native macOS and Linux only\n' >&2; exit 1 ;;
    esac
fi

# Validate native LLVM selection before PGO recursion, managed Git, Cargo,
# CMake, Ninja, or other optional host dependency work. Saved settings have
# been merged with explicit environment overrides at this point.
BOOTSTRAP_NATIVE_LLVM=$(whp_require_binary_switch BOOTSTRAP_NATIVE_LLVM "${BOOTSTRAP_NATIVE_LLVM:-0}") || exit 1
export BOOTSTRAP_NATIVE_LLVM
if [ "$BOOTSTRAP_NATIVE_BINUTILS" = 1 ] &&
   { [ "$WHP_HOST_OS" != macos ] || [ "$BOOTSTRAP_NATIVE_LLVM" != 1 ]; }; then
    printf '%s\n' 'error: native Binutils archive bootstrap requires macOS and native LLVM' >&2
    exit 1
fi
# Resolve the C++ seed before optional host libraries and caches consume it.
# Keep Windows PCbuild and the managed LLVM toolchain paths independent.
if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ]; then
    case "$WHP_HOST_OS" in
        windows) ;;
        *)
            whp_auto_seed_pair=0
            if [ -z "${WHP_CC_SEED:-}${WHP_CLANG_SEED:-}${WHP_CXX_SEED:-}${CXX_FOR_BUILD:-}${CC:-}${CXX:-}" ]; then
                whp_auto_seed_pair=1
            fi
            CXX_FOR_BUILD=$("$SEEDS_DIR/cxx.sh" --print-cxx) || exit 1
            export CXX_FOR_BUILD
            printf 'QEMU seed cxx: %s\n' "$CXX_FOR_BUILD" >&2
            # Only publish automatic defaults, never an explicit build-only
            # override or an artifact compiler selected by the caller.
            case "$WHP_HOST_OS:$whp_auto_seed_pair:$BOOTSTRAP_NATIVE_LLVM" in
                linux:1:0|freebsd:1:0|openbsd:1:0|netbsd:1:0|dragonfly:1:0|solaris:1:0)
                    CC=$CC_FOR_BUILD
                    CXX=$CXX_FOR_BUILD
                    export CC CXX
                    ;;
            esac
            unset whp_auto_seed_pair
            ;;
    esac
fi
if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then
    # Building GCC takes long enough that an unusable choice must stop here.
    case "${NATIVE_LLVM_BOOTSTRAP_COMPILER:-auto}:$WHP_HOST_OS" in
        auto:*|gcc:linux) ;;
        gcc:*)
            printf 'error: NATIVE_LLVM_BOOTSTRAP_COMPILER=gcc supports Linux hosts only: %s\n' \
                "$WHP_HOST_OS" >&2
            exit 1
            ;;
        *)
            printf 'error: NATIVE_LLVM_BOOTSTRAP_COMPILER must be auto or gcc: %s\n' \
                "$NATIVE_LLVM_BOOTSTRAP_COMPILER" >&2
            exit 1
            ;;
    esac
    # Validate the LLD opt-in before starting an expensive LLVM bootstrap,
    # while preserving the independent QEMU and LLVM host ABI selections.
    # QEMU_HOST_LINKER=lld is an explicit LLD request too: on ARM64e it opts
    # in, still behind the authenticated-fixup probe. Contradictions stop here.
    if [ "${WHP_HOST_OS:-}" = macos ] && [ "${QEMU_HOST_LINKER:-auto}" = lld ]; then
        case "${QEMU_ASAN:-n}" in
            1|y)
                printf 'error: QEMU_HOST_LINKER=lld conflicts with QEMU_ASAN on macOS; use auto or system\n' >&2
                exit 1
                ;;
        esac
        case "${WHP_MACOS_ARCH:-auto}:${WHP_ARM64E_USE_LLD:-}" in
            arm64e:) WHP_ARM64E_USE_LLD=1 ;;
            arm64e:0)
                printf 'error: QEMU_HOST_LINKER=lld conflicts with WHP_ARM64E_USE_LLD=0; unset one of them\n' >&2
                exit 1
                ;;
        esac
    fi
    WHP_ARM64E_USE_LLD="${WHP_ARM64E_USE_LLD:-0}"
    case "$WHP_ARM64E_USE_LLD" in
        0|1) ;;
        *)
            printf 'error: WHP_ARM64E_USE_LLD must be 0 or 1\n' >&2
            exit 1
            ;;
    esac
    export WHP_ARM64E_USE_LLD
fi

# The retired BOOTSTRAP_SCCACHE menu toggle is represented by a provider in
# COMPILER_CACHE. Resolve it before any bootstrap or cache consumer starts.
# Keep the legacy environment override, but do not accept contradictory
# requests: a managed build cannot simultaneously be opted out.
if [ "${COMPILER_CACHE:-auto}" = managed-sccache ]; then
    case "${BOOTSTRAP_SCCACHE:-}" in
        ''|1) BOOTSTRAP_SCCACHE=1 ;;
        0)
            printf '%s\n' \
                'error: COMPILER_CACHE=managed-sccache conflicts with BOOTSTRAP_SCCACHE=0' >&2
            exit 2 ;;
        *)
            printf 'error: BOOTSTRAP_SCCACHE must be 0 or 1: %s\n' \
                "$BOOTSTRAP_SCCACHE" >&2
            exit 2 ;;
    esac
    COMPILER_CACHE=sccache
    export BOOTSTRAP_SCCACHE COMPILER_CACHE
fi

# Validate the effective menu choice before starting any PGO or dependency build.
QEMU_HOST_PGO=${QEMU_HOST_PGO:-off}
case "$QEMU_HOST_PGO" in
    on) QEMU_HOST_PGO=use ;;
    off|generate|use) ;;
    *)
        printf 'error: QEMU_HOST_PGO must be off or on (legacy generate/use also accepted): %s\n' "$QEMU_HOST_PGO" >&2
        exit 2
        ;;
esac
export QEMU_HOST_PGO

# PGO use implies an instrumented generate pass if there are no saved
# profiles. Training requires running the instrumented emulator, not just
# compiling it. Keep this before any firmware/LLVM bootstrap so the generate
# pass can reuse the same build tree without a second bootstrap in the use
# phase until a real profile is available.
if [ "${QEMU_HOST_PGO:-off}" = use ] &&
   [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ]; then
    if [ "${WHP_PGO_GENERATION_CHILD:-0}" = 1 ]; then
        printf 'error: nested QEMU PGO generation unexpectedly requested use\n' >&2
        exit 2
    fi
    WHP_PGO_STAGE=$("$PYTHON" "$SOURCE_DIR/scripts/whp-build/pgo-profile.py" \
        --mode status --build-dir "$BUILD_DIR") || exit 1
    if [ "$WHP_PGO_STAGE" = generate ]; then
        # Validate a saved or one-run training script before the expensive
        # instrumented build. The menu's manual mode remains supported.
        WHP_PGO_TRAIN_PATH=
        case "${QEMU_PGO_TRAIN_SCRIPT:-manual}" in
            manual) ;;
            /*) WHP_PGO_TRAIN_PATH="$QEMU_PGO_TRAIN_SCRIPT" ;;
            *) WHP_PGO_TRAIN_PATH="$SOURCE_DIR/$QEMU_PGO_TRAIN_SCRIPT" ;;
        esac
        if [ -n "$WHP_PGO_TRAIN_PATH" ] &&
           { [ ! -f "$WHP_PGO_TRAIN_PATH" ] || [ ! -x "$WHP_PGO_TRAIN_PATH" ]; }; then
            printf 'error: QEMU_PGO_TRAIN_SCRIPT is not an executable file: %s\n' \
                "$WHP_PGO_TRAIN_PATH" >&2
            exit 2
        fi
        printf 'QEMU PGO: no training profiles; building generate stage first.\n' >&2
        QEMU_HOST_PGO=generate WHP_PGO_GENERATION_CHILD=1 \
            WHP_SOURCE_UPDATE_DONE=1 RUN_TESTS=0 INSTALL_AFTER_BUILD=0 \
            "$WHP_PUBLIC_BUILD_LAUNCHER" "$@" || exit 1
        mkdir -p "$BUILD_DIR/pgo-raw" || exit 1
        if [ -z "$WHP_PGO_TRAIN_PATH" ]; then
            printf '%s\n' \
                'QEMU PGO: instrumented generate build is ready.' \
                'Run representative guest workloads with:' \
                "  LLVM_PROFILE_FILE=$BUILD_DIR/pgo-raw/%m-%p.profraw" \
                "Then rerun ./${WHP_PUBLIC_BUILD_LAUNCHER##*/} with PGO on and the same targets." \
                'For an automatic training+use pass, set QEMU_PGO_TRAIN_SCRIPT to an executable training script.' >&2
            exit 2
        fi
        printf 'QEMU PGO: training instrumented QEMU via %s\n' \
            "$WHP_PGO_TRAIN_PATH" >&2
        LLVM_PROFILE_FILE="$BUILD_DIR/pgo-raw/%m-%p.profraw" \
            WHP_PGO_BUILD_DIR="$BUILD_DIR" \
            "$WHP_PGO_TRAIN_PATH" "$@" || exit 1
        WHP_PGO_STAGE=$("$PYTHON" "$SOURCE_DIR/scripts/whp-build/pgo-profile.py" \
            --mode status --build-dir "$BUILD_DIR") || exit 1
        if [ "$WHP_PGO_STAGE" != use ]; then
            printf '%s\n' \
                'error: the PGO training script returned without writing nonempty .profraw files.' \
                'Check LLVM_PROFILE_FILE and ensure the instrumented QEMU exits cleanly.' >&2
            exit 2
        fi
        # Merge with the actual QEMU host compiler later in configure.bash,
        # after optional native LLVM bootstrap selects CC.
        unset WHP_PGO_TRAIN_PATH
    fi
    unset WHP_PGO_STAGE
fi

# Seed tools and optional libraries write into BUILD_DIR before the macOS
# wrapper runs. Record verified ownership first, without touching probes.
# Never claim an unrelated nonempty directory or a different host ABI.
if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ]; then
    "$PYTHON" "$WHP_PORTABLE_BUILD_TOOL" --claim-build-dir || exit 1
fi

# Resolve one macOS compiler job budget before compiled dependencies or native
# LLVM start. Explicit JOBS remains authoritative.
if [ "$WHP_HOST_OS" = macos ]; then
    JOBS=$("$PYTHON" "$SOURCE_DIR/scripts/job-budget.py" --print-jobs) || exit 1
    export JOBS
    printf 'WHP macOS compile power: %s (%s jobs)\n' \
        "${MACOS_BUILD_POWER:-balanced}" "$JOBS" >&2
fi

# Host-library helpers are function-only at source time. Load them before the
# host-tool phase so that low-level libraries can be scheduled at their real
# dependency boundary without flattening them into the later QEMU artifact
# library phase.
. "$SOURCE_DIR/scripts/whp-build/host-libraries.sh"

# The managed sccacher fork is scheduled after host Git, bootstrap zlib,
# and submodule reconciliation, but before native LLVM consumes its cache.
# Never trust an inherited successful-build marker.
unset WHP_MANAGED_SCCACHE WHP_SCCACHE_BUILD_AR WHP_SCCACHE_BUILD_RANLIB
BOOTSTRAP_SCCACHE=$(whp_require_binary_switch BOOTSTRAP_SCCACHE "${BOOTSTRAP_SCCACHE:-0}") || exit 1
export BOOTSTRAP_SCCACHE

# Keep host-tool bootstraps out of the public entrypoint. This module is sourced
# here so its environment mutations preserve dependency order. It prepares the
# isolated bootstrap-zlib edge before managed Git, while QEMU's artifact zlib,
# SDL, and JACK remain in the later compiler-selected library phase.
# If neither source refresh nor bundled Python needed Git, select it here.
# Never select a second root Git during the same launcher invocation.
if [ "$WHP_GIT_SEED_SELECTED" != 1 ]; then
    whp_select_seed_git || exit 1
fi
# Earliest remaining admission boundary: Python, the independent compiler,
# Git and seed Make are ready, but managed Bash/Perl/Autotools/Git/Ninja and
# the compiler-cache build have not started. A previous early promotion is
# reused without running the producer again.
if [ "$BOOTSTRAP_NATIVE_BINUTILS" = 1 ] &&
   [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ]; then
    whp_native_binutils_promote "$PYTHON" || exit 1
fi
# Run once after selecting a verified Git, before Ninja and LLVM. In the
# native LLVM lane this is the seed, not the deferred managed Git.
# Reconciliation does not repeat the selected Git seed.
whp_prepare_git_dependent_cache()
{
    # Reconcile only already-initialized Git submodules after the selected Git
    # bootstrap. Uninitialized firmware/toolchains remain lazy; dirty sources and
    # attached developer branches are never changed.
    if [ "${WHP_SOURCE_UPDATE:-auto}" != 0 ] &&
       [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ]; then
        "$PYTHON" "$SOURCE_DIR/scripts/whp-build/update-submodules.py" \
            --source "$SOURCE_DIR" || exit 1
    fi
    # Cargo and its native C dependencies need the verified Git seed and
    # QEMU submodule reconciliation, not the deferred managed Git. Keep the cache ready
    # before the native LLVM configure/build starts.
    if [ "$BOOTSTRAP_SCCACHE" = 1 ] &&
       [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
       [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ]; then
        case "${COMPILER_CACHE:-auto}" in
            auto|sccache) ;;
            *)
                printf "error: BOOTSTRAP_SCCACHE=1 conflicts with COMPILER_CACHE=%s\n" \
                    "$COMPILER_CACHE" >&2
                exit 1
                ;;
        esac
        if [ -n "${WHP_COMPILER_CACHE_CMD:-}" ]; then
            printf "error: BOOTSTRAP_SCCACHE=1 conflicts with WHP_COMPILER_CACHE_CMD\n" >&2
            exit 1
        fi
        # Cargo's native C++ build scripts need the same validated host tool
        # identity as C. This happens after host Git but before managed Ninja/LLVM.
        if [ -z "${CXX_FOR_BUILD:-}" ]; then
            CXX_FOR_BUILD=$("$SEEDS_DIR/cxx.sh" --print-cxx) || exit 1
            export CXX_FOR_BUILD
        fi
        # Native Cargo crates archive their C objects before managed LLVM exists.
        # Keep the seed pair private to sccacher, not the artifact AR/RANLIB.
        WHP_SCCACHE_BUILD_AR=$(/bin/sh "$SEEDS_DIR/ar.sh" --print-seed) || exit 1
        WHP_SCCACHE_BUILD_RANLIB=$(WHP_AR_SEED="$WHP_SCCACHE_BUILD_AR" \
            /bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed) || exit 1
        export WHP_SCCACHE_BUILD_AR WHP_SCCACHE_BUILD_RANLIB
        WHP_COMPILER_CACHE_CMD=$("$PYTHON" "$SOURCE_DIR/scripts/ensure-sccache.py" \
            --build-dir "$BUILD_DIR") || exit 1
        COMPILER_CACHE=sccache
        # Only the managed pinned fork has the PCH consumer hash/invalidation
        # guarantees needed to cache LLVM C++ objects while PCH is enabled.
        WHP_MANAGED_SCCACHE=1
        export WHP_COMPILER_CACHE_CMD COMPILER_CACHE WHP_MANAGED_SCCACHE
        printf "WHP compiler cache: managed sccacher (%s)\n" "$WHP_COMPILER_CACHE_CMD" >&2
    fi
}

. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"

# WHP DTC post-host bootstrap reconciliation
# The parent QEMU source update has already run (and re-execed if necessary).
# DTC needs the final PYTHON and GIT selected by host-tools.sh, not an early
# PATH fallback. Inspect existing DTC on normal builds, even when an unchanged
# incremental build would skip configure. Keep absent DTC Meson-lazy unless
# the user explicitly enables the menuconfig prefetch switch. A system or
# disabled libfdt provider never needs the internal DTC checkout.
QEMU_DOWNLOAD_DEPENDENCIES=$(whp_require_binary_switch QEMU_DOWNLOAD_DEPENDENCIES "${QEMU_DOWNLOAD_DEPENDENCIES:-1}") || exit 1
export QEMU_DOWNLOAD_DEPENDENCIES
# Auto prefetch is limited to an explicitly selected internal provider.
# It cannot grant download permission or trigger speculative DTC checkout.
if [ "${WHP_DTC_FETCH_MISSING:-0}" = auto ]; then
    if [ "${QEMU_FDT_MODE:-auto}" = internal ] &&
       [ "$QEMU_DOWNLOAD_DEPENDENCIES" = 1 ]; then
        WHP_DTC_FETCH_MISSING=1
    else
        WHP_DTC_FETCH_MISSING=0
    fi
fi
WHP_DTC_FETCH_MISSING=$(whp_require_binary_switch WHP_DTC_FETCH_MISSING "${WHP_DTC_FETCH_MISSING:-0}") || exit 1
export WHP_DTC_FETCH_MISSING
if [ "$QEMU_DOWNLOAD_DEPENDENCIES" = 1 ] &&
   [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
   [ -f "$SOURCE_DIR/subprojects/dtc.wrap" ] &&
   [ "${QEMU_FDT_MODE:-auto}" != system ] &&
   [ "${QEMU_FDT_MODE:-auto}" != disabled ] &&
   { [ "${WHP_SOURCE_UPDATE:-auto}" != 0 ] || [ "$WHP_DTC_FETCH_MISSING" = 1 ]; } &&
   { [ -d "$SOURCE_DIR/subprojects/dtc" ] || [ "$WHP_DTC_FETCH_MISSING" = 1 ]; }; then
    printf '%s\n' 'WHP DTC: reconciling pinned wrap after host Git/Python selection' >&2
    if [ "$WHP_DTC_FETCH_MISSING" = 1 ]; then
        "$PYTHON" "$SOURCE_DIR/scripts/ensure-dtc-subproject.py" \
            --source "$SOURCE_DIR" --fetch-missing || exit 1
    else
        "$PYTHON" "$SOURCE_DIR/scripts/ensure-dtc-subproject.py" \
            --source "$SOURCE_DIR" || exit 1
    fi
fi

# QEMU-linked host libraries use the seed compiler when native LLVM is
# disabled and the promoted LLVM compiler otherwise. The LLVM switch was
# already validated immediately after loading .whpconfig, before any managed
# host dependency could start.
if [ "$BOOTSTRAP_NATIVE_LLVM" = 0 ]; then
    whp_prepare_qemu_host_libraries
fi

portable_core()
{
    if [ "${WHP_SHELL_PROBE_ONLY:-0}" = 1 ]; then
        printf 'WHP build shell: unavailable (portable Python core)\n'
        printf 'CONFIG_SHELL: <QEMU configure default>\n'
        exit 0
    fi
    exec "$PYTHON" "$WHP_PORTABLE_BUILD_TOOL" "$@"
}

# The portable core is a real build path, not an error fallback. It keeps
# QEMU buildable on hosts that satisfy QEMU's prerequisites but do not provide
# a usable GNU Bash. CI can force this path even when Bash is installed.
if [ "${WHP_FORCE_PORTABLE_CORE:-0}" = 1 ] || [ -z "$WHP_BUILD_BASH" ]; then
    portable_core "$@"
fi

if [ ! -x "$WHP_BUILD_BASH" ]; then
    if [ "$WHP_BUILD_BASH_EXPLICIT" = 1 ]; then
        printf 'error: WHP_BUILD_BASH is not executable: %s\n' "$WHP_BUILD_BASH" >&2
        exit 1
    fi
    portable_core "$@"
fi

if ! (whp_exec_bash -c '
    test -n "${BASH_VERSION:-}" || exit 1
    # A Bash binary invoked as sh is still in POSIX mode.
    if shopt -oq posix; then exit 1; fi
    test "${BASH_VERSINFO[0]}" -gt 3 ||
        { test "${BASH_VERSINFO[0]}" -eq 3 &&
          test "${BASH_VERSINFO[1]}" -ge 2; }
') >/dev/null 2>&1; then
    if [ "$WHP_BUILD_BASH_EXPLICIT" = 1 ]; then
        printf 'error: WHP_BUILD_BASH is not GNU Bash 3.2 or newer: %s\n' \
            "$WHP_BUILD_BASH" >&2
        exit 1
    fi
    portable_core "$@"
fi

# zsh is the default interactive shell on current macOS releases, but the WHP
# implementation graph intentionally remains Bash. Let zsh own the macOS
# orchestration boundary while keeping Bash as CONFIG_SHELL and as the explicit
# interpreter for Bash-only helpers. -f prevents user zsh startup files from
# changing build semantics.
WHP_BUILD_FRONTEND_KIND=bash
WHP_BUILD_FRONTEND_SHELL="$WHP_BUILD_BASH"
if [ "$WHP_HOST_OS" = macos ]; then
    case "$WHP_BUILD_SHELL" in
        auto|zsh)
            WHP_ZSH=$(whp_run_posix "$SEEDS_DIR/zsh.sh" --print-seed 2>/dev/null) || WHP_ZSH=
            if [ -n "$WHP_ZSH" ]; then
                WHP_BUILD_FRONTEND_KIND=zsh
                WHP_BUILD_FRONTEND_SHELL="$WHP_ZSH"
            elif [ "$WHP_BUILD_SHELL" = zsh ] || [ -n "${WHP_ZSH_SEED:-}" ]; then
                printf 'error: WHP_BUILD_SHELL=zsh requires a usable zsh\n' >&2
                exit 1
            fi
            unset WHP_ZSH
            ;;
        bash) ;;
    esac
elif [ "$WHP_BUILD_SHELL" = zsh ]; then
    printf 'error: WHP_BUILD_SHELL=zsh is currently supported only on macOS\n' >&2
    exit 1
fi
export WHP_BUILD_SHELL WHP_BUILD_FRONTEND_KIND WHP_BUILD_FRONTEND_SHELL

WHP_INCREMENTAL_BUILD=${WHP_INCREMENTAL_BUILD:-1}
case "$WHP_INCREMENTAL_BUILD" in
    0|1) ;;
    *)
        printf 'error: WHP_INCREMENTAL_BUILD must be 0 or 1\n' >&2
        exit 1
        ;;
esac

if [ "$WHP_INCREMENTAL_BUILD" = 1 ]; then
    OPENBIOS_FORCE_RECONFIGURE=${OPENBIOS_FORCE_RECONFIGURE:-0}
    POWERPC_TOOLCHAIN_FORCE_REBUILD=${POWERPC_TOOLCHAIN_FORCE_REBUILD:-0}
    NATIVE_LLVM_FORCE_REBUILD=${NATIVE_LLVM_FORCE_REBUILD:-0}
else
    OPENBIOS_FORCE_RECONFIGURE=${OPENBIOS_FORCE_RECONFIGURE:-1}
    POWERPC_TOOLCHAIN_FORCE_REBUILD=${POWERPC_TOOLCHAIN_FORCE_REBUILD:-1}
    NATIVE_LLVM_FORCE_REBUILD=${NATIVE_LLVM_FORCE_REBUILD:-1}
fi
export WHP_INCREMENTAL_BUILD OPENBIOS_FORCE_RECONFIGURE \
    POWERPC_TOOLCHAIN_FORCE_REBUILD NATIVE_LLVM_FORCE_REBUILD

# An explicit ARM64e LLD request must not silently fall back to Apple ld,
# nor combine with ASan while the linker/runtime contract is unverified.
if [ "${WHP_HOST_OS:-}" = macos ] &&
   [ "${WHP_MACOS_ARCH:-auto}" = arm64e ] &&
   [ "${WHP_ARM64E_USE_LLD:-0}" = 1 ]; then
    if [ "$BOOTSTRAP_NATIVE_LLVM" != 1 ]; then
        printf 'error: ARM64e LLD requires BOOTSTRAP_NATIVE_LLVM=1\n' >&2
        exit 1
    fi
    case "${QEMU_ASAN:-n}" in
        1|y)
            printf 'error: ARM64e LLD is not enabled for QEMU_ASAN; use Apple ld\n' >&2
            exit 1
            ;;
    esac
fi

if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then
    # These are independent executable ABIs. A menu request for arm64e LLVM
    # does not retarget QEMU itself; identify the difference before bootstrap.
    if [ "$WHP_HOST_OS" = macos ] &&
       [ "${NATIVE_LLVM_MACOS_ARCH:-auto}" != auto ] &&
       [ "${NATIVE_LLVM_MACOS_ARCH:-auto}" != "${WHP_MACOS_ARCH:-auto}" ]; then
        printf 'WHP ABI selections: LLVM host=%s; QEMU host=%s (independent; WHP_MACOS_ARCH governs QEMU)\n' \
            "$NATIVE_LLVM_MACOS_ARCH" "${WHP_MACOS_ARCH:-auto}" >&2
    fi
    NATIVE_LLVM_DIR=$(whp_run_frontend_posix "$SOURCE_DIR/scripts/bootstrap-native-clang.sh") || exit $?
    # The installed LLVM owns the artifact archive pair. Stop restoring the
    # pre-LLVM admission into host-only configure environments.
    unset WHP_NATIVE_BINUTILS_EARLY
    CC="$NATIVE_LLVM_DIR/bin/clang"
    CXX="$NATIVE_LLVM_DIR/bin/clang++"
    AR="${AR:-$NATIVE_LLVM_DIR/bin/llvm-ar}"
    RANLIB="${RANLIB:-$NATIVE_LLVM_DIR/bin/llvm-ranlib}"
    NM="${NM:-$NATIVE_LLVM_DIR/bin/llvm-nm}"
    OBJCOPY="$NATIVE_LLVM_DIR/bin/llvm-objcopy"
    OBJDUMP="$NATIVE_LLVM_DIR/bin/llvm-objdump"
    READELF="$NATIVE_LLVM_DIR/bin/llvm-readelf"
    STRIP="$NATIVE_LLVM_DIR/bin/llvm-strip"
    OBJC="$NATIVE_LLVM_DIR/bin/clang"
    whp_publish_tool_path "$NATIVE_LLVM_DIR/bin" managed || exit 1
    WHP_SHARED_LLVM_DIR="$NATIVE_LLVM_DIR"
    export NATIVE_LLVM_DIR WHP_SHARED_LLVM_DIR CC CXX AR RANLIB NM \
        OBJCOPY OBJDUMP READELF STRIP OBJC PATH

    whp_archive_toolchain_smoke "$CC" "$AR" "$RANLIB" "$BUILD_DIR" "$NM" || exit $?
    WHP_ARCHIVE_TOOL_SIGNATURE="$AR|$RANLIB|$NM"

    . "$SOURCE_DIR/scripts/whp-build/native-macho-linker.sh"
    # Keep Clang, compiler-rt, and Mach-O linker selection coherent. ARM64e
    # LLD is an opt-in development lane: ASan still requires the Apple linker.
    # Never silently promote arm64e just because an LLD executable exists.
    if [ "$WHP_HOST_OS" = macos ]; then
        LIPO="$NATIVE_LLVM_DIR/bin/llvm-lipo"
        whp_use_apple_linker=0
        case "${QEMU_ASAN:-n}:${WHP_MACOS_ARCH:-auto}" in
            1:*|y:*) whp_use_apple_linker=1 ;;
            *:arm64e)
                if [ "$WHP_ARM64E_USE_LLD" != 1 ]; then
                    whp_use_apple_linker=1
                fi
                ;;
        esac
        # QEMU's final host linker is selectable independently of the host OS.
        # Select a compatible LLVM bootstrap linker first; the QEMU-only mold
        # probe runs later, after firmware and toolchain preparation.
        case "${QEMU_HOST_LINKER:-auto}" in
            system|mold) whp_use_apple_linker=1 ;;
            lld)
                if [ "$whp_use_apple_linker" = 1 ]; then
                    printf 'error: selected LLD cannot satisfy this macOS ASan/ARM64e policy\n' >&2
                    exit 1
                fi
                ;;
        esac
        # Probe the exact installed LLD before mutating global flags. An
        # automatic failure may select Apple ld; an explicit request cannot.
        if [ "$whp_use_apple_linker" = 0 ]; then
            if whp_native_macho_link_probe lld "$NATIVE_LLVM_DIR/bin/ld64.lld"; then
                :
            else
                whp_link_status=$?
                [ "$whp_link_status" -lt 129 ] || exit "$whp_link_status"
                if [ "${QEMU_HOST_LINKER:-auto}" = lld ]; then
                    printf 'error: requested Mach-O LLD failed its native ABI/link probe\n' >&2
                    exit 1
                fi
                printf 'warning: automatic Mach-O LLD failed its native ABI/link probe; trying Apple ld\n' >&2
                whp_use_apple_linker=1
                unset whp_link_status
            fi
        fi
        if [ "$whp_use_apple_linker" = 1 ]; then
            # Reuse the SDK/developer-root verified by the initial native
            # compiler seeds; bypassing the shared resolver can select a
            # stale linker from another Xcode or Command Line Tools root.
            LD=$(whp_apple_find_tool ld system) || exit 1
            NATIVE_LLVM_LDFLAG=
            # Reject inherited overrides before the Bash macOS wrapper runs.
            for whp_link_input in \
                "CC:${CC:-}" "CXX:${CXX:-}" "OBJC:${OBJC:-}" \
                "CFLAGS:${CFLAGS:-}" "CXXFLAGS:${CXXFLAGS:-}" \
                "OBJCFLAGS:${OBJCFLAGS:-}" "CPPFLAGS:${CPPFLAGS:-}" \
                "LDFLAGS:${LDFLAGS:-}"; do
                whp_link_name=${whp_link_input%%:*}
                whp_link_value=${whp_link_input#*:}
                case " $whp_link_value " in
                    *" -fuse-ld="*|*" --ld-path="*)
                        printf 'error: %s overrides the Darwin Apple linker: %s\n' \
                            "$whp_link_name" "$whp_link_value" >&2
                        exit 1
                        ;;
                esac
            done
            unset whp_link_input whp_link_name whp_link_value
            whp_native_macho_link_probe apple "$LD" || exit $?
            printf 'QEMU native Mach-O linker: Apple ld (system/ABI policy or fallback)\n'
        else
            LD="$NATIVE_LLVM_DIR/bin/ld64.lld"
            if [ ! -x "$LD" ]; then
                printf 'error: LLVM bootstrap did not install the selected Mach-O linker: %s\n' "$LD" >&2
                exit 1
            fi
            NATIVE_LLVM_LDFLAG=-fuse-ld=lld
            # The driver must use our LLD, not another one selected by -B,
            # COMPILER_PATH or PATH. The build's flag lists are word-split.
            case "$LD" in
                *[[:space:]]*)
                    printf 'error: native LLD path contains whitespace; use a toolchain prefix without whitespace\n' >&2
                    exit 1 ;;
            esac
            case " ${LDFLAGS:-} " in
                *" $NATIVE_LLVM_LDFLAG "*) ;;
                *) LDFLAGS="${LDFLAGS:+$LDFLAGS }$NATIVE_LLVM_LDFLAG" ;;
            esac
            case " ${LDFLAGS:-} " in
                *" --ld-path=$LD "*) ;;
                *) LDFLAGS="${LDFLAGS:+$LDFLAGS }--ld-path=$LD" ;;
            esac
            printf 'WHP promoted Mach-O linker: %s\n' "$LD" >&2
            if [ "${WHP_MACOS_ARCH:-auto}" = arm64e ]; then
                printf 'QEMU native Mach-O linker: LLD (explicit ARM64e development mode)\n'
            fi
        fi
        unset whp_use_apple_linker
        export LD LIPO NATIVE_LLVM_LDFLAG LDFLAGS WHP_ARM64E_USE_LLD
    fi
    printf 'QEMU native compiler: WHP LLVM (%s)\n' "$NATIVE_LLVM_DIR"
    printf 'QEMU host archiver: %s\n' "$AR"
fi

# Publish the canonical configuration shell before Autotools dependencies.
# This preserves the shell contract while still letting native LLVM come first.
unset QEMU_CONFIG_SHELL TOOLCHAIN_CONFIG_SHELL
CONFIG_SHELL="$WHP_BUILD_BASH"
WHP_BUILD_ENTRY_NORMALIZED=1
export WHP_BUILD_BASH CONFIG_SHELL WHP_BUILD_ENTRY_NORMALIZED

# Autotools dependencies must be configured only after the requested native
# LLVM toolchain is available. Otherwise Libtool can cache system ar/ranlib/nm
# before llvm-ar/llvm-ranlib/llvm-nm exist and leak those stale choices into
# libisofs and other downstream projects.
BOOTSTRAP_LIBTOOL=${BOOTSTRAP_LIBTOOL:-auto}
BOOTSTRAP_LIBTOOL=$(whp_normalize_auto_switch BOOTSTRAP_LIBTOOL "$BOOTSTRAP_LIBTOOL") || exit 1
export BOOTSTRAP_LIBTOOL

# GNU Libtool is a host-side Autotools generator used by source dependencies
# such as libisofs. Auto revalidates an existing managed installation first,
# otherwise admits a host pair or builds the pinned fork; 1 selects the fork. Keep
# Apple /usr/bin/libtool out of this path because it is a different tool.
if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
   [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
   [ "$BOOTSTRAP_LIBTOOL" != 0 ]; then
    LIBTOOL_BOOTSTRAP_MODE=auto
    if [ "$BOOTSTRAP_LIBTOOL" = 1 ]; then
        LIBTOOL_BOOTSTRAP_MODE=force
    fi
    WHP_LIBTOOL_PREFIX=$(
        "$PYTHON" "$SOURCE_DIR/scripts/ensure-libtool.py" \
            --build-dir "$BUILD_DIR" --mode "$LIBTOOL_BOOTSTRAP_MODE" --report-host-pair
    ) || exit 1
    unset LIBTOOL_BOOTSTRAP_MODE

    case "$WHP_LIBTOOL_PREFIX" in
        "host
"*)
            # The host pair has no managed prefix or bootstrap marker.
            if ! {
                IFS= read -r whp_libtool_kind &&
                IFS= read -r LIBTOOL &&
                IFS= read -r LIBTOOLIZE &&
                ! IFS= read -r whp_libtool_extra
            } <<EOF
$WHP_LIBTOOL_PREFIX
EOF
            then
                printf '%s\n' 'error: invalid GNU Libtool host report' >&2
                exit 1
            fi
            if [ ! -f "$LIBTOOL" ] || [ ! -x "$LIBTOOL" ] ||
               [ ! -f "$LIBTOOLIZE" ] || [ ! -x "$LIBTOOLIZE" ]; then
                printf '%s\n' 'error: invalid GNU Libtool host selection' >&2
                exit 1
            fi
            WHP_LIBTOOL_PREFIX=
            WHP_LIBTOOL_SEED=$LIBTOOL
            WHP_LIBTOOLIZE_SEED=$LIBTOOLIZE
            export LIBTOOL LIBTOOLIZE WHP_LIBTOOL_SEED WHP_LIBTOOLIZE_SEED
            unset whp_libtool_kind whp_libtool_extra
            ;;
    esac

    if [ -n "$WHP_LIBTOOL_PREFIX" ]; then
        LIBTOOL="$WHP_LIBTOOL_PREFIX/bin/libtool"
        LIBTOOLIZE="$WHP_LIBTOOL_PREFIX/bin/libtoolize"
        whp_publish_tool_path "$WHP_LIBTOOL_PREFIX/bin" managed || exit 1
        WHP_LIBTOOL_ACLOCAL="$WHP_LIBTOOL_PREFIX/share/aclocal"
        if [ ! -f "$WHP_LIBTOOL_ACLOCAL/libtool.m4" ] ||
           [ ! -f "$WHP_LIBTOOL_PREFIX/share/libtool/build-aux/ltmain.sh" ]; then
            printf 'error: managed Libtool macro/auxiliary directory incomplete: %s\n' "$WHP_LIBTOOL_PREFIX" >&2
            exit 1
        fi
        ACLOCAL_PATH="$WHP_LIBTOOL_ACLOCAL${ACLOCAL_PATH:+:$ACLOCAL_PATH}"
        export ACLOCAL_PATH
        # Replace the earlier seed identities too; they outrank LIBTOOLIZE.
        WHP_LIBTOOL_SEED=$LIBTOOL
        WHP_LIBTOOLIZE_SEED=$LIBTOOLIZE
        export WHP_LIBTOOL_PREFIX LIBTOOL LIBTOOLIZE PATH
        export WHP_LIBTOOL_SEED WHP_LIBTOOLIZE_SEED
        printf 'QEMU managed GNU Libtool: %s; %s\n' "$LIBTOOL" "$LIBTOOLIZE" >&2

        # Reuse the exact host tools selected while bootstrapping Libtool.
        # This prevents downstream libtoolize users from rediscovering a
        # different archiver/linker suite after the LLVM-first selection.
        WHP_LIBTOOL_MARKER="$WHP_LIBTOOL_PREFIX/.whp-libtool-bootstrap"
        whp_libtool_marker_tool()
        {
            whp_marker_required_tool "$WHP_LIBTOOL_MARKER" "$1"
        }
        whp_libtool_marker_value()
        {
            whp_marker_required_value "$WHP_LIBTOOL_MARKER" "$1"
        }
        AR=$(whp_libtool_marker_tool AR)
        RANLIB=$(whp_libtool_marker_tool RANLIB)
        NM=$(whp_libtool_marker_tool NM)
        OBJDUMP=$(whp_libtool_marker_tool OBJDUMP)
        STRIP=$(whp_libtool_marker_tool STRIP)
        # Libtool's private Darwin linker policy can differ from QEMU's
        # explicit LLD/Apple ld selection. Do not overwrite that selection.
        whp_libtool_ld=$(whp_libtool_marker_tool LD)
        if [ "$BOOTSTRAP_NATIVE_LLVM" != 1 ] || [ "$WHP_HOST_OS" != macos ]; then
            LD=$whp_libtool_ld
        fi
        unset whp_libtool_ld
        if grep -q '^ARFLAGS=' "$WHP_LIBTOOL_MARKER"; then
            ARFLAGS=$(whp_libtool_marker_value ARFLAGS)
            AR_FLAGS=$ARFLAGS
            export ARFLAGS AR_FLAGS
        fi
        export AR RANLIB NM OBJDUMP STRIP LD
        if [ "$WHP_HOST_OS" = macos ]; then
            DSYMUTIL=$(whp_libtool_marker_tool DSYMUTIL)
            LIPO=$(whp_libtool_marker_tool LIPO)
            OTOOL=$(whp_libtool_marker_tool OTOOL)
            export DSYMUTIL LIPO OTOOL
        fi
        unset WHP_LIBTOOL_ACLOCAL WHP_LIBTOOL_MARKER
    fi
fi

if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then
    # Libtool may select a different archive family. Before any artifact
    # library consumer, keep explicit RANLIB/NM wrappers and compatible
    # alternatives rather than enforcing binary paths,
    # but require the exact Clang -> AR -> RANLIB -> NM capability chain to
    # succeed whenever a tool changed. This also rejects wrong-format NM tools.
    whp_archive_tool_signature_now="$AR|$RANLIB|$NM"
    if [ "$whp_archive_tool_signature_now" != "$WHP_ARCHIVE_TOOL_SIGNATURE" ]; then
        whp_archive_toolchain_smoke "$CC" "$AR" "$RANLIB" "$BUILD_DIR" "$NM" || exit $?
    fi
    unset whp_archive_tool_signature_now WHP_ARCHIVE_TOOL_SIGNATURE
fi

# libintl belongs to the final native artifact ABI, not the early autopoint
# seed used to bootstrap Make and sed. Do not fetch it for ordinary builds.
BOOTSTRAP_GETTEXT=${BOOTSTRAP_GETTEXT:-0}
case "$BOOTSTRAP_GETTEXT" in
    0) ;;
    1)
        if [ "${WHP_SHELL_PROBE_ONLY:-0}" != 1 ] &&
           [ "${WHP_PORTABLE_PROBE_ONLY:-0}" != 1 ] &&
           [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" != 1 ]; then
            if [ -n "${WHP_GLIB_GETTEXT_PREFIX:-}" ]; then
                printf '%s\n' 'error: BOOTSTRAP_GETTEXT=1 conflicts with WHP_GLIB_GETTEXT_PREFIX' >&2
                exit 1
            fi
            WHP_GLIB_GETTEXT_PREFIX=$(
                "$PYTHON" "$SOURCE_DIR/scripts/ensure-gettext.py" --build-dir "$BUILD_DIR"
            ) || exit 1
            if [ ! -f "$WHP_GLIB_GETTEXT_PREFIX/include/libintl.h" ] ||
               [ ! -f "$WHP_GLIB_GETTEXT_PREFIX/lib/libintl.dylib" ]; then
                printf '%s\n' 'error: incomplete pinned gettext runtime provider' >&2
                exit 1
            fi
            export WHP_GLIB_GETTEXT_PREFIX
            printf 'QEMU managed gettext runtime: %s\n' "$WHP_GLIB_GETTEXT_PREFIX" >&2

        fi
        ;;
    *) printf '%s\n' 'error: BOOTSTRAP_GETTEXT must be 0 or 1' >&2; exit 1 ;;
esac
export BOOTSTRAP_GETTEXT

# With native LLVM enabled, the seed has already acquired all compiler inputs.
# Build managed Git once, using the new toolchain and (if selected) libintl.
# Without native LLVM, retain the independent early Git and optional late
# localized profile. A failed automatic build keeps a validated previous Git.
if [ "${BOOTSTRAP_GIT:-0}" != 0 ] && whp_managed_git_requested &&
   { [ "${WHP_GIT_DEFERRED:-0}" = 1 ] || [ "$BOOTSTRAP_GETTEXT" = 1 ]; } &&
   [ "${WHP_BUILD_DIR_PROBE_ONLY:-0}" != 1 ]; then
    WHP_LATE_GIT_MODE=auto
    [ "$BOOTSTRAP_GIT" != 1 ] || WHP_LATE_GIT_MODE=force
    WHP_LATE_GIT_CC=${CC_FOR_BUILD:-}
    WHP_LATE_GIT_LINKER=
    if [ "${BOOTSTRAP_NATIVE_LLVM:-0}" = 1 ]; then
        WHP_LATE_GIT_CC=$CC
        if [ "${WHP_HOST_OS:-}" = macos ]; then
            WHP_LATE_GIT_LINKER=$LD
        fi
    fi
    if [ "${WHP_GIT_DEFERRED:-0}" = 1 ]; then
        whp_prepare_bootstrap_zlib "$WHP_LATE_GIT_CC"
    fi
    WHP_LATE_GIT_GETTEXT=
    [ "$BOOTSTRAP_GETTEXT" != 1 ] || WHP_LATE_GIT_GETTEXT=$WHP_GLIB_GETTEXT_PREFIX
    if WHP_LATE_GIT_PREFIX=$(
        CC_FOR_BUILD="$WHP_LATE_GIT_CC" \
        WHP_GIT_NATIVE_LINKER="$WHP_LATE_GIT_LINKER" \
        WHP_GIT_GETTEXT_PREFIX="$WHP_LATE_GIT_GETTEXT" \
        "$PYTHON" "$SOURCE_DIR/scripts/ensure-git.py" \
            --build-dir "$BUILD_DIR" --mode "$WHP_LATE_GIT_MODE"
    ) && [ -n "$WHP_LATE_GIT_PREFIX" ] &&
       [ -x "$WHP_LATE_GIT_PREFIX/bin/git" ] &&
       WHP_LATE_GIT_EXEC=$(env -u GIT_EXEC_PATH "$WHP_LATE_GIT_PREFIX/bin/git" --exec-path) &&
       [ -n "$WHP_LATE_GIT_EXEC" ]; then
        WHP_LATE_GIT="$WHP_LATE_GIT_PREFIX/bin/git"
        if [ -x "$WHP_LATE_GIT_EXEC/git-remote-https" ]; then
            WHP_GIT_PREFIX="$WHP_LATE_GIT_PREFIX"
            GIT="$WHP_LATE_GIT"
            unset GIT_EXEC_PATH
            whp_publish_tool_path "$WHP_GIT_PREFIX/bin" managed || exit 1
            export GIT WHP_GIT_PREFIX PATH
        elif [ "$BOOTSTRAP_GIT" = 1 ]; then
            printf '%s\n' 'error: managed Git lacks HTTPS transport' >&2
            exit 1
        else
            WHP_GIT_LOCAL="$WHP_LATE_GIT"
            export WHP_GIT_LOCAL
        fi
        if [ -n "$WHP_LATE_GIT_GETTEXT" ]; then
            WHP_GIT_LOCALIZED_PREFIX="$WHP_LATE_GIT_PREFIX"
            WHP_GIT_LOCALIZED="$WHP_LATE_GIT"
            export WHP_GIT_LOCALIZED_PREFIX WHP_GIT_LOCALIZED
        else
            WHP_GIT_BOOTSTRAP_PREFIX="$WHP_LATE_GIT_PREFIX"
            export WHP_GIT_BOOTSTRAP_PREFIX
        fi
        printf 'QEMU managed Git after LLVM/gettext: %s\n' "$WHP_LATE_GIT" >&2
    elif [ "$BOOTSTRAP_GIT" = 1 ]; then
        printf '%s\n' 'error: managed Git build failed' >&2
        exit 1
    else
        printf '%s\n' 'warning: managed Git unavailable; retaining validated Git' >&2
    fi
    unset WHP_LATE_GIT_MODE WHP_LATE_GIT_CC WHP_LATE_GIT_LINKER \
        WHP_LATE_GIT_GETTEXT WHP_LATE_GIT_PREFIX WHP_LATE_GIT_EXEC WHP_LATE_GIT
fi
unset WHP_GIT_DEFERRED


if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then
    # These libraries are linked into QEMU itself. Stage them only after
    # compiler promotion, Libtool's tool handoff and archive revalidation.
    whp_prepare_qemu_host_libraries
fi

BOOTSTRAP_LIBISOFS=${BOOTSTRAP_LIBISOFS:-auto}
BOOTSTRAP_LIBISOFS=$(whp_normalize_auto_switch BOOTSTRAP_LIBISOFS "$BOOTSTRAP_LIBISOFS") || exit 1
export BOOTSTRAP_LIBISOFS

# This prefix is an output of the current bootstrap, not a caller override.
# An inherited private prefix can belong to a different build directory.
# Leave shared runtime prefixes alone: they can also carry SDL and GLib.
if [ -n "${WHP_LIBISOFS_PREFIX:-}" ] && [ -n "${PKG_CONFIG_PATH:-}" ]; then
    PKG_CONFIG_PATH=$("$PYTHON" -c '
import os, sys
from pathlib import Path

inherited, build, install_prefix, managed_runtime = sys.argv[1:]
prefix = Path(inherited).resolve()
current = (Path(build) / "deps/libisofs").resolve()
search = os.environ.get("PKG_CONFIG_PATH", "")
if managed_runtime == "1" and install_prefix and prefix == Path(install_prefix).resolve():
    print(search)
    sys.exit(0)

# Prove ownership before removing search paths from a different build.
# Shared installs have INSTALL_PREFIX in the same bootstrap marker.
try:
    with (prefix / ".whp-libisofs-bootstrap").open("rb") as marker:
        shared = any(line.startswith(b"INSTALL_PREFIX=") for line in marker)
        private_layout = Path(os.path.normpath(inherited)).parts[-2:] == ("deps", "libisofs")
        private = not shared and private_layout
except FileNotFoundError:
    private = prefix == current
except OSError:
    private = False

if private:
    owned = {os.path.realpath(prefix / d / "pkgconfig")
             for d in ("lib", "lib64", "libdata", "share")}
    search = os.pathsep.join(p for p in search.split(os.pathsep)
                             if p and os.path.realpath(p) not in owned)
print(search)
' "$WHP_LIBISOFS_PREFIX" "$BUILD_DIR" "${PREFIX:-}" "${WHP_BOOTSTRAP_RUNTIME_PREFIX:-0}") || exit 1
    export PKG_CONFIG_PATH
fi
WHP_LIBISOFS_PREFIX=
export WHP_LIBISOFS_PREFIX

if [ "${WHP_SHELL_PROBE_ONLY:-0}" = 1 ]; then
    printf 'WHP orchestration shell: %s\n' "$WHP_BUILD_FRONTEND_KIND"
    whp_exec_bash -c '
        printf "WHP build shell: %s\n" "$BASH_VERSION"
        printf "CONFIG_SHELL: %s\n" "$CONFIG_SHELL"
        case ":${SHELLOPTS:-}:" in
            *:posix:*) printf "error: Bash POSIX mode is active\n" >&2; exit 1 ;;
        esac
    '
fi

# macOS keeps its stricter SDK/compiler adapter when Bash is available. The
# portable core remains available with WHP_BUILD_SHELL=portable,
# WHP_FORCE_PORTABLE_CORE=1, or no usable Bash backend.
if [ "$WHP_HOST_OS" = macos ] &&
   [ "${WHP_SKIP_MACOS_WRAPPER:-0}" != 1 ]; then
    case "$WHP_BUILD_FRONTEND_KIND" in
        zsh)
            whp_exec_zsh_posix "$SOURCE_DIR/scripts/macos-builder.sh" "$@"
            ;;
        bash)
            whp_exec_posix "$SOURCE_DIR/scripts/macos-builder.sh" "$@"
            ;;
    esac
fi

# Terminal POSIX launcher handoff; builder.sh selects Bash for builder.bash.
whp_exec_posix "$SOURCE_DIR/builder.sh" "$@"
