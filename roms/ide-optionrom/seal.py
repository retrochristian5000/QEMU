#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Validate and seal an ISA IDE option ROM and its PnP expansion header."""
import os
import pathlib
import struct
import sys
import tempfile


def seal(raw: bytes) -> bytes:
    if not 512 <= len(raw) <= 8192 or len(raw) % 512:
        raise ValueError('option ROM must contain 1 to 16 complete 512-byte blocks')
    if raw[:2] != b'\x55\xaa':
        raise ValueError('missing option-ROM signature')
    if raw[2] or raw[-1]:
        raise ValueError('ROM length and checksum placeholders must be zero')
    pci, pnp = struct.unpack_from('<HH', raw, 0x18)
    if pci or pnp < 0x1c or pnp + 32 >= len(raw):
        raise ValueError('invalid ISA option-ROM header offsets')
    if raw[pnp:pnp + 6] != b'$PnP\x01\x02':
        raise ValueError('invalid PnP expansion header')
    bcv, dv, bev = struct.unpack_from('<HHH', raw, pnp + 0x16)
    if not pnp + 32 <= bcv < len(raw) - 1 or dv or bev:
        raise ValueError('invalid boot connection vector')
    # A second header carries the CD bootstrap entry vector (BEV) alone.
    cd = struct.unpack_from('<H', raw, pnp + 6)[0]
    if cd:
        if cd < pnp + 32 or cd + 32 >= len(raw) or raw[cd:cd + 6] != b'$PnP\x01\x02':
            raise ValueError('invalid second PnP expansion header')
        bcv, dv, bev = struct.unpack_from('<HHH', raw, cd + 0x16)
        if bcv or dv or not cd + 32 <= bev < len(raw) - 1 or raw[cd + 6:cd + 8] != b'\0\0':
            raise ValueError('invalid bootstrap entry vector')
    data = bytearray(raw)
    # Derive the size from the linked, padded binary, not a GAS expression.
    data[2] = len(data) // 512
    for header in (pnp, cd) if cd else (pnp,):
        data[header + 9] = 0
        data[header + 9] = -sum(data[header:header + 32]) & 0xff
    data[-1] = -sum(data) & 0xff
    return bytes(data)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit('usage: seal.py INPUT OUTPUT')
    source, output = map(pathlib.Path, sys.argv[1:])
    try:
        data = seal(source.read_bytes())
        with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as tmp:
            name = tmp.name
            try:
                tmp.write(data)
                tmp.flush()
                os.fchmod(tmp.fileno(), 0o644)
                tmp.close()
                os.replace(name, output)
            finally:
                if os.path.exists(name):
                    os.unlink(name)
    except (ValueError, OSError) as error:
        sys.exit(f'error: IDE option ROM: {error}')


if __name__ == '__main__':
    main()
