
vgabios_variants := stdvga cirrus vmware qxl isavga virtio bochs-display ramfb ati
vgabios_targets  := $(subst -isavga,,$(patsubst %,vgabios-%.bin,$(vgabios_variants)))
pxerom_variants  := e1000 e1000e eepro100 ne2k_pci pcnet rtl8139 virtio vmxnet3
pxerom_targets   := 8086100e 808610d3 80861209 10500940 10222000 10ec8139 1af41000 15ad07b0

pxe-rom-e1000    efi-rom-e1000    : VID := 8086
pxe-rom-e1000    efi-rom-e1000    : DID := 100e
pxe-rom-e1000e   efi-rom-e1000e   : VID := 8086
pxe-rom-e1000e   efi-rom-e1000e   : DID := 10d3
pxe-rom-eepro100 efi-rom-eepro100 : VID := 8086
pxe-rom-eepro100 efi-rom-eepro100 : DID := 1209
pxe-rom-ne2k_pci efi-rom-ne2k_pci : VID := 1050
pxe-rom-ne2k_pci efi-rom-ne2k_pci : DID := 0940
pxe-rom-pcnet    efi-rom-pcnet    : VID := 1022
pxe-rom-pcnet    efi-rom-pcnet    : DID := 2000
pxe-rom-rtl8139  efi-rom-rtl8139  : VID := 10ec
pxe-rom-rtl8139  efi-rom-rtl8139  : DID := 8139
pxe-rom-virtio   efi-rom-virtio   : VID := 1af4
pxe-rom-virtio   efi-rom-virtio   : DID := 1000
pxe-rom-vmxnet3  efi-rom-vmxnet3  : VID := 15ad
pxe-rom-vmxnet3  efi-rom-vmxnet3  : DID := 07b0

#
# cross compiler auto detection
#
path := $(subst :, ,$(PATH))
system := $(shell uname -s | tr "A-Z" "a-z")

# first find cross binutils in path
find-cross-ld = $(firstword $(wildcard $(patsubst %,%/$(1)-*$(system)*-ld,$(path))))
# then check we have cross gcc too
find-cross-gcc = $(firstword $(wildcard $(patsubst %ld,%gcc,$(call find-cross-ld,$(1)))))
# finally strip off path + toolname so we get the prefix
find-cross-prefix = $(subst gcc,,$(notdir $(call find-cross-gcc,$(1))))

aarch64_cross_prefix := $(call find-cross-prefix,aarch64)
arm_cross_prefix := $(call find-cross-prefix,arm)
alpha_cross_prefix := $(call find-cross-prefix,alpha)
powerpc64_cross_prefix := $(call find-cross-prefix,powerpc64)
powerpc_cross_prefix := $(call find-cross-prefix,powerpc)
x86_64_cross_prefix := $(call find-cross-prefix,x86_64)
riscv32_cross_prefix := $(call find-cross-prefix,riscv32)
riscv64_cross_prefix := $(call find-cross-prefix,riscv64)
# Prefer a verified GNU ELF suite for direct Make and managed builds.
# Keep explicit prefixes (including an empty native prefix) as overrides.
seabios_tools := gcc cpp as ld objcopy objdump strip
seabios_complete_prefix = $(if $(shell for tool in $(seabios_tools); do \
    tool_path=$$(command -v "$(1)$$tool") && test -x "$$tool_path" || exit 1; \
    done; printf yes),$(1))
