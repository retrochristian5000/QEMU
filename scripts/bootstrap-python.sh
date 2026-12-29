#!/bin/sh
set -eu

# build.sh captures stdout to obtain exactly one value: the interpreter path.
# Send bootstrap chatter to stderr and reserve fd 3 for the final path.
exec 3>&1
exec 1>&2

case "$0" in
    */*) whp_entry_dir=${0%/*}; [ -n "$whp_entry_dir" ] || whp_entry_dir=/ ;;
    *) whp_entry_dir=. ;;
esac
SCRIPT_DIR=$(CDPATH= cd -- "$whp_entry_dir" && pwd)
unset whp_entry_dir
SOURCE_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
. "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
whp_select_seed_directory "$SOURCE_DIR" || exit 1
PYTHON_SUBMODULE_PATH=${WHP_PYTHON_SUBMODULE_PATH:-toolchains/python-runtime}
PYTHON_SOURCE_DIR="$SOURCE_DIR/$PYTHON_SUBMODULE_PATH"
PYTHON_BOOTSTRAP_SCHEMA=12
JOBS=${JOBS:-}
if [ -n "${SED:-}" ] && [ -z "${WHP_SED_SEED:-}" ]; then
    WHP_SED_SEED=$SED
    export WHP_SED_SEED
fi
SED="$SEEDS_DIR/sed.sh"
export SED
cleanup_path=
lock_dir=

# This interpreter is a host prerequisite, not a QEMU target object. Never let
# target/guest flags or cross-binutils choices leak into CPython's host build.
unset CC CXX CPP CCC AR AS LD NM RANLIB STRIP
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS CONFIG_SITE
unset CFLAGS_NODIST LDFLAGS_NODIST EXTRA_CFLAGS OPT ARCHFLAGS
unset PYTHONHOME PYTHONPATH
# CPython is configured before managed Bash exists. Its Autoconf script is
# POSIX; never inherit the later QEMU/guest shell or an interactive Zsh.
CONFIG_SHELL=/bin/sh
export CONFIG_SHELL
unset BASH_ENV ENV POSIXLY_CORRECT
# Configure may invoke Make itself; isolate it before any host tool runs.
# MAKEFILES can preload unrelated recipes; MAKE_COMMAND can redirect submakes.
unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKELEVEL MAKEFILES MAKE_COMMAND

cleanup()
{
    if [ -n "$cleanup_path" ]; then
        rm -rf "$cleanup_path" || printf 'warning: failed to clean Python staging path: %s\n' "$cleanup_path" >&2
    fi
    if [ -n "$lock_dir" ]; then
        rmdir "$lock_dir" || printf 'warning: failed to release Python bootstrap lock: %s\n' "$lock_dir" >&2
    fi
}
trap cleanup 0
whp_install_interrupt_traps

fail()
{
    printf 'error: %s\n' "$*" >&2
    exit 1
}

require_tool()
{
    command -v "$1" >/dev/null 2>&1 ||
        fail "bundled Python bootstrap dependency not found: $1"
}

resolve_bootstrap_make()
{
    requested_make=${MAKE_CMD:-${MAKE:-}}
    if [ -n "$requested_make" ]; then
        case "$requested_make" in
            *[[:space:]]*)
                fail "MAKE_CMD/MAKE must name one GNU Make executable: $requested_make"
                ;;
            */*) bootstrap_make=$requested_make ;;
            *) bootstrap_make=$(command -v "$requested_make" 2>/dev/null || true) ;;
        esac
    else
        bootstrap_make=$(command -v gmake 2>/dev/null || command -v make 2>/dev/null || true)
    fi

    [ -n "$bootstrap_make" ] && [ -x "$bootstrap_make" ] ||
        fail "GNU Make is required to bootstrap bundled Python; set MAKE_CMD or MAKE"
    # Resolve relative selections before configure or Make changes directory.
    case "$bootstrap_make" in
        /*) ;;
        */*) bootstrap_make=$(CDPATH= cd -- "${bootstrap_make%/*}" && pwd -P)/${bootstrap_make##*/} ;;
        *) bootstrap_make=$(pwd -P)/$bootstrap_make ;;
    esac
    case "$bootstrap_make" in
        *[[:space:]]*) fail "GNU Make executable path contains whitespace: $bootstrap_make" ;;
    esac

    make_version=$("$bootstrap_make" --version 2>/dev/null | "$SED" -n '1p')
    case "$make_version" in
        GNU\ Make\ *) ;;
        *) fail "Python bootstrap requires GNU Make, not: ${make_version:-$bootstrap_make}" ;;
    esac
    printf '%s\n' "$bootstrap_make"
}

