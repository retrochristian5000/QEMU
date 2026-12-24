roms = []
if unpack_edk2_blobs
  fds = [
    'edk2-aarch64-code.fd',
    'edk2-arm-code.fd',
    'edk2-arm-vars.fd',
    'edk2-riscv-code.fd',
    'edk2-riscv-vars.fd',
    'edk2-i386-code.fd',
    'edk2-i386-secure-code.fd',
    'edk2-i386-vars.fd',
    'edk2-x86_64-code.fd',
    'edk2-x86_64-secure-code.fd',
    'edk2-loongarch64-code.fd',
    'edk2-loongarch64-vars.fd',
  ]

  foreach f : fds
    roms += custom_target(f,
                  build_by_default: have_system,
                  output: f,
                  input: files('@0@.bz2'.format(f)),
                  capture: true,
                  install: get_option('install_blobs'),
                  install_dir: qemu_datadir,
                  command: [ bzip2, '-dc', '@INPUT0@' ])
  endforeach
endif

whp_openbios_config = meson.project_build_root() / '.whp-openbios-meson.env'
whp_openbios_enabled = fs.exists(whp_openbios_config)
whp_powerpc_system = 'ppc-softmmu' in target_dirs or 'ppc64-softmmu' in target_dirs
whp_seabios_config = meson.project_build_root() / '.whp-seabios-meson.env'
whp_seabios_enabled = fs.exists(whp_seabios_config)
whp_seabios_prebuilt = fs.exists(meson.project_build_root() / '.whp-seabios-prebuilt')
whp_seabios_grub_config = meson.project_build_root() / '.whp-seabios-grub-meson.env'
whp_seabios_grub_enabled = fs.exists(whp_seabios_grub_config)
whp_seabios_hybrid_iso_config = meson.project_build_root() / '.whp-seabios-hybrid-iso.env'
whp_seabios_hybrid_iso_enabled = fs.exists(whp_seabios_hybrid_iso_config)

blobs = [
  'ast27x0_bootrom.bin',
  'qboot.rom',
  'openbios-sparc32',
  'openbios-sparc64',
  'QEMU,tcx.bin',
  'QEMU,cgthree.bin',
  'pxe-e1000.rom',
  'pxe-eepro100.rom',
  'pxe-ne2k_pci.rom',
  'pxe-pcnet.rom',
  'pxe-rtl8139.rom',
  'pxe-virtio.rom',
  'efi-e1000.rom',
  'efi-eepro100.rom',
  'efi-ne2k_pci.rom',
  'efi-pcnet.rom',
  'efi-rtl8139.rom',
  'efi-virtio.rom',
  'efi-e1000e.rom',
  'efi-vmxnet3.rom',
  'qemu-nsis.bmp',
  'multiboot_dma.bin',
  'linuxboot_dma.bin',
  'kvmvapic.bin',
  'pvh.bin',
  's390-ccw.img',
  'slof.bin',
  'skiboot.lid',
  'pnv-pnor.bin',
  'palcode-clipper',
  'u-boot.e500',
  'u-boot-sam460.bin',
  'qemu_vga.ndrv',
  'edk2-licenses.txt',
  'hppa-firmware.img',
  'hppa-firmware64.img',
  'opensbi-riscv32-generic-fw_dynamic.bin',
  'opensbi-riscv64-generic-fw_dynamic.bin',
  'npcm7xx_bootrom.bin',
  'npcm8xx_bootrom.bin',
  'vof.bin',
  'vof-nvram.bin',
]