ifeq ($(origin SEABIOS_CROSS_PREFIX),undefined)
SEABIOS_CROSS_PREFIX := $(shell bash "$(dir $(lastword $(MAKEFILE_LIST)))../scripts/whp-build/find-seabios-gnu.bash" 2>/dev/null)
ifeq ($(SEABIOS_CROSS_PREFIX),)
ifneq ($(filter bios vgabios seavgabios% seabios-% build-seabios-config-% ide-option-rom,$(MAKECMDGOALS)),)
$(error No GNU ELF32/i386 toolchain found; install GCC/binutils or set SEABIOS_CROSS_PREFIX)
endif
endif
endif
SEABIOS_SOURCE_DIR ?= $(abspath seabios)
SEABIOS_HOSTCC ?= cc
SEABIOS_OUTPUT_DIR ?= ../build/pc-bios
SEABIOS_BUILD_ROOT ?= $(abspath ../build/firmware/seabios)
SEABIOS_CPU_PROFILE = i386
SEABIOS_CPU_TUNE ?=
# Reuse the companion installed by the i386 LLVM bootstrap. External
# compilers can explicitly supply an i586 prefix; otherwise their named
# -march/-mtune options remain the architecture contract.
SEABIOS_I586_CANDIDATE := $(patsubst %i386-none-elf-,%i586-none-elf-,$(filter %i386-none-elf-,$(SEABIOS_CROSS_PREFIX)))
ifeq ($(origin SEABIOS_I586_CROSS_PREFIX),undefined)
SEABIOS_I586_CROSS_PREFIX := $(if $(SEABIOS_I586_CANDIDATE),$(call seabios_complete_prefix,$(SEABIOS_I586_CANDIDATE)))
endif
SEABIOS_BUILD_CROSS_PREFIX = $(if $(filter pentium pentium-mmx,$(SEABIOS_CPU_PROFILE)),$(or $(SEABIOS_I586_CROSS_PREFIX),$(SEABIOS_CROSS_PREFIX)),$(SEABIOS_CROSS_PREFIX))
GIT ?= git

# tag our firmware builds
FIRMWARE_EXTRAVERSION = -prebuilt.qemu.org

#
# EfiRom utility is shipped with edk2 / tianocore, in BaseTools/
#
# We need that to combine multiple images (legacy bios,
# efi ia32, efi x64) into a single rom binary.
#
EDK2_EFIROM = edk2/BaseTools/Source/C/bin/EfiRom

-include edk2-version

default help:
	@echo "nothing is build by default"
	@echo "available build targets:"
	@echo "  bios               -- update bios.bin (seabios)"
	@echo "  seabios-pentium    -- build optional P54C-tuned 256 KiB BIOS"
	@echo "  seabios-pentium-mmx -- build optional P55C-tuned 256 KiB BIOS"
	@echo "  seabios-tuned     -- build i386 ISA ROMs tuned for i486, pentium, k6-2"
	@echo "  seabios-grub       -- build GRUB Multiboot SeaBIOS payload"
	@echo "  seabios-upi41-8041 -- stage local 1 KiB 8041 ROM (UPI41_ROM=path)"
	@echo "  seabios-upi41-8741 -- stage local 1 KiB 8741 ROM (UPI41_ROM=path)"
	@echo "  openbios-upi41-8041 -- stage local 1 KiB 8041 ROM (UPI41_ROM=path)"
	@echo "  openbios-upi41-8741 -- stage local 1 KiB 8741 ROM (UPI41_ROM=path)"
	@echo "  seabios-external-ide -- build experimental 128 KiB core without ATA"
	@echo "  ide-option-rom     -- build experimental read-only ISA IDE expansion ROM"
	@echo "  vgabios            -- update vgabios binaries (seabios)"
	@echo "  pxerom             -- update nic roms (bios only)"
	@echo "  efirom             -- update nic roms (bios+efi)"
	@echo "  slof               -- update slof.bin"
	@echo "  skiboot            -- update skiboot.lid"
	@echo "  u-boot.e500        -- update u-boot.e500"
	@echo "  u-boot.sam460      -- update u-boot.sam460"
	@echo "  npcm7xx_bootrom    -- update vbootrom for npcm7xx"
	@echo "  npcm8xx_bootrom    -- update vbootrom for npcm8xx"
	@echo "  ast27x0_bootrom    -- update vbootrom for ast27x0"
	@echo "  efi                -- update UEFI (edk2) platform firmware"
	@echo "  opensbi32-generic  -- update OpenSBI for 32-bit generic machine"
	@echo "  opensbi64-generic  -- update OpenSBI for 64-bit generic machine"
	@echo "  qboot              -- update qboot"
	@echo "  hppa-firmware      -- update 32- and 64-bit hppa firmware"
	@echo "  palcode-clipper    -- update Alpha Clipper firmware"
	@echo "  clean              -- delete the files generated by the previous" \
	                              "build targets"

