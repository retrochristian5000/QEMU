#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Verify ARM64e ThinLTO native output and PAC fixups using the pinned LLVM.
set -euo pipefail
if [[ $# != 6 ]]; then
    echo 'usage: test-lld-arm64e-thinlto.bash <ld64.lld> <opt> <llvm-readobj> <llvm-objdump> <llvm-lto2> <llvm-lto>' >&2
    exit 2
fi
ld="$1"
opt="$2"
readobj="$3"
objdump="$4"
lto2="$5"
legacy_lto="$6"
for tool in "$ld" "$opt" "$readobj" "$objdump" "$lto2" "$legacy_lto"; do
    [[ -x "$tool" ]] || { echo "missing LLVM tool: $tool" >&2; exit 1; }
done

fixture="llvm-project/lld/test/MachO/thinlto-arm64e-abi.ll"
[[ -f "$fixture" ]] || { echo "missing pinned ThinLTO fixture: $fixture" >&2; exit 1; }
work="$(mktemp -d "${TMPDIR:-/tmp}/whp-arm64e-thinlto.XXXXXX")"
trap 'rm -rf "$work"' EXIT

awk -v dir="$work" '
    /^;--- / {file=$2; next}
    file!="" {print > (dir "/" file)}
' "$fixture"

for name in auth impl arm64; do
    "$opt" -module-summary "$work/$name.ll" -o "$work/$name.o"
    # Examine the actual serialized bitcode, not only the source fixture.
    # A matching final Mach-O subtype alone cannot prove PAC IR survived.
    "$opt" -S "$work/$name.o" -o "$work/$name.roundtrip.ll"
    case "$name" in
        auth|impl)
            grep -Fq 'target triple = "arm64e-apple-macosx13.0.0"' \
                "$work/$name.roundtrip.ll" || {
                echo "ARM64e bitcode lost its target triple: $name" >&2
                exit 1
            }
            grep -Fq '!"ptrauth.abi-version"' "$work/$name.roundtrip.ll" || {
                echo "ARM64e bitcode lost its pointer-authentication ABI flag: $name" >&2
                exit 1
            }
            grep -Fq 'i32 0, i1 false' "$work/$name.roundtrip.ll" || {
                echo "ARM64e bitcode lost its userland ABI version: $name" >&2
                exit 1
            }
            ;;
        arm64)
            grep -Fq 'target triple = "arm64-apple-macosx13.0.0"' \
                "$work/$name.roundtrip.ll" || {
                echo 'ordinary ARM64 bitcode target triple changed' >&2
                exit 1
            }
            if grep -Fq '!"ptrauth.abi-version"' "$work/$name.roundtrip.ll"; then
                echo 'ordinary ARM64 bitcode gained ARM64e PAC ABI metadata' >&2
                exit 1
            fi
            ;;
    esac
done
# Verify the actual ARM64e bitcode also retains the operations that require
# authenticated function pointers; module flags alone do not prove this.
grep -Fq 'ptr ptrauth (ptr @_whp_target, i32 0)' "$work/auth.roundtrip.ll"
grep -Fq '"ptrauth"(i32 0, i64 0)' "$work/auth.roundtrip.ll"
grep -Fq '"ptrauth-calls"' "$work/auth.roundtrip.ll"

"$ld" -arch arm64e -platform_version macos 13.0 13.0 \
    -dylib -fixup_chains -object_path_lto "$work/generated" \
    -cache_path_lto "$work/cache" \
    "$work/auth.o" "$work/impl.o" -o "$work/libauth.dylib"

# LLVM writes individual native outputs under the architecture-specific name.
[[ -s "$work/generated/1.arm64e.lto.o" ]] || {
    echo 'missing ARM64e ThinLTO native object' >&2
    exit 1
}
"$readobj" --file-headers "$work/generated/1.arm64e.lto.o" >"$work/headers.txt"
grep -Fq 'CpuSubType: CPU_SUBTYPE_ARM64E (0x2)' "$work/headers.txt"
grep -Fq 'CpuSubTypeCapabilities: 0x80000000' "$work/headers.txt"
grep -Fq 'PointerAuthABI: Userland' "$work/headers.txt"
grep -Fq 'PointerAuthABIVersion: 0' "$work/headers.txt"

"$objdump" --macho --chained-fixups "$work/libauth.dylib" >"$work/fixups.txt"
grep -Fq 'DYLD_CHAINED_PTR_ARM64E_USERLAND24' "$work/fixups.txt"
"$readobj" --relocations "$work/generated/1.arm64e.lto.o" >"$work/relocs.txt"
grep -Fq 'ARM64_RELOC_AUTHENTICATED_POINTER' "$work/relocs.txt" || {
    cat "$work/relocs.txt" >&2
    echo 'ThinLTO lost ARM64e authenticated pointer relocation' >&2
    exit 1
}

# Inspect the optimized caller itself. A relocation and an ARM64e header
# can both be correct while a remaining indirect C++-style call is unsigned.
# Keep checks symbol-scoped so unrelated functions cannot mask a regression.
audit_thinlto_indirect_call()
{
    local binary="$1"
    local label="$2"
    local disasm="$work/$label-indirect.txt"
    # Mach-O prefixes the IR name _whp_indirect with another underscore.
    "$objdump" -d --disassemble-symbols=__whp_indirect "$binary" >"$disasm"
    if ! grep -Fq '<__whp_indirect>:' "$disasm"; then
        echo "$label: ThinLTO lost the authenticated-call test function" >&2
        exit 1
    fi
    if grep -Eiq '[[:space:]](blr|br)[[:space:]]+x[0-9]+' "$disasm"; then
        cat "$disasm" >&2
        echo "$label: ThinLTO emitted an unsigned indirect branch" >&2
        exit 1
    fi
    # This fixture loads a mutable authenticated callback, so its indirect
    # call cannot be devirtualized into a known direct target.
    # A zero discriminator selects the "z" instruction forms.
    if ! grep -Eiq '[[:space:]](blraa|blrab|braa|brab)z?[[:space:]]' "$disasm"; then
        cat "$disasm" >&2
        echo "$label: ThinLTO lost authenticated indirect-call codegen" >&2
        exit 1
    fi
}

