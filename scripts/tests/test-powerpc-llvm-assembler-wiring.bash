#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
base="$ROOT/scripts/bootstrap-powerpc-clang-base.bash"
core="$ROOT/scripts/bootstrap-powerpc-clang-core.bash"
driver="$ROOT/scripts/whp-build/powerpc-clang-driver.bash"
mc_stage="$ROOT/scripts/bootstrap-powerpc-llvm-mc.bash"
nm_stage="$ROOT/scripts/bootstrap-powerpc-llvm-nm.bash"
strip_stage="$ROOT/scripts/bootstrap-powerpc-llvm-strip.bash"
orchestrator="$ROOT/scripts/bootstrap-powerpc-clang.bash"
build_openbios="$ROOT/scripts/build-openbios.bash"
meson_openbios="$ROOT/scripts/meson-build-openbios.bash"
configure_openbios="$ROOT/scripts/whp-build/configure-openbios.bash"
openbios_target="$ROOT/roms/openbios/Makefile.target"
openbios_rules="$ROOT/roms/openbios/config/xml/rules.xml"
openbios_objects="$ROOT/roms/openbios/config/xml/object.xsl"
openbios_ppc_build="$ROOT/roms/openbios/arch/ppc/build.xml"
openbios_libgcc_build="$ROOT/roms/openbios/libgcc/build.xml"
gitmodules="$ROOT/.gitmodules"

llvm_module="$(awk '
    /^\[submodule "toolchains\/llvm-project"\]$/ { in_llvm=1; next }
    /^\[submodule / { if (in_llvm) exit }
    in_llvm { print }
' "$gitmodules")"
llvm_branch="$(awk -F= '
    /^[[:space:]]*branch[[:space:]]*=/ {
        value=$2
        gsub(/^[[:space:]]+|[[:space:]]+$/, "", value)
        print value
        exit
    }
' <<< "$llvm_module")"
case "$llvm_branch" in
    ''|main) ;;
    *)
        printf 'error: LLVM submodule tracks a non-default branch: %s\n' "$llvm_branch" >&2
        exit 1
        ;;
esac
grep -Fq 'LLVM_GIT_REF="${POWERPC_LLVM_GIT_REF:-HEAD}"' "$base"
grep -Fq 'LLVM_GIT_COMMIT="${POWERPC_LLVM_GIT_COMMIT:-}"' "$base"

grep -Eq 'BOOTSTRAP_SCHEMA=[1-9][0-9]*' "$base"
grep -Fq 'GNU_BINUTILS=disabled' "$base"
grep -Fq 'SFRAME=disabled' "$base"
for binutils_token in BINUTILS_VERSION BINUTILS_URL BINUTILS_SHA256 \
                      binutils_src build-binutils --disable-gas libsframe; do
    if grep -Fq -- "$binutils_token" "$base"; then
        printf 'error: LLVM-only Clang base still references %s\n' \
            "$binutils_token" >&2
        exit 1
    fi
done
# The base installs this shared driver as the compiler entry point.
grep -Fq 'whp-build/powerpc-clang-driver.bash' "$base"
if grep -Fq -- '-fno-integrated-as' "$base" "$driver"; then
    printf 'error: PowerPC Clang wrapper still disables the integrated assembler\n' >&2
    exit 1
fi
grep -Fq -- '-fintegrated-as' "$driver"
if grep -Fq 'ln -sf "../../bin/${TOOLCHAIN_TARGET}-as" "$shim_dir/as"' "$base"; then
    printf 'error: base bootstrap still wires a private GNU assembler shim\n' >&2
    exit 1
fi

grep -Eq 'LLD_SCHEMA=[1-9][0-9]*' "$core"
grep -Fq 'ASSEMBLER=clang-integrated' "$core"
grep -Fq 'GNU_BINUTILS=disabled' "$core"
grep -Fq '"$clang" --target=powerpc-none-elf -c -x assembler' "$core"
if grep -Fq 'ld.bfd' "$core" || grep -Fq 'GNU ld' "$core"; then
    printf 'error: LLD stage still retains a GNU linker fallback\n' >&2
    exit 1
fi

if [[ -e "$ROOT/scripts/bootstrap-powerpc-llvm-as.sh" ]] ||
   grep -Fq 'bootstrap-powerpc-llvm-as.sh' "$orchestrator"; then
    printf 'error: obsolete standalone PowerPC as stage remains wired\n' >&2
    exit 1
