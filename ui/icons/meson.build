# All raster icons are build outputs of the existing SVG artwork.
# Render with a build-machine program even in a cross build. Inkscape
# 1.x is the successor to the renderer used by the former Makefile.
icon_inkscape = find_program('inkscape', native: true, required: false,
                             version: '>=1.0')
if not icon_inkscape.found()
  icon_rsvg = find_program('rsvg-convert', native: true, required: false)
  if not icon_rsvg.found()
    error('Generating QEMU icons requires Inkscape >= 1.0 or rsvg-convert on the build machine')
  endif
endif

icon_source = files('qemu.svg')
icon_targets = []
windows_icon_sizes = [16, 32, 48]
windows_icon_inputs = []
icon_sizes = have_system ? [16, 24, 32, 48, 64, 128, 256, 512] : windows_icon_sizes
foreach size : icon_sizes
  icon_size = size.to_string()
  icon_dir = icon_size + 'x' + icon_size
  if icon_inkscape.found()
    icon_command = [icon_inkscape, '--export-type=png',
                    '--export-width=' + icon_size,
                    '--export-height=' + icon_size,
                    '--export-filename=@OUTPUT@', '@INPUT@']
  else
    icon_command = [icon_rsvg, '--format=png', '--width', icon_size,
                    '--height', icon_size, '--output', '@OUTPUT@', '@INPUT@']
  endif
  # Meson 1.5 cannot install a generated file under a renamed basename.
  # Separate build subdirectories permit the common installed name.
  subdir(icon_dir)
  icon_targets += icon_png
  if size in windows_icon_sizes
    windows_icon_inputs += icon_png
  endif
  if size == 32
    icon_32 = icon_png
  endif
endforeach

if have_system
  # The SDL fallback follows the generated PNG, never a source-tree bitmap.
  icon_bmp = custom_target('qemu-sdl-icon',
                          input: icon_32,
                          output: 'qemu.bmp',
                          command: [python, files('../../scripts/gen-sdl-icon.py'),
                                    '@INPUT@', '@OUTPUT@'],
                          build_by_default: true,
                          install: true,
                          install_dir: qemu_icondir / 'hicolor' / '32x32' / 'apps')
  icon_targets += icon_bmp
  install_data('qemu.svg',
               install_dir: qemu_icondir / 'hicolor' / 'scalable' / 'apps')
endif

if host_os == 'windows'
  qemu_windows_icon = custom_target('qemu-windows-icon',
                                    input: windows_icon_inputs,
                                    output: 'qemu-nsis.ico',
                                    command: [python, files('../../scripts/gen-sdl-icon.py'),
                                              '--ico', '@OUTPUT@', '@INPUT@'],
                                    build_by_default: true)
  icon_targets += qemu_windows_icon
endif
alias_target('qemu-icons', icon_targets)
