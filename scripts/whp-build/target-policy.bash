# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by builder.bash at its ordered build-stage boundary.

# Host optimization is a QEMU-only policy. Saved configuration is validated by
# config.py, but environment overrides bypass that parser and must be checked
# here before any expensive firmware/tool preparation starts. Keep the normal
# default aligned with QEMU/Meson's -O2 policy; -O3 remains an explicit opt-in.
QEMU_HOST_OPTIMIZATION="${QEMU_HOST_OPTIMIZATION:-2}"
case "$QEMU_HOST_OPTIMIZATION" in
    auto|0|1|2|3|g|s) ;;
    *)
        printf '%s\n' \
            'error: QEMU_HOST_OPTIMIZATION must be one of: auto, 0, 1, 2, 3, g, s' >&2
        exit 1
        ;;
esac
export QEMU_HOST_OPTIMIZATION

BUILD_QEMU_SYSTEM_SPARC="${BUILD_QEMU_SYSTEM_SPARC:-0}"
whp_require_boolean_values BUILD_QEMU_SYSTEM_SPARC
if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_SPARC" == 1 ]]; then
    whp_qemu_target_list_add sparc-softmmu
    whp_prepare_configure_args
fi
whp_apply_qemu_diagnostics