python_from_prefix()
{
    prefix=$1
    for candidate in \
        "$prefix/bin/python3" \
        "$prefix/bin/python3.exe" \
        "$prefix/python.exe"; do
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

python_core_usable()
{
    candidate=$1
    expected_prefix=$2
    [ -n "$candidate" ] || return 1
    "$candidate" -I -B -c '
from pathlib import Path
import ensurepip
import sys
import tomllib
import venv
import zlib
if zlib.decompress(zlib.compress(b"whp-python-runtime")) != b"whp-python-runtime":
    raise SystemExit(1)
if sys.version_info < (3, 11):
    raise SystemExit(1)
if Path(sys.prefix).resolve() != Path(sys.argv[1]).resolve():
    raise SystemExit(1)
' "$expected_prefix" >/dev/null 2>&1 || return 1
    if [ "$python_darwin_arch" != native ]; then
        # Check the executable and installed extension images before reuse.
        # A successful compiler invocation alone does not prove the ABI.
        "$candidate" -I -B -c '
import ctypes
import pathlib
import struct
import sys
import sysconfig

expected = 2 if sys.argv[1] == "arm64e" else 0
paths = [pathlib.Path(sys.executable)]
paths.extend(pathlib.Path(sysconfig.get_config_var("DESTSHARED")).glob("*.so"))
for path in paths:
    with path.open("rb") as image:
        magic, cpu, subtype = struct.unpack("<III", image.read(12))
    if magic != 0xfeedfacf or cpu != 0x0100000c or (subtype & 0xffffff) != expected:
        raise SystemExit(f"unexpected Mach-O ABI: {path}")

# Exercise an indirect call through the installed libffi closure path.
callback = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int)(lambda value: value + 1)
if callback(41) != 42:
    raise SystemExit("ctypes callback ABI check failed")
' "$python_darwin_arch" || return 1
    fi
    if [ -n "${python_libffi_identity:-}" ]; then
        "$candidate" -I -B -c '
import ctypes
callback = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int)(lambda n: n + 1)
assert callback(41) == 42
' || return 1
    fi
    case "$python_readline" in
        readline|editline|no)
            if "$candidate" -I -B -X faulthandler \
                "$SOURCE_DIR/scripts/whp-build/python-readline-check.py" "$python_readline"; then
                :
            else
                status=$?
                printf 'error: Python readline check failed: expected=%s interpreter=%s exit=%s\n' \
                    "$python_readline" "$candidate" "$status" >&2
                return 1
            fi ;;
    esac
    if [ "${python_sqlite3:-auto}" = no ]; then
        "$candidate" -I -B -c 'import importlib.util; assert importlib.util.find_spec("_sqlite3") is None' || return 1
    fi
    if [ "$python_dbm" = no ]; then
        "$candidate" -I -B -c 'import importlib.util; assert all(importlib.util.find_spec(name) is None for name in ("_dbm", "_gdbm"))' ||
            return 1
    fi
    if [ "$python_curses" = no ]; then
        "$candidate" -I -B -c 'import importlib.util; assert all(importlib.util.find_spec(name) is None for name in ("_curses", "_curses_panel"))' || return 1
    elif [ "$python_curses" != auto ]; then
        "$candidate" -I -B -c 'import curses' || return 1
    fi
    if [ "$python_tcltk" = no ]; then
        "$candidate" -I -B -c 'import importlib.util; assert importlib.util.find_spec("_tkinter") is None' || return 1
    fi
    case "$python_zstd" in
        yes)
            "$candidate" -I -B -c '
from compression import zstd
data = b"whp-python-zstd"
if zstd.decompress(zstd.compress(data)) != data:
    raise SystemExit("zstd round trip failed")
' || return 1 ;;
        no)
            "$candidate" -I -B -c '
import importlib.util
if importlib.util.find_spec("_zstd") is not None:
    raise SystemExit("zstd unexpectedly enabled")
' || return 1 ;;
    esac
    if [ "$python_allocator" = mimalloc ]; then
        # Isolated mode verifies the compiled default, not PYTHONMALLOC.
        allocator_stats=$("$candidate" -I -B -c 'import sys; sys._debugmallocstats()' 2>&1) || return 1
        case "$allocator_stats" in
            *'Bytes Committed:'*) ;;
            *) return 1 ;;
        esac
    fi
}

pip_usable()
{
    candidate=$1
    [ -n "$candidate" ] || return 1
    /bin/sh "$SEEDS_DIR/pip.sh" --python "$candidate" --check >/dev/null 2>&1
}

ensure_pip()
{
    candidate=$1
    if pip_usable "$candidate"; then
        return 0
    fi

    printf 'Repairing pip in bundled WHP Python: %s\n' "$candidate" >&2
    pip_scripts_dir=$(
        "$candidate" -I -B -c 'import sysconfig; print(sysconfig.get_path("scripts"))' \
            2>/dev/null
    ) || return 1
    [ -n "$pip_scripts_dir" ] || return 1

    # ensurepip ultimately invokes pip, whose script-location warning is useful
    # when the runtime is actually misconfigured. Put the runtime's own scripts
    # directory on PATH rather than suppressing that warning globally.
    PATH="$pip_scripts_dir${PATH:+:$PATH}" \
        "$candidate" -I -m ensurepip --upgrade --default-pip >/dev/null || return 1
    pip_usable "$candidate"
}

# Bundled Python needs Git before managed Git exists. Use the selected host
# seed, not an unrelated PATH lookup, and preserve standalone invocation.
if [ -n "${WHP_GIT_SEED:-}" ]; then
    bootstrap_git=$WHP_GIT_SEED
    bootstrap_git_version=$("$bootstrap_git" --version 2>/dev/null) ||
        fail "selected Git seed cannot execute: $bootstrap_git"
    case "$bootstrap_git_version" in
        'git version '*) ;;
        *) fail "selected Git seed is not Git: $bootstrap_git" ;;
    esac
else
    bootstrap_git=$("$SEEDS_DIR/git.sh" --print-seed) ||
        fail 'no usable host Git seed is available for the Python bootstrap'
fi
unset bootstrap_git_version

require_tool "$SED"
require_tool mkdir
require_tool rmdir
require_tool rm
require_tool mv
require_tool uname
require_tool cat

host_kernel=$(uname -s 2>/dev/null || printf unknown)
host_arch_raw=$(uname -m 2>/dev/null || printf unknown)
case "$host_arch_raw" in
    x86_64|amd64) host_arch=x86_64 ;;
    arm64|aarch64) host_arch=arm64 ;;
    i?86) host_arch=x86 ;;
    *) host_arch=$host_arch_raw ;;
esac
case "$host_kernel" in
    MINGW*|MSYS*) build_mode=pcbuild ;;
    *) build_mode=posix ;;
esac

