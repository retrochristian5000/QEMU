# All raster icons are build outputs of the existing SVG artwork.
# Render with a build-machine program even in a cross build. Inkscape
# 1.x is the successor to the renderer used by the former Makefile.
icon_inkscape = find_program('inkscape', native: true, required: false,
                             version: '>=1.0')
if not icon_inkscape.found()
  icon_rsvg = find_program('rsvg-convert', native: true, required: false)
  if not icon_rsvg.found()
    error('Generating QEMU system icons requires Inkscape >= 1.0 or rsvg-convert on the build machine')
  endif
endif

icon_source = files('qemu.svg')
icon_targets = []
foreach size : [16, 24, 32, 48, 64, 128, 256, 512]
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
  if size == 32
    icon_32 = icon_png
  endif
endforeach

# The SDL fallback follows the generated PNG, never a source-tree bitmap.
icon_bmp = custom_target('qemu-sdl-icon',
                        input: icon_32,
                        output: 'qemu.bmp',
                        command: [python, files('../../scripts/gen-sdl-icon.py'),
                                  '@INPUT@', '@OUTPUT@'],
                        build_by_default: true,
                        install: true,
                        install_dir: qemu_icondir / 'hicolor' / '32x32' / 'apps')
alias_target('qemu-icons', icon_targets + [icon_bmp])

install_data('qemu.svg',
             install_dir: qemu_icondir / 'hicolor' / 'scalable' / 'apps')
