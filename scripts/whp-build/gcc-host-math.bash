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
#if MPC_VERSION < MPC_VERSION_NUM(1,0,1)
#error MPC 1.0.1 or later required
#endif
int main () {
    const char *mpc_runtime = mpc_get_version ();
    unsigned major, minor, patch;
    if (!mpc_runtime || sscanf (mpc_runtime, "%u.%u.%u", &major, &minor, &patch) != 3
        || major < 1 || (major == 1 && minor == 0 && patch < 1))
        return 1;
    mpz_t z;
    mpfr_t r;
    mpc_t c, exponent;
    mpz_init_set_ui (z, 2);
    mpfr_init2 (r, 53);
    mpfr_set_z (r, z, MPFR_RNDN);
    mpc_init2 (c, 53);
    mpc_set_fr (c, r, MPC_RNDNN);
    bool ok = mpfr_cmp_ui (mpc_realref (c), 2) == 0
              && mpfr_zero_p (mpc_imagref (c));
    mpc_init2 (exponent, 53);
    mpc_set_ui_ui (c, 1, 1, MPC_RNDNN);
    mpc_set_ui (exponent, 2, MPC_RNDNN);
    ok &= mpc_pow (c, c, exponent, MPC_RNDNN) == 0
          && mpfr_zero_p (mpc_realref (c))
          && mpfr_cmp_ui (mpc_imagref (c), 2) == 0;
    mpc_set_ui (c, 0, MPC_RNDNN);
    ok &= mpc_cosh (c, c, MPC_RNDNN) == 0
          && mpfr_cmp_ui (mpc_realref (c), 1) == 0
          && mpfr_zero_p (mpc_imagref (c));
    ok &= mpc_acosh (c, c, MPC_RNDNN) == 0
          && mpfr_zero_p (mpc_realref (c))
          && mpfr_zero_p (mpc_imagref (c));
    mpfr_set_si (mpc_realref (c), -4, MPFR_RNDN);
    mpfr_set_zero (mpc_imagref (c), -1);
    ok &= mpc_sqrt (c, c, MPC_RNDNN) == 0
          && mpfr_zero_p (mpc_realref (c))
          && mpfr_cmp_si (mpc_imagref (c), -2) == 0;
    mpc_clear (exponent);
    mpc_clear (c);
    mpfr_clear (r);
    mpz_clear (z);
    if (!ok)
        return 1;
    printf ("GMP=%s MPFR=%s MPC=%s\n", gmp_version, mpfr_get_version (), mpc_runtime);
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
    local mode="${POWERPC_GCC_MATH_MODE:-}"
    local prefix="${POWERPC_GCC_MATH_PREFIX:-}"
    local gitlink
    if [[ -z "$mode" ]]; then
        if [[ "${gcc_source_mode:-release}" == fork && -z "$prefix" ]]; then
            mode=fork
        else
            mode=auto
        fi
    fi
    local gmp_prefix mpfr_prefix mpc_prefix versions p
    gcc_math_kind=bundled
    gcc_math_identity=bundled
    gcc_math_args=()
    mpc_revision=
    mpfr_revision=
    case "$mode" in
        fork)
            [[ "${gcc_source_mode:-release}" == fork && -z "$prefix" ]] || {
                printf 'error: fork math requires GCC fork mode and no explicit math prefix\n' >&2
                return 1
            }
            gitlink=$(git -C "$SOURCE_DIR" ls-tree HEAD -- toolchains/mpc) || return 1
            local mpc_gitlink_re='^160000[[:space:]]commit[[:space:]]([0-9a-f]{40})[[:space:]]toolchains/mpc$'
            if [[ ! "$gitlink" =~ $mpc_gitlink_re ]]; then
                printf 'error: missing pinned MPC gitlink at toolchains/mpc\n' >&2
                return 1
            fi
            mpc_revision="${BASH_REMATCH[1]}"
            gitlink=$(git -C "$SOURCE_DIR" ls-tree HEAD -- toolchains/mpfr) || return 1
            local mpfr_gitlink_re='^160000[[:space:]]commit[[:space:]]([0-9a-f]{40})[[:space:]]toolchains/mpfr$'
            if [[ ! "$gitlink" =~ $mpfr_gitlink_re ]]; then
                printf 'error: missing pinned MPFR gitlink at toolchains/mpfr\n' >&2
                return 1
            fi
            mpfr_revision="${BASH_REMATCH[1]}"
            gcc_math_kind=fork
            gcc_math_identity="fork-mpfr=$mpfr_revision; fork-mpc=$mpc_revision; bundled-gmp"
            return 0 ;;
        auto|system) ;;
        bundled)
            [[ -z "$prefix" ]] || { printf 'error: bundled math conflicts with an explicit prefix\n' >&2; return 1; }
            return 0 ;;
        *) printf 'error: POWERPC_GCC_MATH_MODE must be fork, auto, system or bundled\n' >&2; return 1 ;;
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

