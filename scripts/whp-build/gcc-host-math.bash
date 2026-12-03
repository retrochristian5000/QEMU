# Select native GMP/MPFR/MPC as a group. No target sysroot paths are used.
whp_gcc_math_probe()
(
    local dir versions
    local -a compiler cppflags cxxflags ldflags
    read -r -a compiler <<< "$TOOLCHAIN_HOST_CXX"
    read -r -a cppflags <<< "$TOOLCHAIN_HOST_CPPFLAGS"
    read -r -a cxxflags <<< "$TOOLCHAIN_HOST_CXXFLAGS"
    read -r -a ldflags <<< "$TOOLCHAIN_HOST_LDFLAGS"
    dir=$(mktemp -d "${TMPDIR:-/tmp}/whp-gcc-math.XXXXXXXX") || exit 1
    trap 'rm -rf "$dir"' EXIT
    cat > "$dir/probe.cc" <<'SOURCE'
#include <gmp.h>
#include <mpfr.h>
#include <mpc.h>
#include <stdio.h>
#if __GNU_MP_VERSION < 4 || (__GNU_MP_VERSION == 4 && (__GNU_MP_VERSION_MINOR < 2 || (__GNU_MP_VERSION_MINOR == 2 && __GNU_MP_VERSION_PATCHLEVEL < 3)))
#error GMP too old
#endif
#if MPFR_VERSION < MPFR_VERSION_NUM(3,1,0)
#error MPFR too old
#endif
#if MPC_VERSION < MPC_VERSION_NUM(0,8,0)
#error MPC too old
#endif
int main () {
    mpz_t z;
    mpfr_t r;
    mpc_t c;
    mpz_init_set_ui (z, 2);
    mpfr_init2 (r, 53);
    mpfr_set_z (r, z, MPFR_RNDN);
    mpc_init2 (c, 53);
    mpc_set_fr (c, r, MPC_RNDNN);
    mpc_cosh (c, c, MPC_RNDNN);
    printf ("GMP=%s MPFR=%s MPC=%s\n", gmp_version, mpfr_get_version (), mpc_get_version ());
    mpc_clear (c);
    mpfr_clear (r);
    mpz_clear (z);
    return 0;
}
SOURCE
    unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH
    unset COMPILER_PATH GCC_EXEC_PREFIX LIBRARY_PATH LD_LIBRARY_PATH
    unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH
    "${compiler[@]}" ${cppflags[@]+"${cppflags[@]}"} \
        ${cxxflags[@]+"${cxxflags[@]}"} "$@" "$dir/probe.cc" \
        ${ldflags[@]+"${ldflags[@]}"} -lmpc -lmpfr -lgmp -o "$dir/probe" || exit 1
    versions=$("$dir/probe") || exit 1
    printf '%s\n' "$versions"
)

whp_gcc_math_select()
{
    local mode="${POWERPC_GCC_MATH_MODE:-auto}"
    local prefix="${POWERPC_GCC_MATH_PREFIX:-}"
    local gmp_prefix mpfr_prefix mpc_prefix versions p
    gcc_math_kind=bundled
    gcc_math_identity=bundled
    gcc_math_args=()
    case "$mode" in
        auto|system) ;;
        bundled)
            [[ -z "$prefix" ]] || { printf 'error: bundled math conflicts with an explicit prefix\n' >&2; return 1; }
            return 0 ;;
        *) printf 'error: POWERPC_GCC_MATH_MODE must be auto, system or bundled\n' >&2; return 1 ;;
    esac
    if [[ -n "$prefix" ]]; then
        gmp_prefix="$prefix"; mpfr_prefix="$prefix"; mpc_prefix="$prefix"
    elif [[ "$(uname -s)" == Darwin ]] && command -v brew >/dev/null 2>&1; then
        gmp_prefix=$(brew --prefix gmp 2>/dev/null) || gmp_prefix=
        mpfr_prefix=$(brew --prefix mpfr 2>/dev/null) || mpfr_prefix=
        mpc_prefix=$(brew --prefix libmpc 2>/dev/null) || mpc_prefix=
    else
        gmp_prefix=; mpfr_prefix=; mpc_prefix=
    fi
    if [[ -n "$gmp_prefix" && -n "$mpfr_prefix" && -n "$mpc_prefix" ]]; then
        for p in "$gmp_prefix" "$mpfr_prefix" "$mpc_prefix"; do
            case "$p" in /*) ;; *) printf 'error: GCC math prefix must be absolute: %s\n' "$p" >&2; return 1 ;; esac
            case "$p" in *[' ':]* ) printf 'error: unsupported GCC math prefix: %s\n' "$p" >&2; return 1 ;; esac
        done
        if [[ -f "$gmp_prefix/include/gmp.h" && -f "$mpfr_prefix/include/mpfr.h" && -f "$mpc_prefix/include/mpc.h" ]] &&
           versions=$(whp_gcc_math_probe "-I$gmp_prefix/include" "-I$mpfr_prefix/include" "-I$mpc_prefix/include" \
               "-L$gmp_prefix/lib" "-L$mpfr_prefix/lib" "-L$mpc_prefix/lib" 2>/dev/null); then
            gcc_math_kind=system
            gcc_math_args=("--with-gmp=$gmp_prefix" "--with-mpfr=$mpfr_prefix" "--with-mpc=$mpc_prefix")
            gcc_math_identity="$versions; $gmp_prefix; $mpfr_prefix; $mpc_prefix"
            return 0
        fi
    fi
    if [[ -z "$prefix" ]] && versions=$(whp_gcc_math_probe 2>/dev/null); then
        gcc_math_kind=system
        gcc_math_identity="$versions; compiler-default"
        return 0
    fi
    if [[ "$mode" == system || -n "$prefix" ]]; then
        printf 'error: native GMP, MPFR and MPC headers/libraries failed the compile/link/run probe\n' >&2
        return 1
    fi
    printf 'GCC host math libraries unavailable; using bundled prerequisites\n' >&2
}
