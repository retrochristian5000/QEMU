# The parent supplies the artwork, renderer command and dimensions.
icon_png = custom_target('qemu-icon-' + icon_dir,
                         input: icon_source,
                         output: 'qemu.png',
                         command: icon_command,
                         build_by_default: true,
                         install: have_system,
                         install_dir: qemu_icondir / 'hicolor' / icon_dir / 'apps')
