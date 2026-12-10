
# Regenerate PNG icons from the SVG using Inkscape CLI export.
# Meson derives the SDL fallback BMP from the 32x32 PNG at build time.

regenerate:
	for s in 16 24 32 48 64 128 256 512; \
	do \
	    inkscape --without-gui --export-png=qemu_$${s}x$${s}.png \
		--export-width=$$s --export-height=$$s qemu.svg ; \
	done
