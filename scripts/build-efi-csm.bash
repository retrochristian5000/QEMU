#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Generate an isolated IA32 OVMF + SeaBIOS CSM compatibility firmware.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
edk=$root/roms/edk2-csm
bios=$root/roms/seabios
out=${1:?usage: build-efi-csm.bash OUTPUT-DIRECTORY}
mkdir -p "$out"
out=$(cd "$out" && pwd)
jobs=${WHP_JOBS:-2}

# Never accidentally use the modern source pin or an arbitrary checkout.
expected_edk=$(git -C "$root" ls-tree HEAD roms/edk2-csm | awk '{print $3}')
expected_bios=$(git -C "$root" ls-tree HEAD roms/seabios | awk '{print $3}')
test -n "$expected_edk" && test -n "$expected_bios"
test "$(git -C "$edk" rev-parse HEAD)" = "$expected_edk"
test "$(git -C "$bios" rev-parse HEAD)" = "$expected_bios"
test -f "$edk/OvmfPkg/OvmfPkgIa32.dsc"
test -f "$edk/OvmfPkg/Csm/Csm16/Csm16.inf"

# Separate generated state, not the user's existing SeaBIOS configuration.
work=$(mktemp -d "$out/.efi-csm.XXXXXX")
csm_input=$edk/OvmfPkg/Csm/Csm16/Csm16.bin
if [[ -e "$csm_input" ]]; then
    echo "Refusing to overwrite an existing Csm16.bin" >&2
    rmdir "$work"
    exit 1
fi
cleanup() { rm -f "$csm_input"; rm -rf "$work"; }
trap cleanup EXIT
mkdir -p "$work/seabios"
cat > "$work/seabios.config" <<'CONFIG'
CONFIG_CSM=y
CONFIG_QEMU_HARDWARE=y
CONFIG_ROM_SIZE=128
# CONFIG_BUILD_VGABIOS is not set
CONFIG
make -C "$bios" OUT="$work/seabios/" KCONFIG_CONFIG="$work/seabios.config" olddefconfig
grep -Fx CONFIG_CSM=y "$work/seabios.config"
grep -Fx CONFIG_QEMU_HARDWARE=y "$work/seabios.config"
make -C "$bios" OUT="$work/seabios/" KCONFIG_CONFIG="$work/seabios.config" -j"$jobs"
test -s "$work/seabios/Csm16.bin"
cp "$work/seabios/Csm16.bin" "$csm_input"

# Upstream EDK2 Csm16.inf embeds the binary when CSM_ENABLE is defined.
(
    cd "$edk"
    unset WORKSPACE EDK_TOOLS_PATH PACKAGES_PATH CONF_PATH
    set +u
    source edksetup.sh
    set -u
    make -C BaseTools -j"$jobs"
    build -a IA32 -t GCC5 -b RELEASE -p OvmfPkg/OvmfPkgIa32.dsc \
        -D CSM_ENABLE=TRUE -D SECURE_BOOT_ENABLE=FALSE \
        -D FD_SIZE_4MB -n "$jobs"
)
fv=$edk/Build/OvmfIa32/RELEASE_GCC5/FV
test "$(wc -c < "$fv/OVMF.fd")" -eq 4194304
test -s "$fv/OVMF_CODE.fd" && test -s "$fv/OVMF_VARS.fd"
for pair in "OVMF.fd:edk2-ia32-csm.fd" \
            "OVMF_CODE.fd:edk2-ia32-csm-code.fd" \
            "OVMF_VARS.fd:edk2-ia32-csm-vars.fd"; do
    cp "$fv/${pair%%:*}" "$work/${pair#*:}"
    mv "$work/${pair#*:}" "$out/${pair#*:}"
done
cp "$work/seabios/Csm16.bin" "$out/Csm16.bin"
printf 'EDK2 %s\nSeaBIOS %s\n' "$expected_edk" "$expected_bios" > "$out/sources.txt"
