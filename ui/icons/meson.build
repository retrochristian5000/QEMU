foreach s: [16, 24, 32, 48, 64, 128, 256, 512]
  s = '@0@x@0@'.format(s.to_string())
  install_data('qemu_@0@.png'.format(s),
               rename: 'qemu.png',
               install_dir: qemu_icondir / 'hicolor' / s / 'apps')
endforeach

# SDL without SDL_image needs a BMP. Generate it in the build directory
# from the existing RGBA icon, without a new host-tool dependency.
custom_target('qemu-sdl-icon',
              input: 'qemu_32x32.png',
              output: 'qemu.bmp',
              command: [python, files('../../scripts/gen-sdl-icon.py'),
                        '@INPUT@', '@OUTPUT@'],
              build_by_default: true,
              install: true,
              install_dir: qemu_icondir / 'hicolor' / '32x32' / 'apps')

install_data('qemu.svg',
             install_dir: qemu_icondir / 'hicolor' / 'scalable' / 'apps')