# Keep ROM timestamps stable when recursive Make produces identical bytes.
seabios_publish = cmp -s "$(1)" "$(2)" || cp "$(1)" "$(2)"

# Original UPI-41 program ROMs are independent of motherboard firmware.
# Import only an explicitly supplied local image; never download or bundle one.
SEABIOS_UPI41_OUTPUT_DIR ?= $(SEABIOS_BUILD_ROOT)/upi41
OPENBIOS_UPI41_OUTPUT_DIR ?= $(abspath ../build/firmware/openbios/upi41)
UPI41_ROM ?=
.PHONY: seabios-upi41-8041 seabios-upi41-8741
.PHONY: openbios-upi41-8041 openbios-upi41-8741
seabios-upi41-8041 seabios-upi41-8741: UPI41_STAGE_DIR = $(SEABIOS_UPI41_OUTPUT_DIR)
openbios-upi41-8041 openbios-upi41-8741: UPI41_STAGE_DIR = $(OPENBIOS_UPI41_OUTPUT_DIR)
seabios-upi41-8041 seabios-upi41-8741 openbios-upi41-8041 openbios-upi41-8741:
	@set -eu; \
		test -f "$(UPI41_ROM)" || { echo "Set UPI41_ROM to a local controller ROM" >&2; exit 1; }; \
		mkdir -p "$(UPI41_STAGE_DIR)"; \
		out="$(UPI41_STAGE_DIR)/$@.bin"; \
		tmp=$$(mktemp "$$out.XXXXXX"); trap 'rm -f "$$tmp"' EXIT; \
		cp "$(UPI41_ROM)" "$$tmp"; \
		test "$$(wc -c < "$$tmp")" -eq 1024 || { echo "UPI-41 ROM must be exactly 1024 bytes" >&2; exit 1; }; \
		if ! cmp -s "$$tmp" "$$out"; then chmod 0644 "$$tmp"; mv -f "$$tmp" "$$out"; fi

.PHONY: bios
bios: ide-option-rom build-seabios-config-seabios-128k \
		build-seabios-config-seabios-256k \
		build-seabios-config-seabios-microvm
	@mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-128k/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios.bin)
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-256k/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios-256k.bin)
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-microvm/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios-microvm.bin)

# CPU variants use separate object directories and never replace stock ROMs.
.PHONY: seabios-pentium seabios-pentium-mmx
seabios-pentium: build-seabios-config-seabios-256k-pentium
	mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-256k-pentium/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios-pentium-256k.bin)

seabios-pentium-mmx: build-seabios-config-seabios-256k-pentium-mmx
	mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-256k-pentium-mmx/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios-pentium-mmx-256k.bin)

build-seabios-config-seabios-256k-pentium: SEABIOS_CPU_PROFILE = pentium
build-seabios-config-seabios-256k-pentium-mmx: SEABIOS_CPU_PROFILE = pentium-mmx

# Tune-only images use a fixed 386 ISA baseline and separate output names.
# These optional targets never overwrite the stock or ISA-specific ROMs.
seabios_tuned_cpus := i486 pentium k6-2
seabios_tuned_targets := $(addprefix seabios-tuned-,$(seabios_tuned_cpus))
seabios_tuned_builds := $(addprefix build-seabios-config-seabios-256k-tuned-,$(seabios_tuned_cpus))
.PHONY: seabios-tuned $(seabios_tuned_targets)
seabios-tuned: $(seabios_tuned_targets)
$(seabios_tuned_targets): seabios-tuned-%: build-seabios-config-seabios-256k-tuned-%
	@mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-256k-tuned-$*/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios-tuned-$*-256k.bin)