# Autoreconf's first aclocal pass may not see the selected Libtool's
# macros when Automake and Libtool are installed under different prefixes.
# Both pinned math projects declare AC_CONFIG_MACRO_DIRS([m4]).
whp_gcc_math_stage_libtool()
(
    local work="$1" macro
    cd "$work" || exit 1
    "$LIBTOOLIZE" --copy --force || exit 1
    for macro in libtool.m4 ltoptions.m4 ltsugar.m4 ltversion.m4 'lt~obsolete.m4'; do
        if [[ ! -s "m4/$macro" ]]; then
            printf 'error: selected Libtoolize did not stage %s in %s/m4\n' "$macro" "$work" >&2
            exit 1
        fi
    done
)

# Fingerprint both executable and data inputs. Unknown layouts and external
# macro overrides fall back to regeneration rather than guessing freshness.
whp_gcc_math_generator_identity()
(
    set -o pipefail
    local revision="$1" tool resolved base root
    local -a roots
    [[ -z "${ACLOCAL_PATH:-}${AC_MACRODIR:-}${AUTOM4TE_CFG:-}${AUTOMAKE_LIBDIR:-}${M4PATH:-}${PERL5LIB:-}${PERLLIB:-}" ]] || exit 1
    roots=()
    for tool in "$AUTOCONF" "$AUTOM4TE" "$AUTORECONF" "$AUTOHEADER" "$AUTOMAKE" "$ACLOCAL" "$M4" "$LIBTOOLIZE"; do
        resolved=$(perl -MCwd=abs_path -e 'print abs_path($ARGV[0]) // ""' "$tool") || exit 1
        [[ -f "$resolved" ]] || exit 1
        base=${resolved%/*}/../share
        case "$tool" in
            "$AUTOCONF") [[ -d "$base/autoconf" ]] || exit 1; roots+=("$base/autoconf") ;;
            "$LIBTOOLIZE") [[ -d "$base/libtool" && -d "$base/aclocal" ]] || exit 1; roots+=("$base/libtool" "$base/aclocal") ;;
        esac
        printf '%s\n' "$tool" "$resolved" || exit 1
        "${hash_cmd[@]}" "$resolved" || exit 1
    done
    root=$("$AUTOMAKE" --print-libdir) || exit 1
    [[ -d "$root" && -d "${root%/*}/aclocal-${root##*automake-}" ]] || exit 1
    roots+=("$root" "${root%/*}/aclocal-${root##*automake-}")
    root=$("$ACLOCAL" --print-ac-dir) || exit 1
    [[ -d "$root" ]] || exit 1
    roots+=("$root")
    printf 'MATH_GENERATION_SCHEMA=1\nREVISION=%s\nPATH=%s\nLANG=%s\nLC_ALL=%s\n' "$revision" "$PATH" "${LANG:-}" "${LC_ALL:-}"
    for root in "${roots[@]}"; do
        find -L "$root" -type f -exec cksum {} + || exit 1
    done | LC_ALL=C sort || exit 1
)

whp_gcc_math_generated_digest()
(
    set -o pipefail
    cd "$1" || exit 1
    # Include exported sources too, so missing or modified inputs cannot be
    # concealed by a surviving configuration stamp.
    find -L . -type f ! -path './autom4te.cache/*' ! -path './.whp-math-generation' \
        -exec cksum {} + | LC_ALL=C sort | "${hash_cmd[@]}"
)

whp_gcc_math_generate()
(
    set -o pipefail
    local work="$1" submodule="$2" revision="$3" library="$4" header="$5" identity="$6"
    local stamp="$work/.whp-math-generation" digest
    if [[ "${TOOLCHAIN_FORCE_REBUILD:-0}" == 0 && -n "$identity" &&
          -s "$stamp" && -x "$work/configure" && -s "$work/$header" ]] &&
       digest=$(whp_gcc_math_generated_digest "$work") &&
       [[ "$(cat "$stamp")" == "$identity"$'\n'"$digest" ]]; then
        printf 'GNU firmware %s configuration inputs unchanged; reusing %s\n' "$library" "$work"
        exit 0
    fi
    rm -rf "$work" || exit 1
    mkdir -p "$work" || exit 1
    git -C "$submodule" archive "$revision" | tar -xf - -C "$work" || exit 1
    whp_gcc_math_stage_libtool "$work" || exit 1
    if [[ "$library" == mpfr ]]; then
        (cd "$work" && /bin/sh ./autogen.sh --initial) || exit 1
    else
        (cd "$work" && "$AUTORECONF" -fi) || exit 1
    fi
    if [[ ! -s "$work/configure" || ! -x "$work/configure" || ! -s "$work/$header" ]]; then
        printf 'error: incomplete %s configuration inputs in %s\n' "$library" "$work" >&2
        exit 1
    fi
    if ! /bin/sh -n "$work/configure"; then
        printf 'error: malformed generated %s configure in %s\n' "$library" "$work" >&2
        exit 1
    fi
    if [[ -n "$identity" ]] && digest=$(whp_gcc_math_generated_digest "$work"); then
        printf '%s\n%s\n' "$identity" "$digest" > "$stamp" || exit 1
    fi
)

# Generate only in the private build tree, never in a math checkout.
whp_gcc_math_prepare()
(
    set -o pipefail
    local library="$1" revision="$2" header
    case "$library" in
        mpfr) header=src/mpfr.h ;;
        mpc) header=src/mpc.h.in ;;
        *) printf 'error: unsupported math source: %s\n' "$library" >&2; exit 1 ;;
    esac
    local submodule="$SOURCE_DIR/toolchains/$library"
    local work="$fork_work_dir/$library"
    if [[ ! -e "$submodule/.git" ]]; then
        git -C "$SOURCE_DIR" submodule update --init -- "toolchains/$library" || exit 1
    fi
    if ! git -C "$submodule" cat-file -e "$revision:configure.ac" 2>/dev/null; then
        printf 'error: %s submodule lacks pinned revision %s; initialize/fetch the gitlink\n' "$library" "$revision" >&2
        exit 1
    fi
    AUTOCONF=$(/bin/sh "$SEEDS_DIR/autoconf.sh" --print-autoconf) || exit 1
    AUTOM4TE=$(/bin/sh "$SEEDS_DIR/autoconf.sh" --print-autom4te) || exit 1
    AUTORECONF=$(WHP_AUTOCONF_SEED="$AUTOCONF" WHP_AUTOM4TE_SEED="$AUTOM4TE" \
        /bin/sh "$SEEDS_DIR/autoreconf.sh" --print-seed) || exit 1
    AUTOHEADER="${AUTOCONF%/*}/autoheader"
    AUTOMAKE=$(/bin/sh "$SEEDS_DIR/automake.sh" --print-automake) || exit 1
    ACLOCAL=$(/bin/sh "$SEEDS_DIR/aclocal.sh" --print-seed) || exit 1
    M4=$(/bin/sh "$SEEDS_DIR/gnum4.sh" --print-seed) || exit 1
    LIBTOOLIZE=$(/bin/sh "$SEEDS_DIR/libtoolize.sh") || exit 1
    # Each configure must generate its own libtool for its compiler and ABI.
    unset LIBTOOL _lt_pkgdatadir LIBTOOLIZE_OPTIONS
    export AUTOCONF AUTOM4TE AUTORECONF AUTOHEADER AUTOMAKE ACLOCAL M4 LIBTOOLIZE
    [[ -x "$AUTORECONF" && -x "$AUTOHEADER" ]] || exit 1
    if [[ -e "$gcc_src/$library" && ! -L "$gcc_src/$library" ]]; then
        printf 'error: unexpected in-tree GCC math source: %s\n' "$gcc_src/$library" >&2
        exit 1
    fi
    local identity
    identity=$(whp_gcc_math_generator_identity "$revision" | "${hash_cmd[@]}") || identity=
    whp_gcc_math_generate "$work" "$submodule" "$revision" "$library" "$header" "$identity" || exit 1
    # Do not replace the link (or its timestamp) on an unchanged retry.
    if [[ -L "$gcc_src/$library" && "$gcc_src/$library" -ef "$work" ]]; then
        exit 0
    fi
    if [[ -L "$gcc_src/$library" ]]; then
        rm -f "$gcc_src/$library" || exit 1
    fi
    ln -s "$work" "$gcc_src/$library" || exit 1
)
