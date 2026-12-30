#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
seed=$root/seeds/python2.sh
modern=$root/seeds/python.sh
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
unset PYTHON2 WHP_PYTHON2_SEED PYTHON WHP_PYTHON_SEED
real_python=$(command -v python3)
/bin/sh -n "$seed"
[ "$(/bin/sh "$seed" --whp-python-adapter-probe)" = whp-qemu-python-seed-adapter ]
[ "$(/bin/sh "$seed" --whp-python2-adapter-probe)" = whp-qemu-python2-seed-adapter ]
mkdir "$tmp/bin"
# Model an installed Python 2 interpreter; no Python 2 download needed.
cat > "$tmp/bin/python2.7" <<'MOCK'
#!/bin/sh
case "${1:-}" in
    -E) [ "$2" = -S ] && [ "$3" = -c ] &&
        case "$4" in
            *'sys.version_info[0] != 2'*) printf '%s\n' whp-qemu-python2-ok ;;
            *) exit 1 ;;
        esac ;;
    --version) printf '%s\n' 'Python 2.7.18' ;;
    -c) [ "$2" = 'print 42' ] && printf '42\n' || exit 19 ;;
    *) exit 1 ;;
esac
MOCK
chmod +x "$tmp/bin/python2.7"
legacy=$tmp/bin/python2.7
mkdir "$tmp/legacy path"
cp "$legacy" "$tmp/legacy path/python2"
[ "$(PYTHON2="$tmp/legacy path/python2" /bin/sh "$seed" --print-seed)" = "$tmp/legacy path/python2" ]
ln -s "$seed" "$tmp/recursive"
for invalid in "$real_python" "$modern" "$seed" "$tmp/recursive" /bin/false "$tmp/missing" 'python2 -E'; do
    if PYTHON2="$invalid" WHP_PYTHON2_SEED="$legacy" /bin/sh "$seed" --print-seed >"$tmp/out" 2>"$tmp/err"; then
        exit 1
    fi
    [ ! -s "$tmp/out" ]
    grep -Fq 'PYTHON2 must select installed Python 2.x' "$tmp/err"
done
[ "$(PYTHON2="$legacy" WHP_PYTHON2_SEED=/bin/false /bin/sh "$seed" --print-python2)" = "$legacy" ]
[ "$(WHP_PYTHON2_SEED="$legacy" /bin/sh "$seed" --print-seed)" = "$legacy" ]
if WHP_PYTHON2_SEED=/bin/false /bin/sh "$seed" --print-seed; then exit 1; fi
[ "$(PYTHON2="$legacy" /bin/sh "$seed" -c 'print 42')" = 42 ]
status=0
PYTHON2="$legacy" /bin/sh "$seed" -c 'fail' || status=$?
[ "$status" = 19 ]
# Isolate PATH so the result cannot depend on host Python 2 installations.
ln -s /bin/false "$tmp/bin/python2"
ln -s /bin/false "$tmp/bin/python"
[ "$(PATH="$tmp/bin" WHP_HOST_OS=other PYTHON="$real_python" /bin/sh "$seed" --print-seed)" = "$legacy" ]
# Windows py is a locator only, and it must be asked for major version 2.
cat > "$tmp/bin/py" <<MOCK
#!/bin/sh
[ "\$1" = -2 ] || exit 1
printf '%s\n' '$legacy'
MOCK
chmod +x "$tmp/bin/py"
mv "$legacy" "$tmp/legacy"
# Point the launcher at a non-PATH interpreter.
sed "s|$legacy|$tmp/legacy|" "$tmp/bin/py" > "$tmp/launcher"
cat "$tmp/launcher" > "$tmp/bin/py"
[ "$(PATH="$tmp/bin" WHP_HOST_OS=windows /bin/sh "$seed" --print-seed)" = "$tmp/legacy" ]
if PATH="$tmp/bin" WHP_HOST_OS=other /bin/sh "$seed" --print-seed; then exit 1; fi
[ "$(PYTHON="$real_python" /bin/sh "$modern" --print-python3)" = "$real_python" ]
for invalid in "$seed" "$tmp/legacy"; do
    if PYTHON="$invalid" /bin/sh "$modern" --print-seed; then exit 1; fi
done
printf '%s\n' 'Python 2 seed isolation: passed'