$(seabios_tuned_builds): override SEABIOS_CPU_PROFILE = i386
build-seabios-config-seabios-256k-tuned-i486: override SEABIOS_CPU_TUNE = i486
build-seabios-config-seabios-256k-tuned-pentium: override SEABIOS_CPU_TUNE = pentium
build-seabios-config-seabios-256k-tuned-k6-2: override SEABIOS_CPU_TUNE = k6-2

# Build the expansion ROM with the same i386 tools, independently of the
# motherboard BIOS. Publishing it does not activate it in any guest.
.PHONY: ide-option-rom
ide-option-rom:
	+$(MAKE) -C ide-optionrom OUT="$(SEABIOS_BUILD_ROOT)/ide-optionrom" \
	    CROSS_PREFIX="$(SEABIOS_CROSS_PREFIX)" \
	    AS="$(SEABIOS_CROSS_PREFIX)as" LD="$(SEABIOS_BUILD_LD)" \
	    OBJCOPY="$(SEABIOS_CROSS_PREFIX)objcopy"
	@mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@cmp -s "$(SEABIOS_BUILD_ROOT)/ide-optionrom/ide-isa.rom" \
	    "$(SEABIOS_OUTPUT_DIR)/ide-isa.rom" || \
	    cp "$(SEABIOS_BUILD_ROOT)/ide-optionrom/ide-isa.rom" \
	       "$(SEABIOS_OUTPUT_DIR)/ide-isa.rom"

# Never publish this experimental image as bios.bin.
.PHONY: seabios-external-ide
seabios-external-ide: ide-option-rom build-seabios-config-seabios-128k-external-ide
	mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-128k-external-ide/bios.bin,$(SEABIOS_OUTPUT_DIR)/bios-128k-external-ide.bin)

SEABIOS_GRUB_OUTPUT ?= seabios-grub.elf
.PHONY: seabios-grub
seabios-grub: build-seabios-config-seabios-grub
	@mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@$(call seabios_publish,$(SEABIOS_BUILD_ROOT)/seabios-grub/bios.bin.elf,$(SEABIOS_OUTPUT_DIR)/$(SEABIOS_GRUB_OUTPUT))

.PHONY: vgabios seavgabios seavgabios-isavga
vgabios seavgabios: $(patsubst %,seavgabios-%,$(vgabios_variants))

# Publish into the caller's firmware directory, not the source checkout.
seavgabios-isavga: build-seabios-config-vga-isavga
	@mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@cmp -s "$(SEABIOS_BUILD_ROOT)/vga-isavga/vgabios.bin" "$(SEABIOS_OUTPUT_DIR)/vgabios.bin" || \
	    cp "$(SEABIOS_BUILD_ROOT)/vga-isavga/vgabios.bin" "$(SEABIOS_OUTPUT_DIR)/vgabios.bin"

seavgabios-%: build-seabios-config-vga-%
	@mkdir -p "$(SEABIOS_OUTPUT_DIR)"
	@cmp -s "$(SEABIOS_BUILD_ROOT)/vga-$*/vgabios.bin" "$(SEABIOS_OUTPUT_DIR)/vgabios-$*.bin" || \
	    cp "$(SEABIOS_BUILD_ROOT)/vga-$*/vgabios.bin" "$(SEABIOS_OUTPUT_DIR)/vgabios-$*.bin"

