#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise both pinned GMP metadata probes without building the libraries.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
test -f "$root/toolchains/mpfr/configure.ac"
test -f "$root/toolchains/mpc/m4/mpc.m4"
work=$(mktemp -d)
trap 'rm -rf "$work"' 0
REAL_CPP=$(command -v cpp)
export REAL_CPP
mkdir -p "$work/bin"
cat > "$work/bin/badcpp" <<'EOF'
#!/bin/sh
printf '%s\n' 'WHP_GMP_CC "false"' 'WHP_GMP_CFLAGS "-invalid"'
exit 1
EOF
cat > "$work/bin/cpp" <<'EOF'
#!/bin/sh
if [ "${1:-}" = -P ]; then
    exec "$(dirname "$0")/badcpp"
fi
exec "$REAL_CPP" "$@"
EOF
chmod +x "$work/bin/cpp" "$work/bin/badcpp"
for library in mpfr mpc; do
    mkdir "$work/$library"
    (
        cd "$work/$library"
        printf '%s\n' 'AC_INIT([metadata-test],[1])' \
            'AC_PROG_EGREP' 'AC_PROG_SED' 'GMP_CC=' 'GMP_CFLAGS=' > configure.ac
        if [ "$library" = mpfr ]; then
            # Extract the actual pre-AC_PROG_CC loop from the pinned source.
            awk '/^   for cpp in "cpp -P"/ { copying=1 }
                copying { print }
                copying && /^   done$/ { exit }' \
                "$root/toolchains/mpfr/configure.ac" > probe.m4
            grep -q '^   done$' probe.m4
            cat probe.m4 >> configure.ac
        else
            cp "$root/toolchains/mpc/m4/mpc.m4" .
            printf '%s\n' 'm4_include([mpc.m4])' 'MPC_GMP_CC_CFLAGS' >> configure.ac
        fi
        printf '%s\n' 'AC_MSG_NOTICE([RESULT=$GMP_CC|$GMP_CFLAGS])' \
            'AC_OUTPUT' >> configure.ac
        autoconf
        run_probe() {
            PATH="$work/bin:$PATH" CPP="$work/bin/badcpp" CPPFLAGS="-I." \
                /bin/sh ./configure > output 2>&1
            grep -Fx "configure: RESULT=$1" output
        }
        printf '%s\n' '#define __GMP_CC "cc"' '#define __GMP_CFLAGS "-O0"' > gmp.h
        run_probe 'cc|-O0'
        printf '%s\n' '#define __GMP_CC "cc"' '#define __GMP_CFLAGS ""' > gmp.h
        run_probe 'cc|'
        printf '%s\n' '#define __GMP_CC "cc"' > gmp.h
        run_probe '|'
    )
done
printf '%s\n' 'MPFR/MPC GMP metadata regression passed'