if whp_openbios_enabled
  whp_openbios_env = find_program('env')
  whp_openbios_bash = find_program('bash')
  whp_openbios_script = meson.project_source_root() / 'scripts/meson-build-openbios.bash'
  # Sanitize GNU Make recursion state, OpenBIOS-native selectors, and shell
  # startup hooks before Bash reads BASH_ENV. The build driver repeats the
  # same policy for child firmware processes.
  whp_openbios_entry_env = [
    whp_openbios_env,
    '-u', 'MAKEFLAGS',
    '-u', 'MFLAGS',
    '-u', 'GNUMAKEFLAGS',
    '-u', 'MAKEFILES',
    '-u', 'MAKEOVERRIDES',
    '-u', 'MAKELEVEL',
    '-u', 'HOSTARCH',
    '-u', 'TOKE',
    '-u', 'BASH_ENV',
    '-u', 'ENV',
    '-u', 'SHELLOPTS',
    '-u', 'BASHOPTS',
    'MAKEFLAGS=-rR',
  ]
  whp_openbios_ppc = custom_target('whp-openbios-ppc-output',
    output: 'openbios-ppc',
    command: whp_openbios_entry_env + [whp_openbios_bash, whp_openbios_script,
              whp_openbios_config, '@OUTPUT@', 'pan', 'generic'],
    build_by_default: whp_powerpc_system,
    build_always_stale: true,
    console: true,
    install: get_option('install_blobs'),
    install_dir: qemu_datadir)
  # Build the dedicated profile after pan to avoid simultaneous updates to
  # the shared cross-toolchain and host tokenizer. Each has its own cache.
  whp_openbios_ppc32_be = custom_target('whp-openbios-ppc32-be-output',
    output: 'openbios-ppc32-be',
    command: whp_openbios_entry_env + [whp_openbios_bash, whp_openbios_script,
              whp_openbios_config, '@OUTPUT@', 'ppc32-be', 'generic'],
    depends: whp_openbios_ppc,
    build_by_default: whp_powerpc_system,
    build_always_stale: true,
    console: true,
    install: get_option('install_blobs'),
    install_dir: qemu_datadir)
  # Always retain the untuned, baseline ROMs. Build each CPU-tuned
  # pan image under a distinct filename and serialize shared tool setup.
  whp_openbios_roms = [whp_openbios_ppc, whp_openbios_ppc32_be]
  whp_openbios_previous = whp_openbios_ppc32_be
  whp_openbios_tunes = ['750', '7400', '7450']
  if 'ppc64-softmmu' in target_dirs
    whp_openbios_tunes += ['970']
  endif
  foreach tune : whp_openbios_tunes
    tuned_name = 'openbios-ppc-tuned-' + tune
    tuned_rom = custom_target('whp-' + tuned_name + '-output',
      output: tuned_name,
      command: whp_openbios_entry_env + [whp_openbios_bash, whp_openbios_script,
                whp_openbios_config, '@OUTPUT@', 'pan', tune],
      depends: whp_openbios_previous,
      build_by_default: whp_powerpc_system,
      build_always_stale: true,
      console: true,
      install: get_option('install_blobs'),
      install_dir: qemu_datadir)
    whp_openbios_roms += [tuned_rom]
    whp_openbios_previous = tuned_rom
  endforeach
  alias_target('whp-openbios-ppc', whp_openbios_roms)
  alias_target('whp-openbios-ppc32-be', whp_openbios_ppc32_be)
  roms += whp_openbios_roms
elif whp_powerpc_system
  warning('No PowerPC OpenBIOS will be installed. Use BUILD_OPENBIOS=1 ./build.sh ' +
          'or supply an external openbios-ppc at runtime.')
endif

# Start firmware Bash without inherited Make state or shell startup hooks.
if whp_seabios_enabled or whp_seabios_grub_enabled
  whp_seabios_entry_env = [
    find_program('env'),
    '-u', 'MAKEFLAGS',
    '-u', 'MFLAGS',
    '-u', 'GNUMAKEFLAGS',
    '-u', 'MAKEFILES',
    '-u', 'MAKEOVERRIDES',
    '-u', 'MAKELEVEL',
    '-u', 'BASH_ENV',
    '-u', 'ENV',
    '-u', 'SHELLOPTS',
    '-u', 'BASHOPTS',
  ]
endif

# SeaVGABIOS belongs to the same selected firmware provider as the system ROM.
# Keep the filenames and prebuilt-only mode unchanged.
whp_seabios_vga_names = [
  'vgabios.bin',
  'vgabios-cirrus.bin',
  'vgabios-stdvga.bin',
  'vgabios-vmware.bin',
  'vgabios-qxl.bin',
  'vgabios-virtio.bin',
  'vgabios-ramfb.bin',
  'vgabios-bochs-display.bin',
  'vgabios-ati.bin',
]

