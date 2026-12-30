#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Generate complete configure scripts from the exact pinned source exports.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' 0
for library in mpfr mpc; do
    revision=$(git -C "$root" rev-parse "HEAD:toolchains/$library")
    mkdir "$work/$library"
    git -C "$root/toolchains/$library" archive "$revision" > "$work/$library.tar"
    tar -xf "$work/$library.tar" -C "$work/$library"
    (
        cd "$work/$library"
        # Duplicate top-level configuration bodies are never intentional here.
        test "$(grep -c '^AC_INIT(' configure.ac)" -eq 1
        test "$(grep -c '^AC_OUTPUT$' configure.ac)" -eq 1
        if test "$library" = mpfr; then
            grep -Fxq 'if $EGREP -q -e '"'"'-dev$'"'"' "$srcdir/VERSION"; then' configure.ac
            /bin/sh ./autogen.sh --initial
        else
            autoreconf -fi
        fi
        test -s configure
        /bin/sh -n configure
        /bin/sh ./configure --help > "$work/$library-help"
        grep -q 'Usage:' "$work/$library-help"
    )
done

# Extract and expand the real MPFR directory macro, including its quadrigraphs.
mkdir "$work/probe"
cd "$work/probe"
awk '/^AC_DEFUN\(\[MPFR_PARSE_DIRECTORY\]/ { copying=1 }
     copying { print }
     copying && /^\]\)$/ { exit }' "$work/mpfr/acinclude.m4" > directory.m4
grep -q '^])$' directory.m4
cat > configure.ac <<'EOF'
AC_INIT([directory-quoting],[1])
m4_include([directory.m4])
MPFR_PARSE_DIRECTORY(["$WHP_PATH"],[chosen])
AC_MSG_NOTICE([chosen=$chosen])
AC_OUTPUT
EOF
autoconf
/bin/sh -n configure
mkdir ordinary 'path with spaces'
ln -s 'path with spaces' alias
WHP_PATH=ordinary /bin/sh ./configure >log
grep -Fx "configure: chosen=$PWD/ordinary" log
expect_invalid() {
    if WHP_PATH="$1" /bin/sh ./configure >log 2>&1; then
        printf 'Invalid directory accepted: %s\n' "$1" >&2
        exit 1
    fi
    grep -F "$2" log
}
expect_invalid 'path with spaces' 'shall not contain whitespace'
expect_invalid missing 'shall be a valid directory'
expect_invalid alias 'resolved directory'
# Simulate a host without realpath; physical pwd must still resolve symlinks.
mkdir no-realpath
printf '#!/bin/sh\nexit 127\n' > no-realpath/realpath
chmod +x no-realpath/realpath
PATH="$PWD/no-realpath:$PATH" WHP_PATH=ordinary /bin/sh ./configure >log
grep -Fx "configure: chosen=$PWD/ordinary" log
PATH="$PWD/no-realpath:$PATH" expect_invalid alias 'resolved directory'
# Verify the generated quadrigraphs preserved both directory separators.
grep -F '[\\/]* | ?:[\\/]*' configure
printf '%s\n' 'Pinned math configure quotation regression passed'