# Limit bootstrap work independently of the main QEMU build. Auto is
# conservative: preserve serial operation without JOBS, otherwise cap at 2.
resolve_python_jobs()
{
    case "$1" in
        auto) printf '%s\n' "$2" ;;
        0*|*[!0-9]*|'') fail "$3 must be auto or a positive integer" ;;
        *) printf '%s\n' "$1" ;;
    esac
}

if [ "$build_mode" = posix ]; then
    case "$JOBS" in
        ''|1) python_auto_jobs=1 ;;
        0*|*[!0-9]*) fail "JOBS must be a positive integer when set: $JOBS" ;;
        *) python_auto_jobs=2 ;;
    esac
    python_jobs=$(resolve_python_jobs "${WHP_PYTHON_JOBS:-auto}" \
        "$python_auto_jobs" WHP_PYTHON_JOBS) || exit 1
    python_compileall_jobs=$(resolve_python_jobs "${WHP_PYTHON_COMPILEALL_JOBS:-auto}" \
        "$python_jobs" WHP_PYTHON_COMPILEALL_JOBS) || exit 1
else
    [ "${WHP_PYTHON_JOBS:-auto}" = auto ] &&
    [ "${WHP_PYTHON_COMPILEALL_JOBS:-auto}" = auto ] ||
        fail 'Explicit Python job limits currently require the POSIX bootstrap'
fi

# Do not infer the pointer-authentication ABI from the CPU family.
python_darwin_arch=${WHP_PYTHON_DARWIN_ARCH:-native}
case "$python_darwin_arch" in
    native) ;;
    arm64|arm64e)
        [ "$host_kernel" = Darwin ] ||
            fail 'WHP_PYTHON_DARWIN_ARCH requires macOS'
        case "$host_arch" in
            arm64|arm64e) ;;
            *) fail 'WHP_PYTHON_DARWIN_ARCH requires an Apple Silicon host' ;;
        esac ;;
    *) fail 'WHP_PYTHON_DARWIN_ARCH must be native, arm64, or arm64e' ;;
esac

host_kernel_tag=$(printf '%s' "$host_kernel" | "$SED" 's/[^A-Za-z0-9_.-]/-/g')
host_arch_tag=$(printf '%s' "$host_arch" | "$SED" 's/[^A-Za-z0-9_.-]/-/g')
host_tag="$host_kernel_tag-$host_arch_tag"
if [ "$python_darwin_arch" != native ]; then
    host_tag="$host_tag-$python_darwin_arch"
fi

if [ -n "${WHP_PYTHON_BOOTSTRAP_DIR:-}" ]; then
    TOOLCHAIN_DIR=$WHP_PYTHON_BOOTSTRAP_DIR
elif [ -n "${XDG_CACHE_HOME:-}" ]; then
    TOOLCHAIN_DIR="$XDG_CACHE_HOME/whp-qemu/python-$host_tag"
elif [ -n "${HOME:-}" ]; then
    case "$host_kernel" in
        Darwin) TOOLCHAIN_DIR="$HOME/Library/Caches/whp-qemu/python-$host_tag" ;;
        *) TOOLCHAIN_DIR="$HOME/.cache/whp-qemu/python-$host_tag" ;;
    esac
else
    TOOLCHAIN_DIR="$SOURCE_DIR/build/toolchains/python-runtime/$host_tag"
