#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
base="$ROOT/scripts/bootstrap-powerpc-clang-base.bash"

validation="$(awk '
    /bootstrap_stage="validating Clang integrated assembler substitution"/ { in_validation=1 }
    in_validation { print }
    in_validation && /printf '\''%s\\n'\'' "\$expected_marker"/ { exit }
' "$base")"

for required in \
    'smoke_header="$(LC_ALL=C "$llvm_readelf" -hW "$smoke_dir/smoke.o")"' \
    'smoke_sections="$(LC_ALL=C "$llvm_readelf" -SW "$smoke_dir/smoke.o")"' \
    'smoke64_header="$(LC_ALL=C "$llvm_readelf" -hW "$smoke_dir/smoke64.o")"'; do
    if ! grep -Fq "$required" <<< "$validation"; then
        printf 'error: Clang validation does not capture llvm-readelf output safely: %s\n' \
            "$required" >&2
        exit 1
    fi
done

if grep -Eq '\$llvm_readelf"[[:space:]]+-hW?[[:space:]].*\|[[:space:]]*$' <<< "$validation" ||
   grep -Eq '\$llvm_readelf"[[:space:]]+-SW[[:space:]].*\|[[:space:]]*$' <<< "$validation"; then
    printf '%s\n' \
        'error: Clang validation still pipes llvm-readelf directly into a matcher under pipefail.' >&2
    exit 1
fi

grep -Fq '<<< "$smoke_header"' <<< "$validation"
grep -Fq '<<< "$smoke_sections"' <<< "$validation"
grep -Fq '<<< "$smoke64_header"' <<< "$validation"

printf 'PowerPC Clang validation pipefail policy: verified\n'

# Exercise the actual publication block without building LLVM. The first
# install must work even when build/toolchains has never existed.
publication="$(awk '
    /grep -q.*Data:.*big endian.*smoke64_header/ { publishing=1; next }
    /bootstrap_stage="completed"/ { exit }
    publishing { print }
' "$base")"
[[ -n "$publication" ]]
fixture="$(mktemp -d)"
trap 'rm -rf "$fixture"' EXIT

publish_fixture() (
    TOOLCHAIN_DIR="$fixture/prefix with spaces/build/toolchains/powerpc-elf"
    stage_root="$fixture/staging"
    staged_toolchain="$stage_root/install"
    expected_marker=new
    mkdir -p "$staged_toolchain/bin"
    printf '%s\n' new > "$staged_toolchain/bin/compiler"
    if [[ "${1:-}" == fail ]]; then
        mv() {
            if [[ "$1" == "$staged_toolchain" ]]; then
                return 1
            fi
            command mv "$@"
        }
    fi
    eval "$publication"
)
prefix="$fixture/prefix with spaces/build/toolchains/powerpc-elf"
publish_fixture
[[ "$(cat "$prefix/bin/compiler")" == new ]]
[[ "$(cat "$prefix/.whp-powerpc-toolchain")" == new ]]
[[ ! -e "$fixture/staging" ]]
printf '%s\n' previous > "$prefix/bin/compiler"
# The explicit rollback must preserve the old install if the move fails.
if ( publish_fixture fail ); then
    printf '%s\n' 'error: failed publication unexpectedly succeeded' >&2
    exit 1
fi
[[ "$(cat "$prefix/bin/compiler")" == previous ]]
publish_fixture
[[ "$(cat "$prefix/bin/compiler")" == new ]]
[[ ! -e "$fixture/staging" ]]
[[ -z "$(find "$(dirname "$prefix")" -maxdepth 1 -name '*.old.*' -print)" ]]
printf 'PowerPC Clang staged publication: verified cold, rollback and replacement\n'