# Clang -Os exceeds the 128 KiB isapc budget. Use -Oz only for 16-bit
# and 32-bit segmented code; flat code remains -Os to avoid compiler-rt
# shifts. GCC is unaffected, and the 256 KiB and microvm targets retain
# their existing optimization levels. Explicit caller settings take priority.
build-seabios-config-seabios-128k: export SEABIOS_CLANG_SIZE_OPT ?= OzSegmented
build-seabios-config-seabios-128k-external-ide: export SEABIOS_CLANG_SIZE_OPT ?= OzSegmented
export SEABIOS_CLANG_ELF_SPLIT ?= 0
export SEABIOS_CLANG_INLINE_PROFILE ?= Default
export SEABIOS_CLANG_PADDING_PROFILE ?= Default
SEABIOS_LAYOUT_PACK ?= 0
# Size experiments are restricted to the standard 128 KiB isapc ROM.
SEABIOS_FLAT_SIZE_PROFILE ?= default
seabios_flat_size_profile = $(if $(filter seabios-128k,$*),$(SEABIOS_FLAT_SIZE_PROFILE),default)
# Share the same IRQ assembler selection with the nested SeaBIOS build.
export BIOS_IRQ_ASM ?= gas
export BIOS_DEBUG_INFO ?= 0
WHP_SEABIOS_FORCE_REBUILD ?= 0
export NASM ?= nasm
export NASMFLAGS ?=
export SEABIOS_LINKER ?= toolchain
export SEABIOS_LINKER_PATH ?=
ifeq ($(filter $(SEABIOS_LINKER),toolchain lld gnu),)
$(error SEABIOS_LINKER must be toolchain, lld, or gnu)
endif
ifneq ($(SEABIOS_LINKER),toolchain)
# Resolve for direct make users as well as the configured Meson path.
seabios_linker_resolved := $(shell bash ../scripts/whp-build/seabios-linker.bash \
    "$(SEABIOS_LINKER)" "$(SEABIOS_CROSS_PREFIX)" "$(SEABIOS_LINKER_PATH)")
ifeq ($(seabios_linker_resolved),)
$(error Cannot select SeaBIOS $(SEABIOS_LINKER) ELF linker)
endif
override export SEABIOS_LINKER_PATH := $(seabios_linker_resolved)
endif
SEABIOS_BUILD_LD = $(if $(filter toolchain,$(SEABIOS_LINKER)),$(SEABIOS_BUILD_CROSS_PREFIX)ld,$(seabios_linker_resolved))

# CompactFlat fits the isapc ROM in the controlled Clang CI measurement.
# Limit the default change to this firmware variant.
ifeq ($(origin SEABIOS_CLANG_INLINE_PROFILE),file)
build-seabios-config-seabios-128k: export SEABIOS_CLANG_INLINE_PROFILE = CompactFlat
build-seabios-config-seabios-128k-external-ide: export SEABIOS_CLANG_INLINE_PROFILE = CompactFlat
endif

# A new checkout can remove files still named in a previous build's .d files.
# Keep each variant incremental within one source revision.
# The build stamp includes compiler selection and the Clang size profile so
# switching optimization levels never silently reuses older firmware objects.
# Share the exact native/cross tool contract across configuration and build.
# OUT and KCONFIG_CONFIG remain variant-specific.
seabios_make = $(MAKE) -C "$(SEABIOS_SOURCE_DIR)" \
    SCCACHE_BYPASS=1 SCCACHE_NO_CACHE=1 SCCACHE_DIRECT=false \
    EXTRAVERSION="$(FIRMWARE_EXTRAVERSION)" \
    CROSS_PREFIX="$(SEABIOS_BUILD_CROSS_PREFIX)" \
    CC="$(if $(SEABIOS_BUILD_CROSS_PREFIX),$(SEABIOS_BUILD_CROSS_PREFIX)gcc,gcc)" HOSTCC="$(SEABIOS_HOSTCC)" \
    "CPP=$(SEABIOS_BUILD_CROSS_PREFIX)cpp" \
    AS="$(SEABIOS_BUILD_CROSS_PREFIX)as" LD="$(SEABIOS_BUILD_LD)" \
    OBJCOPY="$(SEABIOS_BUILD_CROSS_PREFIX)objcopy" \
    OBJDUMP="$(SEABIOS_BUILD_CROSS_PREFIX)objdump" STRIP="$(SEABIOS_BUILD_CROSS_PREFIX)strip" \
    KCONFIG_CONFIG="$(SEABIOS_BUILD_ROOT)/$*/.config" \
    OUT="$(SEABIOS_BUILD_ROOT)/$*/" BIOS_CPU="$(SEABIOS_CPU_PROFILE)" \
    BIOS_TUNE="$(SEABIOS_CPU_TUNE)" \
    BIOS_IRQ_ASM="$(BIOS_IRQ_ASM)" BIOS_DEBUG_INFO="$(BIOS_DEBUG_INFO)"

