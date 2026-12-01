#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

SOURCE_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_SYSTEM_DIR="$SOURCE_DIR/scripts/whp-build"
work_dir="$(mktemp -d)"
trap 'rm -rf "$work_dir"' EXIT

cat > "$work_dir/fake-ninja" <<'RUNNER'
#!/bin/sh
printf '%s\n' "$@" > "$WHP_TEST_RUNNER_ARGS"
printf '%s\n' "${WHP_OPENBIOS_EDGE_JOBS:-unset}" > "$WHP_TEST_EDGE_JOBS"
RUNNER
chmod +x "$work_dir/fake-ninja"

source "$BUILD_SYSTEM_DIR/build-targets.bash"

export WHP_TEST_RUNNER_ARGS="$work_dir/runner-args"
BUILD_DIR="$work_dir/build"
mkdir -p "$BUILD_DIR"
JOBS=4
export WHP_TEST_EDGE_JOBS="$work_dir/edge-jobs"
export WHP_OPENBIOS_EDGE_JOBS=99
RUN_TESTS=0
INSTALL_AFTER_BUILD=0
NINJA_CMD="$work_dir/fake-ninja"
MAKE_CMD=
INSTALL=0
BUILD_TARGETS=all
BUILD_OPENBIOS=1
BUILD_SEABIOS=0
BUILD_SEABIOS_GRUB=0
BUILD_SEABIOS_HYBRID_ISO=0
QEMU_X86_FAMILY_LINK=0
QEMU_HOST_MODULES=0
INSTALL_RUNTIME_BASH=0

whp_build_targets qemu-system-ppc

grep -Fxq qemu-system-ppc "$WHP_TEST_RUNNER_ARGS"
grep -Fxq whp-openbios-ppc "$WHP_TEST_RUNNER_ARGS"

[[ "$(cat "$WHP_TEST_EDGE_JOBS")" == 1 ]]

whp_build_targets qemu-system-i386 qemu-system-ppc
for target in qemu-system-i386 qemu-system-ppc whp-openbios-ppc; do
    grep -Fxq "$target" "$WHP_TEST_RUNNER_ARGS"
done
[[ "$(cat "$WHP_TEST_EDGE_JOBS")" == 1 ]]

whp_build_targets all
[[ "$(cat "$WHP_TEST_EDGE_JOBS")" == 1 ]]

whp_build_targets whp-openbios-ppc
[[ "$(cat "$WHP_TEST_EDGE_JOBS")" == 4 ]]
[[ "$WHP_OPENBIOS_EDGE_JOBS" == 99 ]]

INSTALL_AFTER_BUILD=1 whp_build_targets whp-openbios-ppc
[[ "$(cat "$WHP_TEST_EDGE_JOBS")" == 1 ]]
grep -Fxq install "$WHP_TEST_RUNNER_ARGS"

# Exercise the actual adapter's budget block without starting a toolchain.
awk '/^# The configured JOBS value/{emit=1} emit{print}
     /^export POWERPC_LLVM_LINK_JOBS$/{exit}' \
    "$SOURCE_DIR/scripts/meson-build-openbios.bash" > "$work_dir/budget.bash"
[[ -s "$work_dir/budget.bash" ]]
check_budget()
{
    local allocation="$1" link_jobs="$2" expected="$3"
    local actual
    actual="$(WHP_OPENBIOS_EDGE_JOBS="$allocation" \
        POWERPC_LLVM_LINK_JOBS="$link_jobs" JOBS=99 \
        bash -c 'set -eu; source "$1"; printf "%s:%s" "$JOBS" "$POWERPC_LLVM_LINK_JOBS"' \
        _ "$work_dir/budget.bash")" || return 1
    [[ "$actual" == "$expected" ]]
}
check_budget '' '' 1:1
check_budget 1 8 1:1
check_budget 4 2 4:2
check_budget 4 8 4:4
check_budget 4 1 4:1
if check_budget 0 2 0:0 2>/dev/null; then
    printf 'error: adapter accepted a zero edge budget\n' >&2
    exit 1
fi
if check_budget 4 invalid 4:invalid 2>/dev/null; then
    printf 'error: adapter accepted an invalid LLVM link budget\n' >&2
    exit 1
fi

# The portable launcher must follow the same policy without changing the
# process environment used by later steps.
python3 - "$SOURCE_DIR/scripts/whp-build/portable-build.py" <<'PY'
import ast
import os
import sys
from typing import Dict, List

with open(sys.argv[1], encoding='utf-8') as source:
    tree = ast.parse(source.read())
node = next(n for n in tree.body if isinstance(n, ast.FunctionDef)
            and n.name == 'openbios_edge_environment')
exec(compile(ast.Module(body=[node], type_ignores=[]), sys.argv[1], 'exec'))
for targets, expected in ((['whp-openbios-ppc'], '4'),
                          (['all'], '1'),
                          (['qemu-system-i386', 'qemu-system-ppc'], '1'),
                          (['whp-openbios-ppc', 'modules'], '1'),
                          (['install'], '1')):
    assert openbios_edge_environment(targets, '4')['WHP_OPENBIOS_EDGE_JOBS'] == expected
assert os.environ['WHP_OPENBIOS_EDGE_JOBS'] == '99'
PY

printf 'WHP PowerPC firmware companion and nested job budget: verified\n'