fi
case "$TOOLCHAIN_DIR" in
    /*) ;;
    *) fail "bundled Python cache path must be absolute: $TOOLCHAIN_DIR" ;;
esac
WORK_DIR=${WHP_PYTHON_BOOTSTRAP_WORK_DIR:-"${TOOLCHAIN_DIR}.work"}
# Custom work directories retain their existing one-shot behavior. The
# default directory is protected by the same lock as its installed prefix.
python_retain_build=0
if [ "$build_mode" = posix ] && [ -z "${WHP_PYTHON_BOOTSTRAP_WORK_DIR:-}" ]; then
    python_retain_build=1
fi
python_clean=${WHP_PYTHON_BOOTSTRAP_CLEAN:-0}
case "$python_clean" in
    0|1) ;;
    *) fail 'WHP_PYTHON_BOOTSTRAP_CLEAN must be 0 or 1' ;;
esac
marker="$TOOLCHAIN_DIR/.whp-python-runtime"

# The QEMU gitlink is the ancestry baseline. `branch = main` in .gitmodules
# does not authorize a forced checkout; compatible newer commits are retained
# and the effective source HEAD determines the Python cache identity.
gitlink=$("$bootstrap_git" -C "$SOURCE_DIR" ls-tree HEAD -- "$PYTHON_SUBMODULE_PATH") ||
    fail "selected Git seed could not read Python runtime gitlink: $PYTHON_SUBMODULE_PATH"
set -- $gitlink
[ "$#" -ge 3 ] || fail "Python runtime gitlink is missing: $PYTHON_SUBMODULE_PATH"
[ "$1" = 160000 ] || fail "Python runtime path is not a gitlink: $PYTHON_SUBMODULE_PATH"
[ "$2" = commit ] || fail "Python runtime gitlink has unexpected type: $2"
python_revision=$3

# Validate initialized sources before computing the persistent cache identity.
# The effective source revision may be a descendant of the recorded gitlink.
if [ -e "$PYTHON_SOURCE_DIR/.git" ]; then
    whp_git_submodule_prepare "$SOURCE_DIR" "$PYTHON_SUBMODULE_PATH" "$bootstrap_git" ||
        fail "Python submodule cannot be safely reconciled"
    python_revision=$("$bootstrap_git" -C "$PYTHON_SOURCE_DIR" rev-parse HEAD) ||
        fail "Python submodule is not a valid Git checkout"
fi

# Resolve the host compiler policy before checking the cache so a compiler
# upgrade or an explicit compiler change cannot silently reuse an older runtime.
case "$build_mode" in
    posix)
        if [ -n "${WHP_PYTHON_BOOTSTRAP_CC:-}" ]; then
            bootstrap_cc=$WHP_PYTHON_BOOTSTRAP_CC
        elif [ -n "${CC_FOR_BUILD:-}" ]; then
            bootstrap_cc=$CC_FOR_BUILD
        elif [ -x "$SEEDS_DIR/cc.sh" ]; then
            bootstrap_cc=$("$SEEDS_DIR/cc.sh" --print-cc 2>/dev/null || true)
        else
            bootstrap_cc=
        fi
        [ -n "$bootstrap_cc" ] || fail 'a host C compiler is required to bootstrap bundled Python'
        command -v "$bootstrap_cc" >/dev/null 2>&1 || [ -x "$bootstrap_cc" ] ||
            fail "bundled Python host C compiler is not executable: $bootstrap_cc"
        bootstrap_cc_version=$("$bootstrap_cc" --version 2>&1 | "$SED" -n '1p')
        [ -n "$bootstrap_cc_version" ] ||
            fail "could not identify bundled Python host C compiler: $bootstrap_cc"
        ;;
    pcbuild)
        # PCbuild owns Visual Studio discovery. Record that policy boundary plus
        # the architecture; the source revision and platform remain separately
        # represented in the marker.
        bootstrap_cc=PCbuild
        bootstrap_cc_version="PCbuild-default-$host_arch"
        ;;
    *) fail "unsupported bundled Python build mode: $build_mode" ;;
esac

# The SDK is a cache input, not just a cache-miss build prerequisite.
if [ "$host_kernel" = Darwin ] && [ "$build_mode" = posix ]; then
    . "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    whp_apple_pin_sdk ||
        fail "cannot select a consistent native macOS SDK for Python bootstrap"
    whp_apple_require_current_sdk "$SDKROOT" ||
        fail "bundled Python SDK does not match the selected developer tools"
fi

if [ "$python_darwin_arch" != native ]; then
    # Check the actual host compiler target, not its executable name.
    abi_macros=$("$bootstrap_cc" -arch "$python_darwin_arch" \
        -isysroot "$SDKROOT" -dM -E -x c - </dev/null) ||
        fail "host compiler cannot target $python_darwin_arch"
    . "$SOURCE_DIR/scripts/whp-build/python-darwin-abi.sh"
    abi_problem=$(whp_python_check_darwin_abi "$python_darwin_arch" "$abi_macros") ||
        fail "$abi_problem"
fi

# Keep allocator selection local to the bundled interpreter.
python_allocator=${WHP_PYTHON_ALLOCATOR:-default}
case "$python_allocator" in
    default) ;;
    mimalloc) [ "$build_mode" = posix ] ||
        fail 'WHP_PYTHON_ALLOCATOR=mimalloc requires the POSIX bootstrap' ;;
    *) fail 'WHP_PYTHON_ALLOCATOR must be default or mimalloc' ;;
esac

# The host-tool runtime does not need CPython's regression suite on Darwin.
python_test_modules=${WHP_PYTHON_TEST_MODULES:-auto}
case "$python_test_modules" in
    auto) if [ "$host_kernel" = Darwin ] && [ "$build_mode" = posix ]; then
              python_test_modules=0
          else
              python_test_modules=1
          fi ;;
    y) python_test_modules=1 ;;
    n) python_test_modules=0 ;;
    0|1) ;;
    *) fail 'WHP_PYTHON_TEST_MODULES must be auto, 0, or 1' ;;
esac
if [ "$build_mode" != posix ] && [ "$python_test_modules" = 0 ]; then
    fail 'WHP_PYTHON_TEST_MODULES=0 is supported only by the POSIX bootstrap'
fi

# An explicit installed Readline prefix belongs to the host interpreter only.
# Do not modify global pkg-config or linker search paths.
. "$SOURCE_DIR/scripts/whp-build/python-optional.sh"
whp_python_optional_policy
python_readline_prefix=${WHP_PYTHON_READLINE_PREFIX:-}
if [ "$build_mode" != posix ] && { [ "$python_readline" != default ] ||
    [ -n "$python_readline_prefix" ]; }; then
    fail 'explicit Readline selection requires the POSIX Python bootstrap'
fi
if [ -n "$python_readline_prefix" ]; then
    case "$python_readline" in
        default|readline) python_readline=readline ;;
        *) fail 'a Readline prefix requires the readline provider' ;;
    esac
    case "$host_kernel" in
        Darwin|Linux) ;;
        *) fail 'explicit Readline prefix is supported on Darwin and Linux' ;;
    esac
    # Autoconf expands these flag lists as shell words, not argv arrays.
    case "$python_readline_prefix" in
        /*) ;;
        *) fail 'WHP_PYTHON_READLINE_PREFIX must be absolute' ;;
    esac
    case "$python_readline_prefix" in
        *[!a-zA-Z0-9_./+-]*) fail 'Readline prefix contains unsupported flag characters' ;;
    esac
    python_readline_prefix=$(CDPATH= cd -- "$python_readline_prefix" && pwd -P) ||
        fail 'Readline prefix does not exist'
    case "$python_readline_prefix" in
        *[!a-zA-Z0-9_./+-]*) fail 'resolved Readline prefix contains unsupported flag characters' ;;
    esac
    [ -r "$python_readline_prefix/include/readline/readline.h" ] &&
        [ -r "$python_readline_prefix/include/readline/history.h" ] ||
        fail 'Readline prefix lacks installed headers'
    case "$host_kernel" in
        Darwin) readline_shared=libreadline.dylib ;;
        Linux) readline_shared=libreadline.so ;;
    esac
    [ -f "$python_readline_prefix/lib/$readline_shared" ] ||
        fail 'Readline prefix lacks the shared library'
    if [ "${LIBREADLINE_CFLAGS+x}" = x ] || [ "${LIBREADLINE_LIBS+x}" = x ]; then
        fail 'select a Readline prefix or LIBREADLINE_CFLAGS/LIBREADLINE_LIBS, not both'
    fi
    LIBREADLINE_CFLAGS="-I$python_readline_prefix/include"
    LIBREADLINE_LIBS="$python_readline_prefix/lib/$readline_shared -Wl,-rpath,$python_readline_prefix/lib"
    export LIBREADLINE_CFLAGS LIBREADLINE_LIBS
fi

# Resolve native configure tools before computing the installed cache identity.
# Do not require a package manager or a C++ compiler for a C-only host build.
python_configure_seeds()
{
    SED=$(SED= /bin/sh "$SEEDS_DIR/sed.sh" --print-seed) ||
        fail 'native sed seed unavailable for bundled Python'
    GREP=$(/bin/sh "$SEEDS_DIR/grep.sh" --print-seed) ||
        fail 'native grep seed unavailable for bundled Python'
    INSTALL=$(/bin/sh "$SEEDS_DIR/install.sh" --print-seed) ||
        fail 'native install seed unavailable for bundled Python'
    export SED GREP INSTALL

    # The interpreter may select a different C driver from QEMU itself.
    # Derive CPP from that driver, not an inherited target CPP.
    python_cpp=$(WHP_CPP_SEED="$bootstrap_cc" /bin/sh "$SEEDS_DIR/cpp.sh" --print-seed) ||
        fail 'native C preprocessor unavailable for bundled Python'
    CPP="$python_cpp -E"
    if [ "$python_darwin_arch" != native ]; then
        CPP="$CPP -arch $python_darwin_arch"
    fi
    export CPP

    if CXX=$(WHP_CC_SEED="$bootstrap_cc" CC_FOR_BUILD="$bootstrap_cc" \
        /bin/sh "$SEEDS_DIR/cxx.sh" --print-cxx); then
        export CXX
    elif [ -n "${WHP_CXX_SEED:-}${CXX_FOR_BUILD:-}" ]; then
        fail 'explicit native C++ seed unavailable for bundled Python'
    else
        # CPython can build without C++; retain its optional discovery.
        unset CXX
    fi

    # Native overrides take precedence over generic Autoconf inputs.
    # Explicit empty native search paths are significant.
    if [ -n "${WHP_PKG_CONFIG_SEED:-}${PKG_CONFIG_FOR_BUILD:-}" ]; then
        unset PKG_CONFIG
    fi
    for key in PATH LIBDIR SYSROOT_DIR; do
        eval 'present=${PKG_CONFIG_'"$key"'_FOR_BUILD+x}'
        if [ "$present" = x ]; then
            eval 'PKG_CONFIG_'"$key"'=$PKG_CONFIG_'"$key"'_FOR_BUILD'
            export "PKG_CONFIG_$key"
        fi
    done
    python_pkg_config_mode=check
    if selected_pkg_config=$(/bin/sh "$SEEDS_DIR/pkg-config.sh" --print-seed 2>/dev/null); then
        WHP_PKG_CONFIG_SEED="$selected_pkg_config" \
            /bin/sh "$SEEDS_DIR/pkg-config.sh" --check >/dev/null ||
            fail 'native pkg-config metadata probe failed for bundled Python'
        PKG_CONFIG=$selected_pkg_config
        export PKG_CONFIG
        printf 'WHP Python pkg-config seed: %s\n' "$PKG_CONFIG" >&2
    elif [ -n "${WHP_PKG_CONFIG_SEED:-}${PKG_CONFIG_FOR_BUILD:-}${PKG_CONFIG:-}" ]; then
        fail 'explicit pkg-config seed unavailable for bundled Python'
    else
        unset PKG_CONFIG
        python_pkg_config_mode=no
    fi
}

if [ "$build_mode" = posix ]; then
    . "$SOURCE_DIR/scripts/whp-build/python-homebrew.sh"
    whp_python_homebrew_prepare
    python_configure_seeds
fi

. "$SOURCE_DIR/scripts/whp-build/python-libffi.sh"
whp_python_libffi_prepare

# Record explicit native library-provider inputs without probing or downloading
# optional libraries. Preserve the distinction between unset and empty values.
python_library_inputs()
{
    for key in CPP CXX GREP SED INSTALL PKG_CONFIG PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR \
        PKG_CONFIG_ALLOW_SYSTEM_CFLAGS PKG_CONFIG_ALLOW_SYSTEM_LIBS \
        CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH LIBRARY_PATH \
        LIBFFI_CFLAGS LIBFFI_LIBS ZLIB_CFLAGS ZLIB_LIBS \
        LIBSQLITE3_CFLAGS LIBSQLITE3_LIBS LIBMPDEC_CFLAGS LIBMPDEC_LIBS \
        LIBEXPAT_CFLAGS LIBEXPAT_LDFLAGS LIBUUID_CFLAGS LIBUUID_LIBS \
        BZIP2_CFLAGS BZIP2_LIBS LIBLZMA_CFLAGS LIBLZMA_LIBS LIBZSTD_CFLAGS LIBZSTD_LIBS \
        LIBREADLINE_CFLAGS LIBREADLINE_LIBS LIBEDIT_CFLAGS LIBEDIT_LIBS \
        CURSES_CFLAGS CURSES_LIBS PANEL_CFLAGS PANEL_LIBS \
        GDBM_CFLAGS GDBM_LIBS TCLTK_CFLAGS TCLTK_LIBS X11_CFLAGS X11_LIBS; do
        eval 'value=${'"$key"'-}'
        eval 'present=${'"$key"'+set}'
        printf '%s=%s\n%s_PRESENT=%s\n' "$key" "$value" "$key" "$present"
    done
}

expected_config=$(cat <<EOF
HOST_KERNEL=$host_kernel
HOST_ARCH=$host_arch
BUILD_MODE=$build_mode
PYTHON_TEST_MODULES=$python_test_modules
PYTHON_ALLOCATOR=$python_allocator
PYTHON_READLINE=$python_readline
PYTHON_READLINE_PREFIX=$python_readline_prefix
PYTHON_DARWIN_ARCH=$python_darwin_arch
BOOTSTRAP_CC=$bootstrap_cc
BOOTSTRAP_CC_VERSION=$bootstrap_cc_version
PYTHON_PKG_CONFIG_MODE=${python_pkg_config_mode:-pcbuild}
CONFIG_SHELL=$CONFIG_SHELL
SDKROOT=${SDKROOT:-}
MACOS_SDK_VERSION=${MACOS_SDK_VERSION:-}
MACOS_SDK_VERSION_RAW=${MACOS_SDK_VERSION_RAW:-}
MACOS_SDK_BUILD_VERSION=${MACOS_SDK_BUILD_VERSION:-}
DEVELOPER_DIR=${DEVELOPER_DIR:-}
MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-}
$(python_library_inputs)
EOF
)
# Native terminal and GUI policy participates in runtime cache identity.
if [ "$python_curses" != auto ]; then
    expected_config=$(printf '%s\nPYTHON_CURSES=%s' "$expected_config" "$python_curses")
fi
if [ "$python_tcltk" != auto ]; then
    expected_config=$(printf '%s\nPYTHON_TCLTK=%s' "$expected_config" "$python_tcltk")
fi
# Explicit zstd selection belongs only to this native host interpreter.
if [ "$python_zstd" != auto ]; then
    expected_config=$(printf '%s\nPYTHON_ZSTD=%s' "$expected_config" "$python_zstd")
fi
# Include explicit SQLite selection in the native runtime cache identity.
if [ "$python_sqlite3" = no ]; then
    expected_config=$(printf '%s\nPYTHON_SQLITE3=no' "$expected_config")
fi
# Preserve existing cache identity when the native DBM default is selected.
if [ "$python_dbm" = no ]; then
    expected_config=$(printf '%s\nPYTHON_DBM=no' "$expected_config")
fi
if [ -n "$python_libffi_identity" ]; then
    expected_config=$(printf '%s\nPYTHON_LIBFFI_IDENTITY=%s' \
        "$expected_config" "$python_libffi_identity")
fi
# Preserve installed marker format: a launcher-only edit is not a reason
# to rebuild an otherwise healthy interpreter.
expected_marker=$(printf 'PYTHON_BOOTSTRAP_SCHEMA=%s\nPYTHON_GIT_COMMIT=%s\n%s\n' \
    "$PYTHON_BOOTSTRAP_SCHEMA" "$python_revision" "$expected_config")

# The prefix, work tree and rollback directory are shared across invocations.
# Fail closed on contention instead of deleting another bootstrap's staging
# tree or publishing a partially built Python. Never auto-remove a stale lock:
# first verify that the previous bootstrap is no longer running.
# TOOLCHAIN_DIR is checked as absolute above; its parent needs no dirname process.
parent_dir=${TOOLCHAIN_DIR%/*}
[ -n "$parent_dir" ] || parent_dir=/
mkdir -p "$parent_dir"
lock_candidate="$TOOLCHAIN_DIR.lock"
if ! mkdir "$lock_candidate" 2>/dev/null; then
    fail "bundled Python prefix is locked or inaccessible: $lock_candidate"
fi
lock_dir=$lock_candidate
unset lock_candidate

. "$SOURCE_DIR/scripts/whp-build/python-cache.sh"
cached_python=$(python_from_prefix "$TOOLCHAIN_DIR" 2>/dev/null || true)
if whp_python_cache_reuse; then
    printf 'Reused bundled WHP Python: %s\n' "$cached_python" >&2
    printf '%s\n' "$cached_python" >&3
    cleanup_path=
    exit 0
fi

# A cached interpreter needs no archive probe. On a cache miss, however,
# validate the native ar/ranlib pair before initializing Python sources:
# CPython's configure and Makefile must not rediscover target or mixed-family
# archive tools from PATH. Match the actual selected Python host compiler.
if [ "$build_mode" = posix ]; then
    # SDK selection was already admitted before the cache lookup.
    bootstrap_ar=$(WHP_CC_SEED="$bootstrap_cc" \
        /bin/sh "$SEEDS_DIR/ar.sh" --print-seed) ||
        fail "native ar seed unavailable for bundled Python"
    bootstrap_ranlib=$(WHP_CC_SEED="$bootstrap_cc" WHP_AR_SEED="$bootstrap_ar" \
        /bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed) ||
        fail "native ranlib seed unavailable for bundled Python"
    printf 'WHP Python native archive pair: ar=%s; ranlib=%s\n' \
        "$bootstrap_ar" "$bootstrap_ranlib" >&2
fi

# Cache miss: initialize missing source from the gitlink or preserve an
# existing verified descendant. Never select a moving remote branch.
whp_git_submodule_prepare "$SOURCE_DIR" "$PYTHON_SUBMODULE_PATH" "$bootstrap_git" || fail "Python submodule preparation failed"
actual_revision=$("$bootstrap_git" -C "$PYTHON_SOURCE_DIR" rev-parse HEAD) ||
    fail "selected Git seed could not read Python runtime HEAD"
[ "$actual_revision" = "$python_revision" ] ||
    fail "Python submodule revision mismatch: ${actual_revision:-<missing>} != $python_revision"

# A configured build tree is distinct from the published runtime. Reuse only
# a previously successful tree with the same native configuration and paths.
# Unrecognized source changes or missing Git history require a clean build.
python_reuse_build=0
python_changed_sources=
python_old_revision=
if [ "$python_retain_build" = 1 ]; then
    . "$SOURCE_DIR/scripts/whp-build/python-incremental.sh"
    expected_build_identity=$(printf '%s\n' 'PYTHON_BUILD_TREE_SCHEMA=1' \
        "PYTHON_BOOTSTRAP_SCHEMA=$PYTHON_BOOTSTRAP_SCHEMA" "$expected_config" \
        "SOURCE=$PYTHON_SOURCE_DIR" "PREFIX=$TOOLCHAIN_DIR" \
        "AR=$bootstrap_ar" "RANLIB=$bootstrap_ranlib")
    if [ "$python_clean" = 0 ] && [ ! -L "$WORK_DIR" ] &&
       [ ! -L "$WORK_DIR/build" ] && [ -f "$WORK_DIR/build/Makefile" ] &&
       [ -f "$WORK_DIR/build/config.status" ] &&
       [ -f "$WORK_DIR/.whp-build-identity" ] &&
       [ -f "$WORK_DIR/.whp-build-revision" ] &&
       [ "$(cat "$WORK_DIR/.whp-build-identity")" = "$expected_build_identity" ]; then
        python_old_revision=$(cat "$WORK_DIR/.whp-build-revision")
        if python_changed_sources=$(whp_python_incremental_sources "$bootstrap_git" \
            "$PYTHON_SOURCE_DIR" "$python_old_revision" "$python_revision"); then
            python_reuse_build=1
        fi
    fi
fi
if [ "$python_reuse_build" = 0 ]; then
    rm -rf "$WORK_DIR"
else
    printf 'Reusing configured WHP Python build tree: %s\n' "$WORK_DIR/build" >&2
fi
mkdir -p "$WORK_DIR"
# Never trust a tree left by an interrupted or unsuccessful native compile.
# Record success again before installation, which has its own failure path.
rm -f "$WORK_DIR/.whp-build-identity" "$WORK_DIR/.whp-build-revision"

case "$build_mode" in
    posix)
        bootstrap_make=$(resolve_bootstrap_make)
        # Bind recursive $(MAKE) and configure's Make probes to this provider.
        # An inherited MAKE must not override an explicit MAKE_CMD selection.
        MAKE=$bootstrap_make
        export MAKE
        printf 'WHP Python resource limits: native jobs=%s; bytecode jobs=%s\n' \
            "$python_jobs" "$python_compileall_jobs" >&2

        # Configure CPython for its final prefix and stage installation with
        # DESTDIR. Moving an interpreter configured for a temporary prefix can
        # leave sysconfig/install metadata referring to the discarded path.
        install_root="$WORK_DIR/install-root.$$"
        rm -rf "$install_root"
        mkdir -p "$install_root"
        staging_dir="$install_root$TOOLCHAIN_DIR"
        cleanup_path=$install_root
        build_dir="$WORK_DIR/build"
        mkdir -p "$build_dir"
        printf 'Bootstrapping WHP Python %s for %s with %s\n' \
            "$python_revision" "$host_tag" "$bootstrap_cc" >&2
        (
            cd "$build_dir"
            # Keep pip out of the DESTDIR phase. CPython's install target would
            # otherwise run ensurepip against the staged path and warn that the
            # generated pip3/pipX.Y launchers are not on PATH. The runtime is
            # atomically published below before ensure_pip() installs/validates
            # pip against its final prefix.
            AR=$bootstrap_ar
            RANLIB=$bootstrap_ranlib
            export AR RANLIB
            set -- --prefix="$TOOLCHAIN_DIR" --with-ensurepip=no \
                "--with-pkg-config=$python_pkg_config_mode"
            if [ "$python_readline" != default ]; then
                set -- "$@" "--with-readline=$python_readline"
            fi
            if [ "$python_curses" != auto ]; then
                set -- "$@" "--with-curses=$python_curses"
            fi
            if [ "$python_tcltk" != auto ]; then
                set -- "$@" "--with-tcltk=$python_tcltk"
            fi
            if [ "$python_zstd" != auto ]; then
                set -- "$@" "--with-zstd=$python_zstd"
            fi
            if [ "$python_sqlite3" = no ]; then
                set -- "$@" --without-sqlite3
            fi
            if [ "$python_dbm" = no ]; then
                set -- "$@" --with-dbmliborder=
            fi
            if [ "$python_test_modules" = 0 ]; then
                set -- "$@" --disable-test-modules
            fi
            if [ "$python_allocator" = mimalloc ]; then
                set -- "$@" --with-mimalloc --with-pymalloc
                CPPFLAGS=-DWHP_DEFAULT_MIMALLOC
                export CPPFLAGS
            fi
            if [ "$python_darwin_arch" != native ]; then
                CFLAGS="-arch $python_darwin_arch"
                LDFLAGS="-arch $python_darwin_arch"
                unset ARCHFLAGS
                export CFLAGS LDFLAGS
            fi
            if [ "$python_reuse_build" = 0 ]; then
                CC="$bootstrap_cc" whp_run_posix "$PYTHON_SOURCE_DIR/configure" "$@" ||
                    fail "Python configure failed; inspect $build_dir/config.log"
            elif [ "$python_old_revision" != "$python_revision" ]; then
                # Refresh CPython's embedded Git version even for Python-only edits.
                rm -f Modules/getbuildinfo.o
            fi
            # CPython records these values as CONFIGURE_*FLAGS in Makefile.
            # Leaving them exported would append the same values a second time.
            unset CFLAGS CPPFLAGS LDFLAGS
            set -- "-j$python_jobs"
            # GNU Make's -W handles source changes even with restored mtimes.
            # Use absolute names so VPATH still resolves relative prerequisites.
            while IFS= read -r changed_source; do
                [ -n "$changed_source" ] || continue
                set -- "$@" -W "$PYTHON_SOURCE_DIR/$changed_source"
            done <<EOF
$python_changed_sources
EOF
            "$bootstrap_make" "$@"
            whp_python_record_compiled_tree ||
                fail 'could not record successful Python native compilation'
            # Keep compiled objects, but stop before install retries failed modules.
            whp_python_check_install_ready ||
                fail 'Python extension validation failed; retained compiled objects where enabled'
            # CPython's compileall workers are independent of GNU Make.
            "$bootstrap_make" DESTDIR="$install_root" install \
                -j1 "COMPILEALL_OPTS=-j$python_compileall_jobs"
        )
        ;;

    pcbuild)
        require_tool cp
        require_tool cmd.exe
        staging_dir="${TOOLCHAIN_DIR}.new.$$"
        cleanup_path=$staging_dir
        rm -rf "$staging_dir"
        mkdir -p "$staging_dir"
        windows_source="$WORK_DIR/source"
        mkdir -p "$windows_source"
        cp -R "$PYTHON_SOURCE_DIR/." "$windows_source/"
        case "$host_arch" in
            x86_64)
                pc_platform=x64
                pc_dir=amd64
                layout_arch=amd64
                ;;
            x86)
                pc_platform=Win32
                pc_dir=win32
                layout_arch=win32
                ;;
            arm64)
                pc_platform=ARM64
                pc_dir=arm64
                layout_arch=arm64
                ;;
            *) fail "unsupported Windows bundled Python architecture: $host_arch" ;;
        esac
        printf 'Bootstrapping WHP Python %s for Windows %s via PCbuild\n' \
            "$python_revision" "$pc_platform" >&2
        (
            cd "$windows_source/PCbuild" || exit 1
            # MSYS path conversion otherwise rewrites cmd.exe's slash
            # switches (not paths). Scope the exclusion to this Windows
            # command, leaving the rest of the POSIX build environment intact.
            MSYS2_ARG_CONV_EXCL='*' MSYS_NO_PATHCONV=1 \
                cmd.exe /d /s /c "build.bat -p $pc_platform -q"
        )
        built_python="$windows_source/PCbuild/$pc_dir/python.exe"
        [ -x "$built_python" ] ||
            fail "PCbuild did not produce a Python executable: $built_python"
        "$built_python" "$windows_source/PC/layout" \
            --copy "$staging_dir" \
            --source "$windows_source" \
            --build "$windows_source/PCbuild/$pc_dir" \
            --arch "$layout_arch" \
            --preset-default \
            --include-venv \
            --include-pip
        ;;

    *) fail "unsupported bundled Python build mode: $build_mode" ;;
esac

staged_python=$(python_from_prefix "$staging_dir" 2>/dev/null || true)
# POSIX DESTDIR staging intentionally records the final prefix, so it cannot be
# semantically executed until published. Windows layout output is relocatable
# and can be checked before publication.
if [ "$build_mode" = pcbuild ]; then
    python_core_usable "$staged_python" "$staging_dir" ||
        fail 'staged bundled Python cannot satisfy QEMU Python requirements'
    ensure_pip "$staged_python" ||
        fail 'staged bundled Python could not bootstrap pip'
fi
printf '%s\n' "$expected_marker" > "$staging_dir/.whp-python-runtime"

old_dir="${TOOLCHAIN_DIR}.old.$$"
rm -rf "$old_dir"
if [ -e "$TOOLCHAIN_DIR" ]; then
    mv "$TOOLCHAIN_DIR" "$old_dir"
fi
if ! mv "$staging_dir" "$TOOLCHAIN_DIR"; then
    [ ! -e "$old_dir" ] || mv "$old_dir" "$TOOLCHAIN_DIR"
    exit 1
fi
# The staged prefix has moved; remove the remaining DESTDIR scaffolding.
if [ "$build_mode" = posix ]; then
    rm -rf "$install_root"
fi
cleanup_path=

rollback_published_runtime()
{
    failed_dir="${TOOLCHAIN_DIR}.failed.$$"
    rm -rf "$failed_dir"
    if [ -e "$TOOLCHAIN_DIR" ]; then
        mv "$TOOLCHAIN_DIR" "$failed_dir" || return 1
    fi
    if [ -e "$old_dir" ]; then
        if ! mv "$old_dir" "$TOOLCHAIN_DIR"; then
            [ ! -e "$failed_dir" ] || mv "$failed_dir" "$TOOLCHAIN_DIR"
            return 1
        fi
    fi
    rm -rf "$failed_dir" || return 1
    # A runtime health failure invalidates compiled objects. A pip-only
    # failure does not, provided the native tree was retained.
    if [ "${1:-discard}" != keep ] || [ "$python_retain_build" = 0 ]; then
        rm -rf "$WORK_DIR" || return 1
    fi
    return 0
}

installed_python=$(python_from_prefix "$TOOLCHAIN_DIR" 2>/dev/null || true)
if ! python_core_usable "$installed_python" "$TOOLCHAIN_DIR"; then
    rollback_published_runtime ||
        fail 'installed bundled Python failed health check and rollback failed'
    fail 'installed bundled Python failed its semantic health check'
fi
if ! ensure_pip "$installed_python"; then
    rollback_published_runtime keep ||
        fail 'installed bundled Python could not bootstrap pip and rollback failed'
    fail 'installed bundled Python could not bootstrap pip'
fi

rm -rf "$old_dir"
if [ "$python_retain_build" = 0 ]; then
    rm -rf "$WORK_DIR"
fi
printf 'WHP bundled Python ready: %s\n' "$installed_python" >&2
printf '%s\n' "$installed_python" >&3