fi
grep -Fq 'AS_SCHEMA=1' "$mc_stage"
grep -Fq 'ASSEMBLER=clang-integrated-mc' "$mc_stage"
grep -Fq 'GNU_AS=disabled' "$mc_stage"
grep -Fq -- '--target=powerpc-none-elf' "$mc_stage"
grep -Fq -- '-fintegrated-as' "$mc_stage"
grep -Fq -- '-c -x assembler' "$mc_stage"
grep -Fq 'OBJECT_ABI=ELF32-powerpc-big-endian' "$mc_stage"
grep -Fq 'smoke_header="$(LC_ALL=C "$llvm_readelf" -hW "$smoke_dir/smoke.o")"' "$mc_stage"
grep -Fq '<<< "$smoke_header"' "$mc_stage"
grep -Fq 'bootstrap-powerpc-llvm-mc.sh' "$orchestrator"
grep -Fq 'rm -f "$TOOLCHAIN_DIR/bin/${TOOLCHAIN_TARGET}-as"' "$orchestrator"
grep -Fq 'rm -f "$TOOLCHAIN_DIR/$TOOLCHAIN_TARGET/bin/as"' "$orchestrator"

grep -Fq 'CC     := $(TARGET)gcc' "$openbios_target"
grep -Fq '$(CC) $$EXTRACFLAGS $(TARGET_OBJECT_FLAGS) $(INCLUDES) $(DEPFLAGS) -c -o $@ $&lt;' \
    "$openbios_rules"
grep -Fq "document('rules.xml',.)//rule[@target=\$target][@entity='object']" \
    "$openbios_objects"
if grep -Fq '$(AS)' "$openbios_rules" ||
   grep -Fq 'AS     := $(TARGET)as' "$openbios_target"; then
    printf 'error: active OpenBIOS object graph still dispatches through standalone as\n' >&2
    exit 1
fi

grep -Fq '<object source="qemu/start.S"/>' "$openbios_ppc_build"
grep -Fq '<object source="qemu/switch.S"/>' "$openbios_ppc_build"
grep -Fq '<object source="timebase.S"/>' "$openbios_ppc_build"
grep -Fq '<object source="crtsavres.S" condition="PPC"/>' "$openbios_libgcc_build"

# Both compiler lanes publish a target "as". The LLVM one is a front end for
# Clang's integrated assembler, as verified above.
grep -Fq 'powerpc_tools=(gcc as ar ld nm strip ranlib)' "$build_openbios"
grep -Fq 'for tool in gcc as ar ld nm strip ranlib; do' "$meson_openbios"
grep -Fq 'POWERPC_TOOLCHAIN_COMPILER="${POWERPC_TOOLCHAIN_COMPILER:-gcc}"' \
    "$build_openbios"
grep -Fq 'compiler_mode="${POWERPC_TOOLCHAIN_COMPILER:-gcc}"' \
    "$meson_openbios"
grep -Fq 'compiler_mode="${POWERPC_TOOLCHAIN_COMPILER:-gcc}"' \
    "$configure_openbios"
grep -Fq 'bootstrap-powerpc-clang.sh' "$build_openbios"
if grep -Fq 'bash "$SOURCE_DIR/scripts/bootstrap-powerpc-toolchain.sh"' \
       "$build_openbios"; then
    printf 'error: standalone OpenBIOS still unconditionally selects GNU tools\n' >&2
    exit 1
fi
if grep -Fq 'compiler_mode" == clang && "$source_mode" != release' \
       "$meson_openbios" ||
   grep -Fq 'compiler_mode" == clang && "$source_mode" != release' \
       "$configure_openbios"; then
    printf 'error: LLVM submodule lane is still coupled to GNU source mode\n' >&2
    exit 1
fi

grep -Fq '"$clang" --target=powerpc-none-elf -c -x assembler' "$nm_stage"
grep -Fq '"$clang" --target=powerpc-none-elf -c -x assembler' "$strip_stage"
if grep -Fq 'public_as=' "$nm_stage" || grep -Fq 'public_as=' "$strip_stage"; then
    printf 'error: LLVM utility qualification moved to public as before its smoke\n' >&2
    exit 1
fi

bash "$ROOT/scripts/tests/test-powerpc-clang-base-pipefail.bash"
bash "$ROOT/scripts/tests/test-powerpc-llvm-mc-pipefail.bash"

printf 'PowerPC LLVM assembler wiring: verified\n'