build-seabios-config-%: config.%
	@set -e; \
		build_root="$(SEABIOS_BUILD_ROOT)"; \
		: "$${build_root:?SEABIOS_BUILD_ROOT is required}"; \
		out="$$build_root/$*"; \
		source_dir=$$(cd "$(SEABIOS_SOURCE_DIR)" && pwd -P); \
		revision=source-archive; \
		if test -e "$$source_dir/.git"; then \
			revision=$$(unset GIT_COMMON_DIR; \
				"$(GIT)" --git-dir="$$source_dir/.git" rev-parse --verify HEAD); \
		fi; \
		toolchain_id=$$(python3 ./seabios-toolchain-id.py "$(SEABIOS_BUILD_CROSS_PREFIX)" "$(SEABIOS_HOSTCC)"); \
		rules_id=$$(cksum < Makefile); \
		stamp="$$out/.whp-seabios-source"; \
		if test "$(WHP_SEABIOS_FORCE_REBUILD)" = 0 && printf '%s\n' \
			"$$source_dir $$revision" \
			"cross_prefix=$(SEABIOS_BUILD_CROSS_PREFIX)" \
			"build_cc=$(if $(SEABIOS_BUILD_CROSS_PREFIX),$(SEABIOS_BUILD_CROSS_PREFIX)gcc,gcc)" \
			"host_cc=$(SEABIOS_HOSTCC)" \
			"toolchain_id=$$toolchain_id" \
			"build_rules_id=$$rules_id" \
			"extra_version=$(FIRMWARE_EXTRAVERSION)" \
			"clang_size_opt=$(SEABIOS_CLANG_SIZE_OPT)" \
			"clang_elf_split=$(SEABIOS_CLANG_ELF_SPLIT)" \
			"clang_inline_profile=$(SEABIOS_CLANG_INLINE_PROFILE)" \
			"cpu_profile=$(SEABIOS_CPU_PROFILE)" \
			"cpu_tune=$(SEABIOS_CPU_TUNE)" \
			"irq_asm=$(BIOS_IRQ_ASM)" \
			"debug_info=$(BIOS_DEBUG_INFO)" \
			"nasm=$(NASM)" \
			"nasmflags=$(NASMFLAGS)" \
			"linker=$(SEABIOS_LINKER)" \
			"build_ld=$(SEABIOS_BUILD_LD)" \
			"flat_size_profile=$(seabios_flat_size_profile)" \
			"clang_padding_profile=$(SEABIOS_CLANG_PADDING_PROFILE)" | cmp -s - "$$stamp"; then \
			exit 0; \
		fi; \
		if test -d "$$out"; then \
			printf 'WHP SeaBIOS: rebuilding %s for changed inputs or forced rebuild (%s)\n' "$*" "$$revision"; \
			stale=$$(mktemp -d "$$out.stale.XXXXXX"); \
			trap 'rm -rf -- "$$stale"' EXIT; \
			mv "$$out" "$$stale/"; \
		fi; \
		mkdir -p "$$out"; \
		tmp="$$stamp.new.$$$$"; \
		printf '%s\n' \
			"$$source_dir $$revision" \
			"cross_prefix=$(SEABIOS_BUILD_CROSS_PREFIX)" \
			"build_cc=$(if $(SEABIOS_BUILD_CROSS_PREFIX),$(SEABIOS_BUILD_CROSS_PREFIX)gcc,gcc)" \
			"host_cc=$(SEABIOS_HOSTCC)" \
			"toolchain_id=$$toolchain_id" \
			"build_rules_id=$$rules_id" \
			"extra_version=$(FIRMWARE_EXTRAVERSION)" \
			"clang_size_opt=$(SEABIOS_CLANG_SIZE_OPT)" \
			"clang_elf_split=$(SEABIOS_CLANG_ELF_SPLIT)" \
			"clang_inline_profile=$(SEABIOS_CLANG_INLINE_PROFILE)" \
			"cpu_profile=$(SEABIOS_CPU_PROFILE)" \
			"cpu_tune=$(SEABIOS_CPU_TUNE)" \
			"irq_asm=$(BIOS_IRQ_ASM)" \
			"debug_info=$(BIOS_DEBUG_INFO)" \
			"nasm=$(NASM)" \
			"nasmflags=$(NASMFLAGS)" \
			"linker=$(SEABIOS_LINKER)" \
			"build_ld=$(SEABIOS_BUILD_LD)" \
			"flat_size_profile=$(seabios_flat_size_profile)" \
			"clang_padding_profile=$(SEABIOS_CLANG_PADDING_PROFILE)" > "$$tmp"; \
		mv "$$tmp" "$$stamp"
	+@if test ! -f "$(SEABIOS_BUILD_ROOT)/$*/.config" || \
	    ! cmp -s "$<" "$(SEABIOS_BUILD_ROOT)/$*/.config.source"; then \
		cp "$<" "$(SEABIOS_BUILD_ROOT)/$*/.config" && \
		$(seabios_make) oldnoconfig && \
		cp "$<" "$(SEABIOS_BUILD_ROOT)/$*/.config.source"; \
	fi
	+$(seabios_make) \
		ROM_LAYOUT_VARIANT=$(if $(filter seabios-256k-pentium seabios-256k-pentium-mmx seabios-256k-tuned-%,$*),seabios-256k,$(if $(filter seabios-%,$*),$*,auto)) \
		ROM_LAYOUT_PACK=$(if $(filter seabios-128k seabios-microvm,$*),$(SEABIOS_LAYOUT_PACK),0) \
		ROM_FLAT_SIZE_PROFILE="$(seabios_flat_size_profile)" \
		"$(if $(filter vga-%,$*),$(SEABIOS_BUILD_ROOT)/$*/vgabios.bin,all)"


