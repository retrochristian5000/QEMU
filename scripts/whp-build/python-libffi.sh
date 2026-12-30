# SPDX-License-Identifier: GPL-2.0-or-later
# Native libffi provider for the POSIX CPython bootstrap. No Python required.

whp_python_libffi_flags()
{
    libffi_prefix=$1
    case "$libffi_prefix" in /*) ;; *) fail 'libffi prefix must be absolute' ;; esac
    libffi_prefix=$(CDPATH= cd -- "$libffi_prefix" && pwd -P) ||
        fail 'libffi prefix does not exist'
    case "$libffi_prefix" in *[!a-zA-Z0-9_./+-]*) fail 'unsupported characters in libffi prefix' ;; esac
    [ -r "$libffi_prefix/include/ffi.h" ] &&
        [ -r "$libffi_prefix/include/ffitarget.h" ] &&
        [ -r "$libffi_prefix/lib/libffi.a" ] ||
        fail 'libffi prefix requires installed headers and lib/libffi.a'
    LIBFFI_CFLAGS="-I$libffi_prefix/include"
    LIBFFI_LIBS="$libffi_prefix/lib/libffi.a"
    export LIBFFI_CFLAGS LIBFFI_LIBS
    python_libffi_identity=$(
        "$bootstrap_git" hash-object -- "$libffi_prefix/include/ffi.h" \
            "$libffi_prefix/include/ffitarget.h" "$LIBFFI_LIBS"
    ) || fail 'cannot fingerprint native libffi'
    # Keep the cache marker on one line.
    python_libffi_identity=$(printf '%s' "$python_libffi_identity" | tr '\n' ':')
}

whp_python_libffi_probe()
(
    probe=$(mktemp -d "${TMPDIR:-/tmp}/whp-python-ffi.XXXXXXXX") || exit 1
    trap 'rm -rf -- "$probe"' 0
    trap 'exit 1' 1 2 3 15
    cat > "$probe/probe.c" <<'EOF'
#include <ffi.h>
static int answer(void) { return 42; }

static void add(ffi_cif *cif, void *result, void **args, void *data)
{
    (void)cif;
    *(ffi_arg *)result = *(int *)args[0] + *(int *)data;
}

int main(void)
{
    ffi_cif cif;
    ffi_arg result = 0;
    void *code = 0;
    if (ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 0, &ffi_type_sint, 0) != FFI_OK)
        return 1;
    ffi_call(&cif, FFI_FN(answer), &result, 0);
    if ((int)result != 42)
        return 2;
    ffi_cif callback_cif;
    ffi_type *callback_args[] = { &ffi_type_sint };
    if (ffi_prep_cif(&callback_cif, FFI_DEFAULT_ABI, 1,
                     &ffi_type_sint, callback_args) != FFI_OK)
        return 3;

    ffi_closure *closure = ffi_closure_alloc(sizeof(*closure), &code);
    if (!closure)
        return 4;

    int offset = 1;
    int status = 5;
    if (code && ffi_prep_closure_loc(closure, &callback_cif, add,
                                     &offset, code) == FFI_OK)
        status = ((int (*)(int))code)(41) == 42 ? 0 : 6;
    ffi_closure_free(closure);
    return status;
}
EOF
    set --
    if [ "$host_kernel" = Darwin ]; then
        set -- -isysroot "$SDKROOT"
    fi
    if [ "$python_darwin_arch" != native ]; then
        set -- "$@" -arch "$python_darwin_arch"
    fi
    "$bootstrap_cc" "$@" "$LIBFFI_CFLAGS" "$probe/probe.c" \
        "$LIBFFI_LIBS" -o "$probe/probe" &&
        "$probe/probe"
)

whp_python_libffi_build()
(
    set -e
    path=toolchains/libffi
    whp_git_submodule_prepare "$SOURCE_DIR" "$path" "$bootstrap_git" >&2 || exit 1
    revision=$("$bootstrap_git" -C "$SOURCE_DIR/$path" rev-parse HEAD) || exit 1
    cache_root="$TOOLCHAIN_DIR.libffi"
    case "$cache_root" in *[!a-zA-Z0-9_./+-]*) fail 'unsupported characters in libffi cache path' ;; esac
    key=$(printf '%s\n' schema=1 "$revision" "$bootstrap_cc" "$bootstrap_cc_version" \
        "${CXX:-}" "$host_kernel" "$host_arch" "$python_darwin_arch" "${SDKROOT:-}" \
        "${MACOS_SDK_BUILD_VERSION:-}" "${MACOSX_DEPLOYMENT_TARGET:-}" |
        "$bootstrap_git" hash-object --stdin) || exit 1
    prefix="$cache_root/$key"
    if [ -r "$prefix/.whp-libffi" ] && [ "$(cat "$prefix/.whp-libffi")" = "$revision" ]; then
        printf '%s\n' "$prefix"
        exit 0
    fi

    mkdir -p "$cache_root" || exit 1
    mkdir "$prefix.lock" || fail "libffi cache is locked: $prefix"
    work=
    trap 'if [ -n "$work" ]; then rm -rf -- "$work"; fi; rmdir "$prefix.lock"' 0
    trap 'exit 1' 1 2 3 15
    [ ! -e "$prefix" ] && [ ! -L "$prefix" ] ||
        fail "incomplete libffi cache must be inspected: $prefix"
    work=$(mktemp -d "$cache_root/.build.XXXXXXXX") || exit 1
    mkdir "$work/src" "$work/build" "$work/stage" || exit 1

    # A maintainer checkout has no configure. Use installed seed tools,
    # never the Python-dependent managed Autotools bootstrap.
    AUTOCONF=$(/bin/sh "$SEEDS_DIR/autoconf.sh" --print-autoconf) || exit 1
    AUTOM4TE=$(/bin/sh "$SEEDS_DIR/autoconf.sh" --print-autom4te) || exit 1
    AUTORECONF=$(WHP_AUTOCONF_SEED="$AUTOCONF" WHP_AUTOM4TE_SEED="$AUTOM4TE" \
        /bin/sh "$SEEDS_DIR/autoreconf.sh" --print-seed) || exit 1
    AUTOHEADER="${AUTOCONF%/*}/autoheader"
    [ -x "$AUTORECONF" ] && [ -x "$AUTOHEADER" ] ||
        fail 'libffi requires autoreconf and autoheader from the selected Autoconf'
    AUTOMAKE=$(/bin/sh "$SEEDS_DIR/automake.sh" --print-automake) || exit 1
    ACLOCAL=$(/bin/sh "$SEEDS_DIR/aclocal.sh" --print-seed) || exit 1
    M4=$(/bin/sh "$SEEDS_DIR/gnum4.sh" --print-seed) || exit 1
    LIBTOOLIZE=$(/bin/sh "$SEEDS_DIR/libtoolize.sh") || exit 1
    # Each configure must generate its own libtool for its compiler and ABI.
    unset LIBTOOL _lt_pkgdatadir LIBTOOLIZE_OPTIONS
    [ -n "${CXX:-}" ] || fail 'the libffi maintainer build requires a native C++ seed'
    make_cmd=$(resolve_bootstrap_make) || exit 1
    MAKE=$make_cmd
    export MAKE
    AR=$(WHP_CC_SEED="$bootstrap_cc" /bin/sh "$SEEDS_DIR/ar.sh" --print-seed) || exit 1
    RANLIB=$(WHP_CC_SEED="$bootstrap_cc" WHP_AR_SEED="$AR" \
        /bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed) || exit 1
    CC=$bootstrap_cc
    CFLAGS="-O2 -fPIC"
    LDFLAGS=
    if [ "$python_darwin_arch" != native ]; then
        CFLAGS="$CFLAGS -arch $python_darwin_arch"
        LDFLAGS="-arch $python_darwin_arch"
    fi
    CXXFLAGS=$CFLAGS
    export AUTOCONF AUTOM4TE AUTORECONF AUTOHEADER AUTOMAKE ACLOCAL M4 LIBTOOLIZE
    export CC CXX AR RANLIB CFLAGS CXXFLAGS LDFLAGS
    unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH LIBRARY_PATH

    "$bootstrap_git" -C "$SOURCE_DIR/$path" archive --format=tar \
        -o "$work/source.tar" "$revision" || exit 1
    tar -xf "$work/source.tar" -C "$work/src" || exit 1
    (
        cd "$work/src" && "$AUTORECONF" -fi
    ) >&2 || exit 1
    (
        cd "$work/build" || exit 1
        "$work/src/configure" --prefix="$prefix" --libdir="$prefix/lib" \
            --disable-shared --enable-static --with-pic --disable-docs \
            --disable-multi-os-directory || exit 1
        "$make_cmd" "-j$python_jobs" || exit 1
        "$make_cmd" -j1 DESTDIR="$work/stage" install
    ) >&2 || exit 1
    staged="$work/stage$prefix"
    whp_python_libffi_flags "$staged"
    whp_python_libffi_probe >&2 || fail 'built libffi failed native ABI probe'
    printf '%s\n' "$revision" > "$staged/.whp-libffi" || exit 1
    mv "$staged" "$prefix" || exit 1
    printf '%s\n' "$prefix"
)

whp_python_libffi_prepare()
{
    python_libffi_identity=
    case "${WHP_BOOTSTRAP_PYTHON_LIBFFI:-0}" in
        0|1) ;;
        *) fail 'WHP_BOOTSTRAP_PYTHON_LIBFFI must be 0 or 1' ;;
    esac
    selected_prefix=${WHP_PYTHON_LIBFFI_PREFIX:-}
    if [ "${WHP_BOOTSTRAP_PYTHON_LIBFFI:-0}" = 0 ] && [ -z "$selected_prefix" ]; then
        return 0
    fi
    [ "$build_mode" = posix ] ||
        fail 'explicit libffi provider requires the POSIX Python bootstrap'
    if [ "${LIBFFI_CFLAGS+x}" = x ] || [ "${LIBFFI_LIBS+x}" = x ]; then
        fail 'choose a libffi prefix or explicit LIBFFI flags, not both'
    fi
    if [ "${WHP_BOOTSTRAP_PYTHON_LIBFFI:-0}" = 1 ]; then
        [ -z "$selected_prefix" ] ||
            fail 'choose either managed libffi or an existing prefix'
        selected_prefix=$(whp_python_libffi_build) ||
            fail 'native libffi bootstrap failed; check installed Autotools seeds'
    fi
    whp_python_libffi_flags "$selected_prefix"
    whp_python_libffi_probe ||
        fail 'selected libffi failed native ABI probe'
    printf 'WHP Python libffi: %s\n' "$libffi_prefix" >&2
}
