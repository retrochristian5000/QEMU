#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT/scripts/whp-build/gnu-make.bash"

scratch="$(mktemp -d "${TMPDIR:-/tmp}/openbios-prerequisites.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
mkdir -p "$scratch/bin" "$scratch/tool dir"
real_make="$(whp_find_gnu_make)"

# Discovery runs a recipe as well as reading the version banner, so a stand-in
# reports the requested version and hands everything else to the real tool.
write_gnu_make()
{
    printf '#!/bin/sh\ncase "$*" in --version) echo "GNU Make %s" ;; *) exec "%s" "$@" ;; esac\n' \
        "$2" "$real_make" > "$1"
    chmod +x "$1"
}

cat > "$scratch/bin/make" <<'SH'
#!/bin/sh
printf '%s\n' 'bmake-20200710'
SH
chmod +x "$scratch/bin/make"
write_gnu_make "$scratch/bin/gmake" 4.4.1

resolved="$(PATH="$scratch/bin" whp_find_gnu_make)"
[[ "$resolved" == "$scratch/bin/gmake" ]]

rm -f "$scratch/bin/gmake"
if PATH="$scratch/bin" whp_find_gnu_make >/dev/null 2>&1; then
    printf 'error: BSD make was accepted as GNU Make\n' >&2
    exit 1
fi

write_gnu_make "$scratch/tool dir/make" 3.82
resolved="$(whp_resolve_gnu_make "$scratch/tool dir/make")"
[[ "$resolved" == "$scratch/tool dir/make" ]]

printf '#!/bin/sh\necho "GNU Make 4.4.1"\n' > "$scratch/tool dir/banner-only"
chmod +x "$scratch/tool dir/banner-only"
if whp_resolve_gnu_make "$scratch/tool dir/banner-only" >/dev/null 2>&1; then
    printf 'error: a make that cannot run recipes was accepted\n' >&2
    exit 1
fi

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

# Direct and Meson builds must tokenize the ROM with the same pinned revision.
fcode_pins="$(
    for script in \
        "$ROOT/scripts/build-openbios.bash" \
        "$ROOT/scripts/meson-build-openbios.bash"; do
        grep -Fq 'https://github.com/retrochristian5000/fcode-utils.git' "$script" || exit 1
        sed -nE 's/^FCODE_UTILS_REV="\$\{FCODE_UTILS_REV:-([0-9a-f]{40})\}"$/\1/p' "$script"
    done
)"
if [[ "$(wc -l <<< "$fcode_pins")" -ne 2 || "$(sort -u <<< "$fcode_pins" | wc -l)" -ne 1 ]]; then
    printf 'error: OpenBIOS builds disagree on the fcode-utils revision:\n%s\n' "$fcode_pins" >&2
    exit 1
fi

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