.PHONY: skiboot qboot palcode-clipper

pxerom: $(patsubst %,pxe-rom-%,$(pxerom_variants))

pxe-rom-%: build-pxe-roms
	cp ipxe/src/bin/$(VID)$(DID).rom ../pc-bios/pxe-$*.rom

efirom: $(patsubst %,efi-rom-%,$(pxerom_variants))

efi-rom-%: build-pxe-roms build-efi-roms edk2-basetools
	$(EDK2_EFIROM) -f "0x$(VID)" -i "0x$(DID)" -l 0x02 \
		-b ipxe/src/bin/$(VID)$(DID).rom \
		-ec ipxe/src/bin-x86_64-efi/$(VID)$(DID).efidrv \
		-o ../pc-bios/efi-$*.rom

build-pxe-roms:
	$(MAKE) -C ipxe/src CONFIG=qemu \
		CROSS_COMPILE=$(x86_64_cross_prefix) \
		$(patsubst %,bin/%.rom,$(pxerom_targets))

build-efi-roms: build-pxe-roms
	$(MAKE) -C ipxe/src CONFIG=qemu \
		CROSS_COMPILE=$(x86_64_cross_prefix) \
		$(patsubst %,bin-x86_64-efi/%.efidrv,$(pxerom_targets))

slof:
	$(MAKE) -C SLOF CROSS=$(powerpc64_cross_prefix) qemu
	cp SLOF/boot_rom.bin ../pc-bios/slof.bin

palcode-clipper:
	$(MAKE) -C qemu-palcode CROSS=$(alpha_cross_prefix)
	cp qemu-palcode/palcode-clipper ../pc-bios/palcode-clipper

u-boot.e500:
	$(MAKE) -C u-boot O=build-e500 qemu-ppce500_config
	$(MAKE) -C u-boot CROSS_COMPILE=$(powerpc_cross_prefix) \
		O=build-e500
	$(powerpc_cross_prefix)strip u-boot/build-e500/u-boot -o \
		../pc-bios/u-boot.e500

u-boot.sam460:
	$(MAKE) -C u-boot-sam460ex Sam460_50_config
	$(MAKE) -C u-boot-sam460ex CROSS_COMPILE=$(powerpc_cross_prefix)
	cp u-boot-sam460ex/u-boot.bin ../pc-bios/u-boot-sam460.bin
	chmod -x ../pc-bios/u-boot-sam460.bin

