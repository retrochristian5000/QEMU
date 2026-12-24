#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT/scripts/whp-build/openbios-build-cache.bash"

meson_openbios="$ROOT/scripts/meson-build-openbios.bash"
grep -Fq 'openbios-build-cache.bash' "$meson_openbios"
grep -Fq 'whp_openbios_source_signature' "$meson_openbios"
grep -Fq 'OpenBIOS unchanged; reusing' "$meson_openbios"
grep -Fq 'whp_openbios_cache_write' "$meson_openbios"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
repo="$tmp/openbios"
mkdir -p "$repo"
git -C "$repo" init -q
git -C "$repo" config user.email test@example.invalid
git -C "$repo" config user.name test
printf 'one\n' > "$repo/tracked.txt"
git -C "$repo" add tracked.txt
git -C "$repo" commit -qm initial

sig1="$(whp_openbios_source_signature "$repo")"
printf 'two\n' > "$repo/tracked.txt"
sig2="$(whp_openbios_source_signature "$repo")"
[[ "$sig1" != "$sig2" ]] || {
    printf 'error: tracked OpenBIOS edit did not invalidate signature\n' >&2
    exit 1
}
git -C "$repo" checkout -q -- tracked.txt
printf 'extra\n' > "$repo/untracked.txt"
sig3="$(whp_openbios_source_signature "$repo")"
[[ "$sig1" != "$sig3" ]] || {
    printf 'error: untracked OpenBIOS edit did not invalidate signature\n' >&2
    exit 1
}

output="$tmp/openbios-ppc"
state="$tmp/state"
printf 'rom\n' > "$output"
whp_openbios_cache_write "$state" "$output" "$sig1"
whp_openbios_cache_is_fresh "$state" "$output" "$sig1" 0

printf 'corrupt\n' > "$output"
if whp_openbios_cache_is_fresh "$state" "$output" "$sig1" 0; then
    printf 'error: modified OpenBIOS output incorrectly reported a cache hit\n' >&2
    exit 1
fi
printf 'rom\n' > "$output"
whp_openbios_cache_write "$state" "$output" "$sig1"

if whp_openbios_cache_is_fresh "$state" "$output" "$sig1" 1; then
    printf 'error: forced OpenBIOS rebuild incorrectly reported a cache hit\n' >&2
    exit 1
fi
if whp_openbios_cache_is_fresh "$state" "$output" "$sig2" 0; then
    printf 'error: changed OpenBIOS signature incorrectly reported a cache hit\n' >&2
    exit 1
fi
rm -f "$output"
if whp_openbios_cache_is_fresh "$state" "$output" "$sig1" 0; then
    printf 'error: missing OpenBIOS output incorrectly reported a cache hit\n' >&2
    exit 1
fi

# The generated Meson environment must retain a tune independently of
# invocation-time compiler flags, and both cache layers must include it.
configure="$ROOT/scripts/whp-build/configure-openbios.bash"
driver="$ROOT/scripts/build-openbios.bash"
for tune in generic 750 7400 7450; do
    BUILD_DIR="$tmp/build" OPENBIOS_PPC_TUNE="$tune" bash "$configure"
    grep -Fxq "OPENBIOS_PPC_TUNE=$tune" "$tmp/build/.whp-openbios-meson.env"
    signature=$(cksum "$tmp/build/.whp-openbios-meson.env")
    if [[ "$tune" != generic ]]; then
        [[ "$signature" != "$previous" ]]
    fi
    previous="$signature"
done
cp "$tmp/build/.whp-openbios-meson.env" "$tmp/saved.env"
if BUILD_DIR="$tmp/build" OPENBIOS_PPC_TUNE='7400 -mcpu=970' bash "$configure"; then
    echo 'error: invalid OpenBIOS tune accepted' >&2
    exit 1
fi
cmp "$tmp/saved.env" "$tmp/build/.whp-openbios-meson.env"
grep -Fq 'OPENBIOS_PPC_TUNE=%s' "$meson_openbios"
grep -Fq 'OPENBIOS_PPC_TUNE=%s' "$driver"
grep -Fq 'OPENBIOS_PPC_TUNE="$OPENBIOS_PPC_TUNE"' "$meson_openbios"
grep -Fq 'OPENBIOS_PPC_TUNE="$OPENBIOS_PPC_TUNE"' "$driver"

# Execute the standalone driver's path selection without bootstrapping tools.
selection=$(sed -n '/^OPENBIOS_PPC_PROFILE=/,/^OPENBIOS_TOOLS_DIR=/p' "$driver")
for tune in generic 750 7400 7450; do
    for profile in pan ppc32-be; do
        (
            unset OPENBIOS_OUTPUT OPENBIOS_BUILD_DIR
            SOURCE_DIR="$tmp"
            OPENBIOS_PPC_PROFILE="$profile"
            OPENBIOS_PPC_TUNE="$tune"
            eval "$selection"
            case "$profile" in
                pan) expected_rom=openbios-ppc; expected_tree=openbios ;;
                *) expected_rom=openbios-ppc32-be; expected_tree=openbios-ppc32-be ;;
            esac
            if [[ "$tune" != generic ]]; then
                expected_rom+="-tuned-$tune"
                expected_tree+="-tuned-$tune"
            fi
            [[ "$OPENBIOS_OUTPUT" == "$tmp/build/pc-bios/$expected_rom" ]]
            [[ "$OPENBIOS_BUILD_DIR" == "$tmp/build/$expected_tree" ]]
        )
    done
done

printf 'OpenBIOS incremental cache and CPU tune guards: verified\n'
