#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Check the native grep seed without building or modifying any source tree.
set -euo pipefail
ROOT="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
bridge="$ROOT/seeds/grep.sh"
shim="$ROOT/scripts/whp-build/seed-bin/grep"
test -x "$bridge" && test -x "$shim"

seed="$(WHP_GREP_SEED= GREP= "$bridge" --print-seed)"
test -x "$seed"
test "$(WHP_GREP_SEED="$seed" "$bridge" --print-seed)" = "$seed"
WHP_GREP_SEED="$seed" "$bridge" --check >/dev/null

test "$(printf 'alpha\nbeta\n' | WHP_GREP_SEED="$seed" "$bridge" -F -x beta)" = beta
test "$(printf 'a+b\n' | WHP_GREP_SEED="$seed" "$bridge" -E '^a\+b$')" = 'a+b'
test "$(printf 'Alpha\n' | WHP_GREP_SEED="$seed" "$bridge" -i -x alpha)" = Alpha
test "$(printf 'alpha\nbeta\n' | WHP_GREP_SEED="$seed" "$bridge" -v '^beta$')" = alpha
test "$(printf '%s\n' '-literal' | WHP_GREP_SEED="$seed" "$bridge" -F -e '-literal')" = '-literal'

# Literal PATH grep and $GREP have the same selected provenance.
actual="$(WHP_GREP_LOCKED=1 WHP_GREP_SEED="$seed" GREP="$seed" \
    PATH="${shim%/*}:$PATH" sh -c 'command -v grep')"
test "$actual" = "$shim"
test "$(printf 'alpha\nbeta\n' | WHP_GREP_LOCKED=1 WHP_GREP_SEED="$seed" \
    GREP="$seed" PATH="${shim%/*}:$PATH" grep -F -x beta)" = beta

# No match must remain exit 1, including via the shim; do not normalize it.
if printf 'alpha\n' | WHP_GREP_LOCKED=1 WHP_GREP_SEED="$seed" "$shim" -q zzz; then
    echo 'error: grep unexpectedly matched missing pattern' >&2; exit 1
else
    code=$?
    test "$code" -eq 1
fi

tmp="$(mktemp -d "${TMPDIR:-/tmp}/whp-grep-seed.XXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT
cat > "$tmp/fake-grep" <<'SH'
#!/bin/sh
if [ "$1" = --version ]; then
    echo 'grep (GNU grep) 99'
    exit 0
fi
exit 9
SH
chmod +x "$tmp/fake-grep"
if WHP_GREP_SEED="$tmp/fake-grep" "$bridge" --print-seed >"$tmp/out" 2>"$tmp/err"; then
    echo 'error: fake version-only grep accepted' >&2; exit 1
fi
test ! -s "$tmp/out"
test "$(grep -c 'not a usable grep' "$tmp/err")" -eq 1

for bad in "$bridge" "$shim"; do
    if WHP_GREP_SEED="$bad" "$bridge" --print-seed >"$tmp/out" 2>"$tmp/err"; then
        echo 'error: recursive grep bridge accepted' >&2; exit 1
    fi
    test ! -s "$tmp/out"
    test "$(grep -c 'points back to the QEMU grep adapter' "$tmp/err")" -eq 1
done
if WHP_GREP_SEED= GREP="$tmp/fake-grep" "$bridge" --print-seed >"$tmp/out" 2>"$tmp/err"; then
    echo 'error: invalid explicit GREP silently fell back' >&2; exit 1
fi
test ! -s "$tmp/out"

# A provider may handle matches correctly but collapse failure statuses.
cat > "$tmp/status-grep" <<'SH'
#!/bin/sh
status=0
"$WHP_TEST_REAL_GREP" "$@" || status=$?
case "${WHP_TEST_GREP_STATUS:-}:$status" in
    no-match:1) exit 0 ;;
    error:1) exit 1 ;;
    error:0) exit 0 ;;
    error:*) exit 1 ;;
esac
exit "$status"
SH
chmod +x "$tmp/status-grep"
for failure in no-match error; do
    if WHP_TEST_REAL_GREP="$seed" WHP_TEST_GREP_STATUS="$failure" \
        WHP_GREP_SEED="$tmp/status-grep" "$bridge" --print-seed \
        >"$tmp/out" 2>"$tmp/err"; then
        echo "error: grep admitted a provider with broken $failure status" >&2
        exit 1
    fi
    test ! -s "$tmp/out"
    grep -Fq 'not a usable grep' "$tmp/err"
done

printf '%s\n' '#!/bin/sh' 'exit 0' > "$tmp/not-executable"
chmod 600 "$tmp/not-executable"
for runner in "$bridge" "$shim"; do
    test "$(WHP_GREP_LOCKED=1 WHP_GREP_SEED= "$runner" --whp-grep-adapter-probe)" = whp-qemu-grep-seed-adapter
    test "$(WHP_GREP_LOCKED=1 WHP_GREP_SEED="$seed" "$runner" --print-seed)" = "$seed"
    for bad in '' "$tmp/not-executable" "$bridge" "$shim"; do
        case "$bad" in
            '') expected='locked GREP has no selected seed' ;;
            "$tmp/not-executable") expected='locked GREP is not executable' ;;
            *) expected='locked GREP points to the grep bridge' ;;
        esac
        if printf 'alpha\n' | WHP_GREP_LOCKED=1 WHP_GREP_SEED="$bad" \
            "$runner" -q alpha >"$tmp/out" 2>"$tmp/err"; then
            echo "error: locked grep accepted invalid provider: $bad" >&2
            exit 1
        fi
        test ! -s "$tmp/out"
        grep -Fq "$expected" "$tmp/err"
    done
    if WHP_GREP_LOCKED=1 WHP_GREP_SEED="$tmp/fake-grep" "$runner" --check \
        >"$tmp/out" 2>"$tmp/err"; then
        echo 'error: locked grep skipped explicit revalidation' >&2
        exit 1
    fi
    test ! -s "$tmp/out"
    grep -Fq 'not a usable grep' "$tmp/err"
    if printf 'alpha\n' | WHP_GREP_LOCKED=1 WHP_GREP_SEED="$seed" \
        "$runner" -E '[' >"$tmp/out" 2>"$tmp/err"; then
        echo 'error: grep hid invalid regex failure' >&2
        exit 1
    else
        code=$?
        test "$code" -gt 1
    fi
done

printf '%s\n' 'WHP grep seed bridge: verified'
