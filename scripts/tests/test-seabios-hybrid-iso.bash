#!/usr/bin/env bash
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
config_tool="$root/scripts/whp-config/config.py"
prepare="$root/scripts/whp-build/prepare-seabios-grub.bash"
targets="$root/scripts/whp-build/build-targets.bash"
meson="$root/pc-bios/meson.build"
iso_builder="$root/scripts/build-seabios-hybrid-iso.sh"
iso_implementation="$root/roms/seabios/scripts/build-seabios-hybrid-iso.bash"
bootstrap_test="$root/scripts/tests/test-i386-efi-grub-bootstrap.bash"

menu_dump="$(python3 "$config_tool" --dump-menu)"
grep -Fq 'BUILD_SEABIOS_HYBRID_ISO=n' <<<"$menu_dump"
grep -Fq "Option('BUILD_SEABIOS_HYBRID_ISO', 'Firmware', 'Build hybrid x86 UEFI SeaBIOS ISO', 'bool', 'n')" "$config_tool"
grep -Fq 'BUILD_SEABIOS_HYBRID_ISO' "$prepare"
grep -Fq '.whp-seabios-hybrid-iso.env' "$prepare"
grep -Fq "printf 'SEABIOS_BUILD_ROOT=%q" "$prepare"
grep -Fq 'GRUB_I386_MKIMAGE' "$prepare"
grep -Fq 'GRUB_X86_64_MKIMAGE' "$prepare"
grep -Fq 'GRUB_I386_MODULE_DIR' "$prepare"
grep -Fq 'GRUB_X86_64_MODULE_DIR' "$prepare"
grep -Fq 'GRUB_I386_INSTALL_PREFIX' "$prepare"
grep -Fq 'GRUB_X86_64_INSTALL_PREFIX' "$prepare"
grep -Fq 'GRUB_I386_BOOTSTRAP' "$prepare"
grep -Fq 'bootstrap-i386-efi-grub.sh' "$prepare"
grep -Fq 'HOMEBREW_PREFIX' "$prepare"
grep -Fq 'BUILD_SEABIOS_HYBRID_ISO' "$targets"
grep -Fq 'whp-seabios-hybrid-iso' "$meson"
[[ -f "$iso_builder" ]] || {
    printf 'hybrid SeaBIOS ISO builder is missing: %s\n' "$iso_builder" >&2
    exit 1
}
[[ -f "$bootstrap_test" ]] || {
    printf 'IA32 EFI GRUB bootstrap test is missing: %s\n' "$bootstrap_test" >&2
    exit 1
}
# The dedicated GRUB workflow runs the separate bootstrap test. Keep this
# ISO test independent of host compilers and Make selection.

grep -Fq 'i386-efi-grub-mkimage' "$iso_implementation"
grep -Fq 'x86_64-elf-grub-mkimage' "$iso_implementation"
grep -Fq 'GRUB_I386_MODULE_DIR' "$iso_implementation"
grep -Fq 'GRUB_X86_64_MODULE_DIR' "$iso_implementation"
grep -Fq 'GRUB_I386_INSTALL_PREFIX' "$iso_implementation"
grep -Fq 'GRUB_X86_64_INSTALL_PREFIX' "$iso_implementation"
grep -Fq 'brew --prefix "$formula"' "$iso_implementation"
grep -Fq 'moddep.lst' "$iso_implementation"
grep -Fq 'i386-none-elf i386-efi' "$iso_implementation"
grep -Fq 'x86_64-efi' "$iso_implementation"
grep -Fq 'BOOTIA32.EFI' "$iso_implementation"
grep -Fq 'BOOTX64.EFI' "$iso_implementation"
grep -Fq 'verify_seabios_payload' "$iso_implementation"
grep -Fq 'verify_efi_image' "$iso_implementation"
grep -Fq '0x014c 0x010b BOOTIA32.EFI' "$iso_implementation"
grep -Fq '0x8664 0x020b BOOTX64.EFI' "$iso_implementation"
grep -Fq 'EFI/efiboot.img' "$iso_implementation"
grep -Fq 'seabios-grub/vgabios.bin' "$iso_implementation"
grep -Fq 'set gfxpayload=keep' "$iso_implementation"
grep -Fq 'name=vgaroms/whp-grub-framebuffer.rom' "$iso_implementation"
grep -Fq -- '-efi-boot-part' "$iso_implementation"
grep -Fq -- '--efi-boot-image' "$iso_implementation"
if grep -Fq 'lib/i686-elf/grub/i386-efi' "$prepare"; then
    printf 'preparation still records the obsolete Homebrew i686 module path\n' >&2
    exit 1
fi

# The format-level mock/real media checks live with the firmware.
WHP_ISO_BUILDER="$iso_builder" bash "$root/roms/seabios/scripts/test-grub-iso.bash"

scratch="$(mktemp -d "${TMPDIR:-/tmp}/seabios-hybrid-routing.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
mkdir -p "$scratch/bin"
cat > "$scratch/bin/ninja" <<'SCRIPT'
#!/bin/sh
printf '%s\n' "$@" > "$WHP_ISO_TEST_TARGET_LOG"
SCRIPT
chmod +x "$scratch/bin/ninja"

BUILD_DIR="$scratch/qemu-build" \
BUILD_TARGETS=qemu-img \
BUILD_OPENBIOS=0 \
BUILD_SEABIOS=0 \
BUILD_SEABIOS_GRUB=0 \
BUILD_SEABIOS_HYBRID_ISO=1 \
INSTALL=0 JOBS=1 RUN_TESTS=0 \
NINJA_CMD="$scratch/bin/ninja" MAKE_CMD= \
WHP_ISO_TEST_TARGET_LOG="$scratch/target.log" \
bash -c 'set -euo pipefail; source "$1"; whp_build_targets' _ "$targets"
grep -Fxq 'whp-seabios-hybrid-iso' "$scratch/target.log"

printf 'QEMU hybrid ISO routing to pinned X86-Firmware: verified\n'
