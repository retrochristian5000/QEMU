#!/usr/bin/env bash
set -euo pipefail

# Firmware owns ISO generation; this compatibility entry point only
# delegates to the superproject's pinned X86-Firmware checkout.
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
builder="$root/roms/seabios/scripts/build-seabios-hybrid-iso.bash"
if [[ ! -f "$builder" ]]; then
    printf 'error: firmware ISO builder missing; initialize roms/seabios at the pinned revision.\n' >&2
    exit 1
fi
exec "$BASH" "$builder" "$@"
