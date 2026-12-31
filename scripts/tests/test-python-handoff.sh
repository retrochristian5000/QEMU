#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
bootstrap="$root/scripts/bootstrap-python.sh"
# Load the exact entry isolation and pip-repair function without bootstrapping.
MAKEFLAGS=-B MFLAGS=-B GNUMAKEFLAGS=-B MAKEOVERRIDES=CC=wrong MAKELEVEL=4
export MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKELEVEL
eval "$(sed -n '/^unset MAKEFLAGS /p' "$bootstrap")"
for key in MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKELEVEL; do
    eval 'present=${'"$key"'+yes}'
    [ "${present:-}" != yes ]
done
eval "$(sed -n '/^ensure_pip()$/,/^}$/p' "$bootstrap")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
export WHP_TEST_TRACE="$tmp/trace"
cat > "$tmp/python" <<'EOF'
#!/bin/sh
set -eu
printf '%s\n' "$*" >> "$WHP_TEST_TRACE"
case "$*" in
    '-I -B -c '*) printf '/tmp/bin\n' ;;
    '-I -m ensurepip --upgrade --default-pip') : ;;
    *) exit 1 ;;
esac
EOF
chmod +x "$tmp/python"
pip_usable()
{
    printf 'pip-check\n' >> "$WHP_TEST_TRACE"
    [ "$mode" = healthy ] || grep -q '^-I -m ensurepip ' "$WHP_TEST_TRACE"
}
: > "$WHP_TEST_TRACE"
mode=healthy
ensure_pip "$tmp/python"
[ "$(cat "$WHP_TEST_TRACE")" = pip-check ]
: > "$WHP_TEST_TRACE"
mode=repair
ensure_pip "$tmp/python"
[ "$(grep -c '^pip-check$' "$WHP_TEST_TRACE")" = 2 ]
[ "$(grep -c '^-I -m ensurepip ' "$WHP_TEST_TRACE")" = 1 ]
# Count each stage once across the launcher and its cache helper.
grep -Fq '. "$SOURCE_DIR/scripts/whp-build/python-cache.sh"' "$bootstrap"
grep -Fq 'if whp_python_cache_reuse; then' "$bootstrap"
cat "$bootstrap" "$root/scripts/whp-build/python-cache.sh" > "$tmp/stages"
for stage in cached installed staged; do
    for check in python_core_usable ensure_pip; do
        [ "$(grep -Fc "$check \"\$${stage}_python\"" "$tmp/stages")" = 1 ]
    done
done
! grep -q '^python_usable()' "$tmp/stages"
printf '%s\n' 'Python bootstrap handoff: passed'