skiboot:
	$(MAKE) -C skiboot CROSS=$(powerpc64_cross_prefix)
	cp skiboot/skiboot.lid ../pc-bios/skiboot.lid

edk2-version: edk2
	if test -e edk2/.git; then \
		echo "EDK2_STABLE = $$(cd edk2; git describe --tags --match 'edk2-stable*')" > $@; \
		echo "EDK2_DATE = $$(cd edk2; git log -1 --pretty='format:%cd' --date='format:%m/%d/%Y')" >> $@; \
	else \
		touch $@; \
	fi

edk2-basetools: edk2-version
	$(PYTHON) edk2-build.py --config edk2-build.config \
		--silent --no-logs \
		--match none # build only basetools

efi: edk2-version
	$(PYTHON) edk2-build.py --config edk2-build.config \
		--version-override "$(EDK2_STABLE)$(FIRMWARE_EXTRAVERSION)" \
		--release-date "$(EDK2_DATE)" \
		--silent --no-logs
	rm -f ../pc-bios/edk2-*.fd.bz2
	bzip2 --verbose ../pc-bios/edk2-*.fd

opensbi32-generic:
	$(MAKE) -C opensbi \
		CROSS_COMPILE=$(riscv32_cross_prefix) \
		PLATFORM="generic"
	cp opensbi/build/platform/generic/firmware/fw_dynamic.bin ../pc-bios/opensbi-riscv32-generic-fw_dynamic.bin

opensbi64-generic:
	$(MAKE) -C opensbi \
		CROSS_COMPILE=$(riscv64_cross_prefix) \
		PLATFORM="generic"
	cp opensbi/build/platform/generic/firmware/fw_dynamic.bin ../pc-bios/opensbi-riscv64-generic-fw_dynamic.bin

MESON = meson
NINJA = ninja
qboot:
	mkdir -p qboot/build
	$(MESON) setup $(if $(wildcard qboot/build/meson-private),--wipe,) qboot qboot/build
	$(NINJA) -C qboot/build
	cp qboot/build/bios.bin ../pc-bios/qboot.rom

npcm7xx_bootrom:
	$(MAKE) -C vbootrom/npcm7xx CROSS_COMPILE=$(arm_cross_prefix)
	cp vbootrom/npcm7xx/npcm7xx_bootrom.bin ../pc-bios/npcm7xx_bootrom.bin

npcm8xx_bootrom:
	$(MAKE) -C vbootrom/npcm8xx CROSS_COMPILE=$(aarch64_cross_prefix)
	cp vbootrom/npcm8xx/npcm8xx_bootrom.bin ../pc-bios/npcm8xx_bootrom.bin

ast27x0_bootrom:
	$(MAKE) -C vbootrom/ast27x0 CROSS_COMPILE=$(aarch64_cross_prefix)
	cp vbootrom/ast27x0/ast27x0_bootrom.bin ../pc-bios/ast27x0_bootrom.bin

hppa-firmware:
	$(MAKE) -C seabios-hppa parisc
	cp seabios-hppa/out/hppa-firmware.img      ../pc-bios/
	cp seabios-hppa/out-64/hppa-firmware64.img ../pc-bios/

clean:
	rm -rf $(SEABIOS_BUILD_ROOT) seabios/.config seabios/out
	$(MAKE) -C ipxe/src veryclean
	$(MAKE) -C edk2/BaseTools clean
	rm -rf edk2/Conf/{.cache,BuildEnv.sh,build_rule.txt,target.txt,tools_def.txt}
	$(MAKE) -C SLOF clean
	$(MAKE) -C qemu-palcode clean
	rm -rf u-boot/build-e500
	$(MAKE) -C u-boot-sam460ex distclean
	$(MAKE) -C skiboot clean
	rm -rf Build
	$(MAKE) -C opensbi clean
	$(MAKE) -C qboot clean
	$(MAKE) -C vbootrom clean
	$(MAKE) -C seabios-hppa clean
