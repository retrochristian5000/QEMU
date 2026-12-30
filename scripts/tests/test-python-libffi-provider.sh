#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise the provider policy. Pass an installed libffi prefix for ABI tests.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/scripts/whp-build/python-libffi.sh"
fail() { printf '%s\n' "$*" >&2; exit 1; }
build_mode=posix
unset WHP_BOOTSTRAP_PYTHON_LIBFFI WHP_PYTHON_LIBFFI_PREFIX LIBFFI_CFLAGS LIBFFI_LIBS
whp_python_libffi_prepare
[ -z "$python_libffi_identity" ]
[ "${LIBFFI_LIBS+x}" != x ]
if (WHP_BOOTSTRAP_PYTHON_LIBFFI=invalid; whp_python_libffi_prepare); then
    exit 1
fi
if (build_mode=pcbuild; WHP_BOOTSTRAP_PYTHON_LIBFFI=1; whp_python_libffi_prepare); then
    exit 1
fi
if (WHP_PYTHON_LIBFFI_PREFIX=/missing; LIBFFI_CFLAGS=-Iother; whp_python_libffi_prepare); then
    exit 1
fi
if (WHP_BOOTSTRAP_PYTHON_LIBFFI=1; WHP_PYTHON_LIBFFI_PREFIX=/missing; whp_python_libffi_prepare); then
    exit 1
fi
fixture=$(mktemp -d)
trap 'rm -rf -- "$fixture"' 0
bootstrap_git=$(command -v git)
if [ "$#" -gt 0 ]; then
    (
        bootstrap_cc=$(command -v "${CC:-cc}")
        host_kernel=$(uname -s)
        python_darwin_arch=native
        if [ "$host_kernel" = Darwin ]; then
            SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}
        fi
        WHP_PYTHON_LIBFFI_PREFIX=$1
        whp_python_libffi_prepare

        # Model a library that supports outbound calls and closure allocation
        # but cannot prepare a usable callback.
        cat > "$fixture/reject-closure.h" <<'EOF'
#include <ffi.h>
#define ffi_prep_closure_loc(closure, cif, callback, data, code) FFI_BAD_ABI
EOF
        cat > "$fixture/reject-closure-cc" <<'EOF'
#!/bin/sh
exec "$WHP_TEST_CC" -include "$WHP_TEST_REJECT_HEADER" "$@"
EOF
        chmod +x "$fixture/reject-closure-cc"
        WHP_TEST_CC=$bootstrap_cc
        WHP_TEST_REJECT_HEADER=$fixture/reject-closure.h
        export WHP_TEST_CC WHP_TEST_REJECT_HEADER
        bootstrap_cc=$fixture/reject-closure-cc
        if (unset LIBFFI_CFLAGS LIBFFI_LIBS; whp_python_libffi_prepare) \
            > "$fixture/reject.log" 2>&1; then
            fail 'selected a libffi provider with unusable callbacks'
        fi
        grep -F 'selected libffi failed native ABI probe' "$fixture/reject.log"
    )
fi
mkdir "$fixture/include" "$fixture/lib"
printf 'header\n' > "$fixture/include/ffi.h"
printf 'target\n' > "$fixture/include/ffitarget.h"
printf 'archive\n' > "$fixture/lib/libffi.a"
whp_python_libffi_probe() { [ -r "$LIBFFI_LIBS" ]; }
WHP_PYTHON_LIBFFI_PREFIX=$fixture
whp_python_libffi_prepare
[ "$LIBFFI_CFLAGS" = "-I$libffi_prefix/include" ]
[ "$LIBFFI_LIBS" = "$libffi_prefix/lib/libffi.a" ]
old_identity=$python_libffi_identity
printf 'changed archive\n' >> "$LIBFFI_LIBS"
whp_python_libffi_flags "$fixture"
[ "$old_identity" != "$python_libffi_identity" ]
printf '%s\n' 'Python libffi provider policy: passed'