audit_thinlto_indirect_call "$work/libauth.dylib" cold

# Re-link with a populated ThinLTO cache, so cached objects get the same PAC ABI.
"$ld" -arch arm64e -platform_version macos 13.0 13.0 \
    -dylib -fixup_chains -cache_path_lto "$work/cache" \
    "$work/auth.o" "$work/impl.o" -o "$work/libauth-cached.dylib"
"$objdump" --macho --chained-fixups "$work/libauth-cached.dylib" > "$work/cached.txt"
grep -Fq 'DYLD_CHAINED_PTR_ARM64E_USERLAND24' "$work/cached.txt"
audit_thinlto_indirect_call "$work/libauth-cached.dylib" cached

# A regular ARM64 dylib can be a runtime import but ARM64 bitcode cannot be
# compiled as ARM64e. Test the inverse boundary too.
for target in arm64e arm64; do
    if [[ "$target" == arm64e ]]; then
        bitcode="$work/arm64.o"
        expected='arm64e output requires arm64e bitcode'
    else
        bitcode="$work/auth.o"
        expected='arm64e bitcode is incompatible with an arm64 output'
    fi
    if "$ld" -arch "$target" -platform_version macos 13.0 13.0 \
        -dylib "$bitcode" -o "$work/rejected-$target.dylib" \
        > "$work/rejection.log" 2>&1; then
        echo "LLD incorrectly accepted a ThinLTO ABI mismatch ($target)" >&2
        exit 1
    fi
    grep -Fq "$expected" "$work/rejection.log" || {
        cat "$work/rejection.log" >&2
        exit 1
    }
done

"$ld" -arch arm64 -platform_version macos 13.0 13.0 \
    -dylib "$work/arm64.o" -o "$work/libarm64.dylib"
"$readobj" --file-headers "$work/libarm64.dylib" >"$work/plain-headers.txt"
grep -Fq 'CpuSubType: CPU_SUBTYPE_ARM64_ALL (0x0)' "$work/plain-headers.txt"
# The shared LLVM LTO engine is also used by clients other than ld64.lld.
# Test it directly, including reversal of the input module order.
shared_fixture="llvm-project/llvm/test/ThinLTO/AArch64/darwin-arm64e-abi-mix.ll"
[[ -f "$shared_fixture" ]] || {
    echo "missing shared ThinLTO ARM64e regression" >&2
    exit 1
}
mkdir -p "$work/lto-shared"
awk -v dir="$work/lto-shared" '
    /^;--- / {file=$2; next}
    file!="" {print > (dir "/" file)}
' "$shared_fixture"
for target in arm64 arm64e arm64e-x1; do
    "$opt" -thinlto-bc "$work/lto-shared/$target.ll" -o "$work/lto-shared/$target.bc"
done
# Both LTO frontends must reject mixing a plain ARM64 module with either
# ARM64e variant, independent of input ordering. No backend target is invoked
# for x1, which remains an object-metadata-only subtype.
for variant in arm64e arm64e-x1; do
    # LTO resolutions name Mach-O symbols, not their IR spellings.
    case "$variant" in
        arm64e) symbol=_auth_entry ;;
        arm64e-x1) symbol=_x1_entry ;;
    esac
    for order in forward reverse; do
        if [[ "$order" == forward ]]; then
            first=arm64
            second="$variant"
        else
            first="$variant"
            second=arm64
        fi
        case_name="$variant-$order"
        if "$lto2" run "$work/lto-shared/$first.bc" \
                "$work/lto-shared/$second.bc" \
                -o "$work/lto-shared/$case_name" \
                -r="$work/lto-shared/arm64.bc,_plain_entry,px" \
                -r="$work/lto-shared/$variant.bc,$symbol,px" \
                >"$work/lto-shared/$case_name-modern.log" 2>&1; then
            echo "modern ThinLTO accepted mixed Darwin ARM64 ABIs: $case_name" >&2
            exit 1
        fi
        grep -Fq 'cannot mix Darwin arm64 and arm64e bitcode in one LTO link' \
            "$work/lto-shared/$case_name-modern.log" || {
            cat "$work/lto-shared/$case_name-modern.log" >&2
            exit 1
        }

        if "$legacy_lto" -thinlto-action=run \
                "$work/lto-shared/$first.bc" "$work/lto-shared/$second.bc" \
                >"$work/lto-shared/$case_name-legacy.log" 2>&1; then
            echo "legacy ThinLTO accepted mixed Darwin ARM64 ABIs: $case_name" >&2
            exit 1
        fi
        grep -Fq 'cannot mix Darwin arm64 and arm64e bitcode in one ThinLTO link' \
            "$work/lto-shared/$case_name-legacy.log" || {
            cat "$work/lto-shared/$case_name-legacy.log" >&2
            exit 1
        }
    done
done
echo 'ARM64e ThinLTO PAC, native ABI, caching, and modern/legacy cross-ABI guards: passed'
