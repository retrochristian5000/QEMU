#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT/scripts/whp-build/gnu-make.bash"

scratch="$(mktemp -d "${TMPDIR:-/tmp}/openbios-prerequisites.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
mkdir -p "$scratch/bin" "$scratch/tool dir"

cat > "$scratch/bin/make" <<'SH'
#!/bin/sh
printf '%s\n' 'bmake-20200710'
SH
chmod +x "$scratch/bin/make"
cat > "$scratch/bin/gmake" <<'SH'
#!/bin/sh
printf '%s\n' 'GNU Make 4.4.1'
SH
chmod +x "$scratch/bin/gmake"

resolved="$(PATH="$scratch/bin" whp_find_gnu_make)"
[[ "$resolved" == "$scratch/bin/gmake" ]]

rm -f "$scratch/bin/gmake"
if PATH="$scratch/bin" whp_find_gnu_make >/dev/null 2>&1; then
    printf 'error: BSD make was accepted as GNU Make\n' >&2
    exit 1
fi

cat > "$scratch/tool dir/make" <<'SH'
#!/bin/sh
printf '%s\n' 'GNU Make 3.82'
SH
chmod +x "$scratch/tool dir/make"
resolved="$(whp_resolve_gnu_make "$scratch/tool dir/make")"
[[ "$resolved" == "$scratch/tool dir/make" ]]

python3 - "$ROOT/scripts/whp-build/portable-build.py" "$scratch" <<'PY'
import importlib.util
import os
import pathlib
import sys

module_path = pathlib.Path(sys.argv[1])
scratch = pathlib.Path(sys.argv[2])
spec = importlib.util.spec_from_file_location('whp_portable_build_test', module_path)
assert spec is not None and spec.loader is not None
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

for name in ('NINJA_CMD', 'NINJA', 'MAKE_CMD', 'MAKE'):
    os.environ.pop(name, None)
os.environ['PATH'] = str(scratch / 'bin')

bsd_make = scratch / 'bin' / 'make'
gnu_make = scratch / 'bin' / 'gmake'
gnu_make.write_text('#!/bin/sh\nprintf "%s\\n" "GNU Make 4.4.1"\n', encoding='utf-8')
gnu_make.chmod(0o755)
assert module.select_runner() == [str(gnu_make)]

gnu_make.unlink()
try:
    module.select_runner()
except RuntimeError as exc:
    assert 'GNU Make' in str(exc)
else:
    raise AssertionError('portable runner accepted BSD make')

os.environ['MAKE_CMD'] = str(bsd_make)
try:
    module.select_runner()
except RuntimeError as exc:
    assert 'GNU Make' in str(exc)
else:
    raise AssertionError('portable runner accepted explicit BSD make')
PY

for script in \
    "$ROOT/scripts/build-openbios.sh" \
    "$ROOT/scripts/meson-build-openbios.sh"; do
    grep -Fq 'https://github.com/retrochristian5000/fcode-utils.git' "$script"
    grep -Fq '8b78c2df9315eed7ab151b5f1c234ec5bd0bef04' "$script"
done

# Check the actual Binutils stage (not the later GCC make invocation).
python3 - "$ROOT/scripts/bootstrap-powerpc-toolchain.bash" <<'PY'
import pathlib
import sys

source = pathlib.Path(sys.argv[1]).read_text()
stage = source.split('bootstrap_stage="configuring and building binutils"', 1)[1]
stage = stage.split('prepare_target_tool_layout "$staged_toolchain"', 1)[0]
for flag in ('--disable-nls', '--disable-gdb', '--disable-gdbserver',
             '--disable-gprofng', '--disable-gold', '--disable-sim'):
    assert flag in stage, flag
assert 'binutils_make_args=(MAKEINFO=true INFO_DEPS= MANS= man_MANS=)' in stage
assert 'all-gas all-binutils all-ld' in stage
assert 'install-gas install-binutils install-ld' in stage
assert stage.count('"${binutils_make_args[@]}"') == 2
PY

# Verify the separate GCC stage retains the native C++ build role but
# requests only the target C compiler.
python3 - "$ROOT/scripts/bootstrap-powerpc-toolchain.bash" <<'PY'
import pathlib
import sys

source = pathlib.Path(sys.argv[1]).read_text()
prereqs = source.split('bootstrap_stage="preparing GCC prerequisites"', 1)[1]
prereqs = prereqs.split('target_tool_env=(', 1)[0]
assert 'gcc_prereq_args=(--no-isl)' in prereqs
assert 'gcc_prereq_args+=(--no-gettext)' in prereqs
assert 'gcc_make_args+=(WHP_GCC_DOCS=no)' in prereqs
stage = source.split('bootstrap_stage="configuring and building GCC"', 1)[1]
stage = stage.split('bootstrap_stage="validating complete staged', 1)[0]
for flag in ('--enable-languages=c', '--disable-libstdcxx',
             '--disable-bootstrap', '--disable-lto', '--disable-nls',
             '--disable-threads', '--without-headers'):
    assert flag in stage, flag
assert 'all-gcc' in stage and 'install-gcc' in stage
assert 'all-target-libgcc' not in stage
assert stage.count('"${gcc_make_args[@]}"') == 2
assert 'CXX_FOR_BUILD=$toolchain_cxx_for_build' in stage
PY

printf 'OpenBIOS build prerequisites: verified\n'