if whp_seabios_enabled
  whp_seabios_bash = find_program('bash')
  whp_seabios_script = meson.project_source_root() / 'scripts/meson-build-seabios.bash'
  whp_seabios_x86 = custom_target('whp-seabios-x86-output',
    output: ['bios.bin', 'bios-256k.bin', 'bios-microvm.bin', 'ide-isa.rom',
             'bios-440bx.bin'],
    command: whp_seabios_entry_env + [whp_seabios_bash, whp_seabios_script, whp_seabios_config,
              '@OUTPUT0@', '@OUTPUT1@', '@OUTPUT2@', '@OUTPUT3@', '@OUTPUT4@'],
    # One 16/32-bit legacy BIOS image serves i386 and x86_64 guest PCs.
    # Do not enable it for the original 8086/8088 x86-softmmu target.
    build_by_default: 'i386-softmmu' in target_dirs or 'x86_64-softmmu' in target_dirs,
    build_always_stale: true,
    console: true,
    install: get_option('install_blobs'),
    install_dir: qemu_datadir)
  alias_target('whp-seabios-x86', whp_seabios_x86)
  roms += whp_seabios_x86

  whp_seabios_vga = custom_target('whp-seabios-vga-output',
    output: whp_seabios_vga_names,
    command: whp_seabios_entry_env + [whp_seabios_bash, whp_seabios_script,
              whp_seabios_config, '--vgabios',
              '@OUTPUT0@', '@OUTPUT1@', '@OUTPUT2@',
              '@OUTPUT3@', '@OUTPUT4@', '@OUTPUT5@',
              '@OUTPUT6@', '@OUTPUT7@', '@OUTPUT8@'],
    build_by_default: have_system,
    build_always_stale: true,
    console: true,
    install: get_option('install_blobs'),
    install_dir: qemu_datadir)
  alias_target('whp-seabios-vga', whp_seabios_vga)
  roms += whp_seabios_vga

  # Peripheral ROMs are outputs of the selected provider, never source blobs.
  # A missing MCU toolchain must not prevent the ordinary system BIOS build.
  if config_all_devices.has_key('CONFIG_SB16') and ('i386-softmmu' in target_dirs or 'x86_64-softmmu' in target_dirs)
    if whp_seabios_prebuilt
      whp_seabios_ct1741 = custom_target('whp-seabios-ct1741-output',
        output: 'seabios-ct1741.bin',
        command: whp_seabios_entry_env + [whp_seabios_bash, whp_seabios_script,
                  whp_seabios_config, '--ct1741-prebuilt', '@OUTPUT@'],
        build_by_default: true,
        build_always_stale: true,
        console: true,
        install: get_option('install_blobs'),
        install_dir: qemu_datadir)
      alias_target('whp-seabios-ct1741', whp_seabios_ct1741)
      roms += whp_seabios_ct1741
    else
      ct1741_sdcc = find_program('sdcc', required: false)
      ct1741_makebin = find_program('makebin', required: false)
      if ct1741_sdcc.found() and ct1741_makebin.found()
        whp_seabios_ct1741 = custom_target('whp-seabios-ct1741-output',
          output: 'seabios-ct1741.bin',
          command: whp_seabios_entry_env + [whp_seabios_bash, whp_seabios_script,
                    whp_seabios_config, '--ct1741', ct1741_sdcc, ct1741_makebin,
                    '@OUTPUT@'],
          build_by_default: true,
          build_always_stale: true,
          console: true,
          install: get_option('install_blobs'),
          install_dir: qemu_datadir)
        alias_target('whp-seabios-ct1741', whp_seabios_ct1741)
        roms += whp_seabios_ct1741
      else
        message('SeaBIOS CT1741 ROM not built: SDCC and makebin are optional and must both be installed')
      endif
    endif
  endif
elif 'i386-softmmu' in target_dirs or 'x86_64-softmmu' in target_dirs
  warning('No SeaBIOS or SeaVGABIOS will be installed. Use BUILD_SEABIOS=1 ./build.sh ' +
          'or supply external ROMs at runtime.')
endif

if whp_seabios_grub_enabled
  whp_seabios_grub_bash = find_program('bash')
  whp_seabios_grub_script = meson.project_source_root() / 'scripts/meson-build-seabios.bash'
  whp_seabios_grub = custom_target('whp-seabios-grub-output',
    output: 'seabios-grub.ELF',
    command: whp_seabios_entry_env + [whp_seabios_grub_bash, whp_seabios_grub_script,
              whp_seabios_grub_config, '--grub', '@OUTPUT@'],
    build_by_default: false,
    build_always_stale: true,
    console: true)
  alias_target('whp-seabios-grub', whp_seabios_grub)
  roms += whp_seabios_grub
endif

if whp_seabios_hybrid_iso_enabled
  if not whp_seabios_grub_enabled
    error('hybrid SeaBIOS ISO requires the GRUB-loadable SeaBIOS payload')
  endif
  whp_seabios_hybrid_iso_bash = find_program('bash')
  whp_seabios_hybrid_iso_script = meson.project_source_root() / 'scripts/build-seabios-hybrid-iso.bash'
  whp_seabios_hybrid_iso = custom_target('whp-seabios-hybrid-iso-output',
    output: 'whp-seabios-hybrid.iso',
    input: whp_seabios_grub,
    command: [whp_seabios_hybrid_iso_bash, whp_seabios_hybrid_iso_script,
              whp_seabios_hybrid_iso_config, '@INPUT@', '@OUTPUT@'],
    build_by_default: false,
    build_always_stale: true,
    console: true)
  alias_target('whp-seabios-hybrid-iso', whp_seabios_hybrid_iso)
  roms += whp_seabios_hybrid_iso
endif

if get_option('install_blobs')
  install_data(blobs, install_dir: qemu_datadir, install_mode: 'rw-r--r--')
endif

subdir('descriptors')
subdir('dtb')
subdir('keymaps')
