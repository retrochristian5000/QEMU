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
# Each validation stage owns one core check and one pip check/repair.
[ "$(grep -c 'python_core_usable "\$cached_python"' "$bootstrap")" = 1 ]
[ "$(grep -c 'python_core_usable "\$installed_python"' "$bootstrap")" = 1 ]
[ "$(grep -c 'python_core_usable "\$staged_python"' "$bootstrap")" = 1 ]
! grep -q '^python_usable()' "$bootstrap"
printf '%s\n' 'Python bootstrap handoff: passed'
