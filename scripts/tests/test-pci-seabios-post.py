#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot the pinned SeaBIOS and check Cirrus PCI resources and video output."""

import argparse
import json
from pathlib import Path
import socket
import shutil
import subprocess
import tempfile
import time


MIB = 1024 * 1024
RAM = 64 * MIB
PCI_END = 0xfec00000
MARKER = b'Z'
ROM_CAPACITY = {'sst39sf010a': 128 * 1024, 'sst39sf020a': 256 * 1024,
                'sst39sf040': 512 * 1024}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def qmp(stream, command, arguments=None):
    request = {'execute': command}
    if arguments is not None:
        request['arguments'] = arguments
    stream.write(json.dumps(request).encode() + b'\n')
    stream.flush()
    while True:
        line = stream.readline()
        require(line, f'QMP disconnected during {command}')
        response = json.loads(line)
        if 'event' in response:
            continue
        require('return' in response, f'{command}: {response}')
        return response['return']


def devices(busses):
    for bus in busses:
        for device in bus['devices']:
            yield device
            bridge = device.get('pci_bridge', {})
            if 'devices' in bridge:
                yield from devices([bridge])


def check_regions(busses, aperture, default_profile=False):
    cards = list(devices(busses))
    matches = [card for card in cards
               if (card['id']['vendor'] == 0x1013
                   and card['id']['device'] == 0x00b8)
               if default_profile or card['qdev_id'] == 'cirrus']
    require(len(matches) == 1, 'expected exactly one Cirrus VGA device')
    card = matches[0]
    require(card['id']['vendor'] == 0x1013
            and card['id']['device'] == 0x00b8, 'incorrect Cirrus PCI ID')
    bars = {region['bar']: region for region in card['regions']}
    require(0 in bars and bars[0]['size'] == aperture,
            'incorrect Cirrus BAR0 aperture size')
    required_bars = (0, 1) if aperture == 32 * MIB else (0,)
    for index in required_bars:
        require(index in bars, f'missing Cirrus BAR{index}')
        region = bars[index]
        if index == 1:
            require(region['size'] == 4096, 'incorrect Cirrus MMIO BAR size')
        start, size = region['address'], region['size']
        end = start + size
        require(region['type'] == 'memory' and size > 0
                and (size & (size - 1)) == 0
                and start >= RAM and start % size == 0 and end <= PCI_END,
                f'invalid Cirrus BAR{index}: {region}')
        for other in cards:
            for candidate in other['regions']:
                if other is card and candidate['bar'] == index:
                    continue
                if candidate['type'] != 'memory' or candidate['address'] < 0:
                    continue
                lo = candidate['address']
                hi = lo + candidate['size']
                require(end <= lo or start >= hi,
                        f'Cirrus BAR{index} overlaps {candidate}')


def check_screen(stream, path):
    qmp(stream, 'screendump', {'filename': str(path)})
    magic, dimensions, maximum, pixels = path.read_bytes().split(b'\n', 3)
    require(magic == b'P6' and maximum == b'255', 'unexpected PPM header')
    width, height = map(int, dimensions.split())
    require(width in (640, 720) and height == 400,
            f'expected VGA 80x25 text mode, got {width}x{height}')
    require(len(pixels) == width * height * 3, 'truncated framebuffer')
    # The boot probe writes 80 white X glyphs on a blue background.
    # Require distinct colors in the text row, not merely a nonempty surface.
    row = pixels[:width * 16 * 3]
    colors = {row[i:i + 3] for i in range(0, len(row), 3)}
    require(any(r == g == b and r >= 0xc0 for r, g, b in colors),
            'missing bright text foreground')
    require(any(b > r and b > g for r, g, b in colors),
            'missing blue text background')


def check_rom_storage(stream, root, bios, rom_chip):
    """Inspect the reset-state array and legacy alias before executing POST."""
    image = bios.read_bytes()
    capacity = ROM_CAPACITY.get(rom_chip, len(image))
    require(len(image) <= capacity, 'BIOS exceeds selected ROM capacity')
    expected = b'\xff' * (capacity - len(image)) + image
    dump = root / 'rom-before-post.bin'
    qmp(stream, 'pmemsave', {
        'val': (1 << 32) - capacity,
        'size': capacity,
        'filename': str(dump),
    })
    actual = dump.read_bytes()
    if actual != expected:
        first = next((i for i, (a, b) in enumerate(zip(actual, expected))
                      if a != b), min(len(actual), len(expected)))
        raise RuntimeError(f'{rom_chip}: high ROM mismatch at chip offset {first:#x}')
    alias_size = min(capacity, 128 * 1024)
    qmp(stream, 'pmemsave', {
        'val': 0x100000 - alias_size,
        'size': alias_size,
        'filename': str(dump),
    })
    require(dump.read_bytes() == expected[-alias_size:],
            f'{rom_chip}: legacy BIOS alias differs from high ROM tail')
    print(f'{rom_chip}: {capacity // 1024} KiB array and ISA alias verified')


def run_case(qemu, bios, vga, machine, model, aperture, legacy_decode=True,
             default_profile=False, cpu=None, rom_chip='auto'):
    with tempfile.TemporaryDirectory(prefix='whp-pci-post-') as tmp:
        root = Path(tmp)
        image = root / 'boot.img'
        marker = root / 'boot.log'
        debug = root / 'bios.log'
        errors = root / 'qemu.log'
        sockpath = root / 'qmp.sock'
        # 16-bit probe (assembled with GNU as, .code16):
        # AH=0Fh: require initial mode 3; AX=7: select mono text;
        # read CR14 via 3B4/3B5 (0Fh); AX=3: return to color text;
        # read CR14 via 3D4/3D5 (1Fh); AH=02h: cursor at 0,0;
        # AH=09h: write 80 X glyphs with attribute 1Fh;
        # AH=08h: verify character and attribute (AX=1F58h).
        # Emit Z on success or F on failure, then halt.
        sector = bytes.fromhex(
            'fa 31 c0 8e d8 8e d0 bc 00 7c fb b4 0f cd 10 3c'
            '03 75 46 b8 07 00 cd 10 ba b4 03 b0 14 ee 42 ec'
            '3c 0f 75 35 b8 03 00 cd 10 ba d4 03 b0 14 ee 42'
            'ec 3c 1f 75 24 b8 00 02 31 db 31 d2 cd 10 b8 58'
            '09 bb 1f 00 b9 50 00 cd 10 b8 00 08 31 db cd 10'
            '3d 58 1f 75 04 b0 5a eb 02 b0 46 ba e9 00 ee fa'
            'f4 eb fd')
        with image.open('wb') as disk:
            disk.write(sector.ljust(510, b'\0') + b'\x55\xaa')
            disk.truncate(16 * MIB)
        command = [
            str(qemu), '-machine', machine, '-accel', 'tcg,thread=single',
            '-m', '64M', '-nodefaults', '-display', 'none',
            '-monitor', 'none', '-serial', 'none',
            '-bios', str(bios), '-boot', 'order=c,menu=off',
            '-drive', f'file={image},format=raw,if=ide',
            '-device', f'{model},id=cirrus,pci-legacy-decode='\
                       f'{"on" if legacy_decode else "off"},romfile={vga}',
            '-chardev', f'file,id=boot,path={marker}',
            '-device', 'isa-debugcon,iobase=0xe9,chardev=boot',
            '-chardev', f'file,id=bioslog,path={debug}',
            '-device', 'isa-debugcon,iobase=0x402,chardev=bioslog',
            '-qmp', f'unix:{sockpath},server=on,wait=off',
        ]
        if cpu:
            command.extend(['-cpu', cpu])
        if not default_profile:
            command.append('-S')
            if rom_chip != 'auto':
                command[command.index('-machine') + 1] += f',rom-chip={rom_chip}'
        if default_profile:
            # Do not override the machine firmware or default VGA selection.
            # Stage the exact pinned artifacts under their normal names.
            firmware_dir = root / 'firmware'
            firmware_dir.mkdir()
            shutil.copyfile(bios, firmware_dir / 'bios-256k.bin')
            shutil.copyfile(vga, firmware_dir / 'vgabios-cirrus.bin')
            command.remove('-nodefaults')
            index = command.index('-bios')
            command[index:index + 2] = ['-L', str(firmware_dir)]
            index = command.index('-device')
            del command[index:index + 2]
            # Exercise the default host-log receiver rather than a dedicated
            # 0x402 chardev. The explicit cases below still test that override.
            index = command.index(f'file,id=bioslog,path={debug}') - 1
            del command[index:index + 4]
            command += ['-nic', 'none', '-parallel', 'none']
        with errors.open('wb') as stderr:
            proc = subprocess.Popen(command, stdout=subprocess.DEVNULL,
                                    stderr=stderr, cwd=root)
            try:
                deadline = time.monotonic() + 30
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as conn:
                    conn.settimeout(10)
                    while True:
                        require(proc.poll() is None, 'QEMU exited before QMP')
                        try:
                            conn.connect(str(sockpath))
                            break
                        except (FileNotFoundError, ConnectionRefusedError):
                            require(time.monotonic() < deadline, 'QMP startup timeout')
                            time.sleep(0.05)
                    with conn.makefile('rwb') as stream:
                        greeting = json.loads(stream.readline())
                        require('QMP' in greeting, 'invalid QMP greeting')
                        qmp(stream, 'qmp_capabilities')
                        if not default_profile:
                            check_rom_storage(stream, root, bios, rom_chip)
                            qmp(stream, 'cont')
                            deadline = time.monotonic() + 30
                        while not marker.exists() or MARKER not in marker.read_bytes():
                            require(not marker.exists() or b'F' not in marker.read_bytes(),
                                    'INT 10h / CRTC / text readback probe failed')
                            require(proc.poll() is None, 'QEMU exited during firmware POST')
                            if time.monotonic() >= deadline:
                                qmp(stream, 'stop')
                                for monitor_command in ('info registers',
                                                        'xp /4bx 0x40',
                                                        'xp /16hx 0xb8000'):
                                    try:
                                        print(qmp(stream, 'human-monitor-command',
                                                  {'command-line': monitor_command}))
                                    except (RuntimeError, OSError) as diagnostic:
                                        print(f'{monitor_command}: {diagnostic}')
                                raise RuntimeError('SeaBIOS boot marker timeout')
                            time.sleep(0.05)
                        firmware_log = errors if default_profile else debug
                        output = firmware_log.read_bytes()
                        for message in (b'SeaBIOS (version ',
                                        b'POST: enabling BIOS shadow RAM',
                                        b'POST: BIOS shadow RAM setup returned',
                                        b'POST: starting VGA option ROM',
                                        b'POST: VGA option ROM scan returned',
                                        b'POST: invoking INT 19h boot'):
                            require(message in output,
                                    f'missing firmware milestone {message!r}')
                        if not default_profile:
                            require(b'SeaBIOS: SeaBIOS (version ' not in errors.read_bytes(),
                                    'default firmware log duplicated explicit debugcon')
                        check_regions(qmp(stream, 'query-pci'), aperture,
                                      default_profile)
                        if default_profile:
                            dump = root / 'system-rom.bin'
                            qmp(stream, 'pmemsave', {
                                'val': (1 << 32) - bios.stat().st_size,
                                'size': bios.stat().st_size,
                                'filename': str(dump),
                            })
                            require(dump.read_bytes() == bios.read_bytes(),
                                    'default system ROM differs from pinned SeaBIOS')
                        check_screen(stream, root / 'screen.ppm')
                        qmp(stream, 'quit')
                require(proc.wait(timeout=10) == 0, 'QEMU exited abnormally')
            except Exception as error:
                for log in (debug, errors):
                    if log.exists():
                        print(f'--- {log.name} ---')
                        print(log.read_bytes()[-16384:].decode(errors='replace'))
                raise RuntimeError(f'{machine}/{model}/{rom_chip}: {error}') from error
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=10)
    print(f'{machine}/{model}/{rom_chip} (legacy decode={legacy_decode}): '
          'SeaBIOS POST, PCI resources, INT 10h and screen passed')


def check_real_mode_interrupt_log(qemu):
    """Exercise vector 5 without depending on SeaBIOS or its VGA ROM."""
    with tempfile.TemporaryDirectory(prefix='whp-int05-') as tmp:
        root = Path(tmp)
        rom = root / 'probe.bin'
        code = bytearray(65536)
        # Assembled with GNU as --32, .code16. Install an IRET handler,
        # execute INT 05 twice, replace handler with one that skips a
        # four-byte BOUND instruction, then trigger BOUND twice (2 > 1).
        # Emit Z at port E9 and halt. Reset vector jumps to F000:0000.
        probe = bytes.fromhex(
            'fa31c08ed0bc00708ed8c70614000001c706160000f0'
            'cd05cd05c70614001001b800f08ed8b8020062060002'
            '62060002bae900b05aeef4ebfd')
        code[:len(probe)] = probe
        code[0x100] = 0xcf
        code[0x110:0x119] = bytes.fromhex('5589e5834602045dcf')
        code[0x200:0x204] = bytes.fromhex('00000100')
        code[0xfff0:0xfff5] = bytes.fromhex('ea000000f0')
        rom.write_bytes(code)

        for detailed in (False, True):
            marker = root / 'marker'
            marker.unlink(missing_ok=True)
            log = root / 'interrupt.log'
            command = [
                str(qemu), '-machine', 'pc', '-accel', 'tcg,thread=single',
                '-cpu', 'qemu32', '-m', '64M', '-nodefaults', '-display',
                'none', '-serial', 'none', '-monitor', 'none', '-bios',
                str(rom), '-chardev', f'file,id=probe,path={marker}',
                '-device', 'isa-debugcon,iobase=0xe9,chardev=probe',
            ]
            if detailed:
                command += ['-d', 'int']
            with log.open('wb') as stderr:
                proc = subprocess.Popen(command, stdout=subprocess.DEVNULL,
                                        stderr=stderr, cwd=root)
                try:
                    deadline = time.monotonic() + 10
                    while not marker.exists() or b'Z' not in marker.read_bytes():
                        require(proc.poll() is None, 'interrupt probe exited')
                        require(time.monotonic() < deadline,
                                'real-mode interrupt probe did not return')
                        time.sleep(0.05)
                finally:
                    if proc.poll() is None:
                        proc.terminate()
                        try:
                            proc.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            proc.kill()
                            proc.wait()
            output = log.read_text(errors='replace')
            software = [line for line in output.splitlines()
                        if 'x86 real-mode: v=05 kind=software' in line]
            bound = [line for line in output.splitlines()
                     if 'x86 real-mode: v=05 kind=#BR' in line]
            operands = [line for line in output.splitlines()
                        if 'x86 real-mode BOUND16: addr=' in line]
            expected = 2 if detailed else 1
            require(len(operands) == expected,
                    f'incorrect BOUND operand trace counts: {operands}')
            for line in operands:
                address = line.split('addr=')[1].split()[0]
                require(int(address, 16) == 0xf0200
                        and 'index=2 low=0 high=1' in line,
                        f'wrong BOUND operands: {line}')
            require(len(software) == len(bound) == expected,
                    f'incorrect vector 5 trace counts: {software}, {bound}')
            for line, ip in zip(software, (0x18, 0x1a)):
                require(int(line.split('return-IP=')[1].split()[0], 16) == ip,
                        f'wrong software INT return IP: {line}')
            for line, ip in zip(bound, (0x28, 0x2c)):
                require(int(line.split('return-IP=')[1].split()[0], 16) == ip,
                        f'wrong BOUND fault IP: {line}')
    print('real-mode vector 5: software INT and #BR diagnostics passed')


def check_real_mode_bound_trace(qemu):
    """Reproduce the reported #BR with exact RAM PC, operand and stack."""
    with tempfile.TemporaryDirectory(prefix='whp-bound-trace-') as tmp:
        root = Path(tmp)
        rom = root / 'probe.bin'
        code = bytearray(65536)
        # GNU as --32, .code16, linked at zero. Copy a synthetic BOUND
        # instruction to 0652:07b8. DS=SS=0652, AX=5b16, SP=00dc.
        # DS:0153 holds 00b0,000c. Vector 5 checks the saved CS:IP,
        # SP and AX before skipping the four-byte instruction.
        # After IRET the RAM probe checks restored SP and AX.
        probe = bytes.fromhex(
            'fafc31c08ed88ec08ed0bc0070c70614004300c706160000f0'
            'c7067366b000c70675660c00bfd86cbe6c00b91d002ef3a4'
            'b852068ed88ed0bcdc00b8165beab80752065589e581fdd400'
            '7519817e02b8077512817e045206750b3d165b750683460204'
            '5dcfb046e6e9f4ebf96206530181fcdc00750c3d165b7507'
            'b05ae6e9f4ebfdb046e6e9f4ebfd')
        code[:len(probe)] = probe
        code[0xfff0:0xfff5] = bytes.fromhex('ea000000f0')
        rom.write_bytes(code)

        for icount in (False, True):
            marker = root / 'marker'
            marker.unlink(missing_ok=True)
            log = root / 'interrupt.log'
            command = [
                str(qemu), '-machine', 'pc', '-accel', 'tcg,thread=single',
                '-cpu', 'qemu32', '-m', '64M', '-nodefaults', '-display',
                'none', '-serial', 'none', '-monitor', 'none', '-no-reboot',
                '-bios', str(rom), '-chardev', f'file,id=probe,path={marker}',
                '-device', 'isa-debugcon,iobase=0xe9,chardev=probe',
                '-d', 'int',
            ]
            if icount:
                command += ['-icount', 'shift=0,sleep=off']
            with log.open('wb') as stderr:
                proc = subprocess.Popen(command, stdout=subprocess.DEVNULL,
                                        stderr=stderr, cwd=root)
                try:
                    deadline = time.monotonic() + 10
                    while True:
                        result = marker.read_bytes() if marker.exists() else b''
                        require(b'F' not in result, 'BOUND fault frame mismatch')
                        if b'Z' in result:
                            break
                        require(proc.poll() is None, 'BOUND probe exited')
                        require(time.monotonic() < deadline,
                                'BOUND probe did not return')
                        time.sleep(0.05)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=5)
            lines = log.read_text(errors='replace').splitlines()
            operands = [line for line in lines
                        if 'x86 real-mode BOUND16: addr=' in line]
            faults = [line for line in lines
                      if 'x86 real-mode: v=05 kind=#BR' in line]
            require(len(operands) == len(faults) == 1,
                    f'unexpected BOUND diagnostics: {operands}, {faults}')
            require(int(operands[0].split('addr=')[1].split()[0], 16) == 0x6673
                    and 'index=23318 low=176 high=12' in operands[0],
                    f'wrong BOUND operands: {operands[0]}')
            fields = dict(item.split('=', 1) for item in faults[0].split()
                          if '=' in item)
            for field, expected in (('CS.base', 0x6520), ('pc', 0x6cd8),
                                    ('return-IP', 0x7b8)):
                require(int(fields[field], 16) == expected,
                        f'wrong {field}: {faults[0]}')
            for field, expected in (('IP', (0x652, 0x7b8)),
                                    ('SP', (0x652, 0xdc))):
                require(tuple(int(part, 16) for part in fields[field].split(':'))
                        == expected, f'wrong {field}: {faults[0]}')
            require(fields['i'] == fields['hw'] == '0',
                    f'BOUND misclassified: {faults[0]}')
            print(f'real-mode BOUND trace: icount={icount}, frame passed')


def check_real_mode_bound_segment(qemu):
    """Check complete BOUND operand limit and real-mode fault priority."""
    with tempfile.TemporaryDirectory(prefix='whp-bound-segment-') as tmp:
        rom = Path(tmp) / 'probe.bin'
        code = bytearray(65536)
        # Generated from bound-segment.S with GNU as --32 and
        # ld -m elf_i386 -Ttext 0 --oformat binary. Keep the ROM
        # probe independent of host assembler availability.
        probe = bytes.fromhex(
            'fafc31c08ed88ed0bc0070c7061400d500c706160000f0c7063000d900c706320000f0c7'
            '063400dd00c706360000f0b800108ed831c9c706fcfffeffc706feff0100b8ffff6206fc'
            'ff85c90f85af00b80200b305be5a00bf5e006206fcffb30dbe6600bf6a006206fdffb30c'
            'be7200bf7700366206fdffbdfdffbe8000bf8300624600b30dbe8b00bf8f003e62460066'
            'c706f8fffeffffff66c706fcff0100000066b8ffffffff666206f8ffbeb200bfb7006662'
            '06f9ff66ba00000100bec300bfc60067620283f907753381fc0070752db010eb2bb705eb'
            '06b70ceb02b70d38df751b5589e581fdf86f7512397602750d817e0400f07506897e0241'
            '5dcfb011e6f4f4ebfd')
        code[:len(probe)] = probe
        code[0xfff0:0xfff5] = bytes.fromhex('ea000000f0')
        rom.write_bytes(code)
        for icount in (False, True):
            command = [
                str(qemu), '-machine', 'pc', '-accel', 'tcg,thread=single',
                '-cpu', 'qemu32', '-m', '32M', '-nodefaults', '-display',
                'none', '-serial', 'none', '-monitor', 'none', '-no-reboot',
                '-bios', str(rom), '-device',
                'isa-debug-exit,iobase=0xf4,iosize=4',
            ]
            if icount:
                command += ['-icount', 'shift=0,sleep=off']
            result = subprocess.run(command, timeout=15)
            require(result.returncode == 33,
                    f'BOUND segment probe icount={icount}: {result.returncode}')
            print(f'real-mode BOUND segment limits: icount={icount} passed')


def check_real_mode_stack_limit(qemu):
    """Exercise real-mode stack faults without firmware or guest disks."""
    with tempfile.TemporaryDirectory(prefix='whp-stack-limit-') as tmp:
        rom = Path(tmp) / 'probe.bin'
        code = bytearray(65536)
        # Assembled from stack-limit.S using GNU as --32 and
        # ld -m elf_i386 -Ttext 0 --oformat binary.
        probe = bytes.fromhex(
            'fa31c08ed8c7063000af00c706320000f0b800108ed08ed831c931e4b83412505885e40f'
            '859d003d34120f859600bcffffbe3a00ba3b00bff9ff5883fcff0f8582003d3412757dbe'
            '4d00ba4e00c383fcff7571bcfdffbe5f00ba6000bff7ffcb83fcfd755fbc0070bdffffbe'
            '7400ba7500bffa6fc981fc0070754983fdff7544bc0200be8c00ba8e00bffcff665083fc'
            '027531be9900baa100669ac400000000f083fc02751e83f9067519b010eb1789e339fb75'
            '0f3937750b817f0200f07504891741cfb011e6f4f4ebfd')
        code[:len(probe)] = probe
        code[0xfff0:0xfff5] = bytes.fromhex('ea000000f0')
        rom.write_bytes(code)
        for icount in (False, True):
            command = [
                str(qemu), '-machine', 'pc', '-accel', 'tcg,thread=single',
                '-cpu', 'qemu32', '-m', '32M', '-nodefaults', '-display',
                'none', '-serial', 'none', '-monitor', 'none', '-no-reboot',
                '-bios', str(rom), '-device',
                'isa-debug-exit,iobase=0xf4,iosize=4',
            ]
            if icount:
                command += ['-icount', 'shift=0,sleep=off']
            result = subprocess.run(command, timeout=15)
            require(result.returncode == 33,
                    f'#SS stack probe icount={icount}: {result.returncode}')
            print(f'real-mode stack limits: icount={icount} passed')


def check_real_mode_iret_limit(qemu):
    """Check valid IRETD and atomic #GP on an out-of-limit return."""
    with tempfile.TemporaryDirectory(prefix='whp-iret-limit-') as tmp:
        root = Path(tmp)
        rom = root / 'probe.bin'
        code = bytearray(65536)
        # GNU as --32, .code16, linked at offset zero. IVT[13] points
        # to F000:0051. IRETD at 0025 restores a valid IP and ignores
        # the upper CS word. IRETD at 003c attempts IP=10000h.
        # #GP handler verifies saved IP=003c, CS=F000, SP=6fee,
        # and the original invalid frame, then skips the instruction.
        # Z means all checks passed; F means a state mismatch.
        probe = bytes.fromhex(
            'fa31c08ed0bc00708ed8c70634005100c706360000f0'
            '666a02666800f0341266682700000066cf81fc0070754c'
            '666a02666800f0000066680000010066cf83c40c81fc'
            '0070753281fb3412752cb05aeb2a89e581fdee6f7520'
            '817e003c007519817e0200f0751266817e0600000100'
            '750883460002bb3412cfb046e6e9faf4ebfd')
        code[:len(probe)] = probe
        code[0xfff0:0xfff5] = bytes.fromhex('ea000000f0')
        rom.write_bytes(code)
        marker = root / 'marker'
        log = root / 'interrupt.log'
        command = [
            str(qemu), '-machine', 'pc', '-accel', 'tcg,thread=single',
            '-cpu', 'qemu32', '-m', '64M', '-nodefaults', '-display',
            'none', '-serial', 'none', '-monitor', 'none', '-no-reboot',
            '-bios', str(rom), '-chardev', f'file,id=probe,path={marker}',
            '-device', 'isa-debugcon,iobase=0xe9,chardev=probe', '-d', 'int',
        ]
        with log.open('wb') as stderr:
            proc = subprocess.Popen(command, stdout=subprocess.DEVNULL,
                                    stderr=stderr, cwd=root)
            try:
                deadline = time.monotonic() + 10
                while True:
                    result = marker.read_bytes() if marker.exists() else b''
                    require(b'F' not in result, 'IRETD state mismatch')
                    if b'Z' in result:
                        break
                    require(proc.poll() is None, 'IRETD probe exited')
                    require(time.monotonic() < deadline,
                            'IRETD limit probe did not return')
                    time.sleep(0.05)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=10)
        faults = [line for line in log.read_text(errors='replace').splitlines()
                  if 'x86 real-mode: v=0d kind=exception' in line]
        require(len(faults) == 1, f'expected exactly one #GP: {faults}')
        require(int(faults[0].split('return-IP=')[1].split()[0], 16) == 0x3c,
                f'wrong #GP fault IP: {faults[0]}')
    print('real-mode IRETD: valid return and atomic limit fault passed')


def check_sst020a_cpu_reads(qemu):
    """Execute a synthetic 256 KiB ROM independently of any BIOS or VGA."""
    with tempfile.TemporaryDirectory(prefix='whp-sst020a-read-') as tmp:
        rom = Path(tmp) / 'probe.bin'
        image = bytearray([0xff]) * (256 * 1024)
        image[0:4] = bytes.fromhex('40302010')
        image[0x10000:0x10004] = bytes.fromhex('80706050')
        image[0x1fffe:0x20004] = bytes.fromhex('3412c0b0a090')
        # GNU as --32: reset enters F000:0000, enables A20, loads a
        # flat GDT and jumps to protected mode at FFFF0046. Verify
        # distinct high ROM markers, the unaligned A17 boundary and
        # the full 128 KiB alias via REPE CMPSL. Finally jump into
        # the lower high ROM at FFFC0100, which emits debug-exit 10h.
        probe = bytes.fromhex(
            'fa fc e4 92 0c 02 24 fe e6 92 2e 66 0f 01 16 40'
            '00 0f 20 c0 66 83 c8 01 0f 22 c0 66 ea 46 00 ff'
            'ff 08 00 2e 8d b4 00 00 00 00 00 00 00 00 00 00'
            'ff ff 00 00 00 9a cf 00 ff ff 00 00 00 92 cf 00'
            '17 00 28 00 0f 00 66 b8 10 00 8e d8 8e c0 81 3d'
            '00 00 fc ff 40 30 20 10 75 4a 81 3d 00 00 fd ff'
            '80 70 60 50 75 3e 81 3d 00 00 fe ff c0 b0 a0 90'
            '75 32 81 3d 00 00 0e 00 c0 b0 a0 90 75 26 81 3d'
            'fe ff fd ff 34 12 c0 b0 75 1a be 00 00 fe ff bf'
            '00 00 0e 00 b9 00 80 00 00 f3 a7 75 07 b8 00 01'
            'fc ff ff e0 b0 20 e6 f4 f4 eb f9')
        image[0x30000:0x30000 + len(probe)] = probe
        image[0x100:0x105] = bytes.fromhex('b010e6f4f4')
        image[-16:-11] = bytes.fromhex('ea000000f0')
        rom.write_bytes(image)
        for chip in ('auto', 'sst39sf020a'):
            result = subprocess.run([
                str(qemu), '-machine', f'pc,rom-chip={chip}',
                '-accel', 'tcg,thread=single', '-cpu', 'qemu32',
                '-m', '32M', '-nodefaults', '-display', 'none',
                '-monitor', 'none', '-serial', 'none', '-no-reboot',
                '-bios', str(rom), '-device', 'isa-debug-exit,iobase=0xf4,iosize=4',
            ], timeout=15)
            require(result.returncode == 33,
                    f'{chip}: CPU ROM read/execute probe failed: {result.returncode}')
            print(f'{chip}: CPU high ROM and ISA alias reads, lower ROM fetch passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', type=Path, required=True)
    parser.add_argument('--bios', type=Path)
    parser.add_argument('--vgabios', type=Path)
    parser.add_argument('--stack-limit-only', action='store_true',
                        help='run only the real-mode stack limit probe')
    parser.add_argument('--bound-trace-only', action='store_true',
                        help='run only the synthetic real-mode BOUND trace')
    parser.add_argument('--rom-read-only', action='store_true',
                        help='run only the synthetic SST020A CPU read probe')
    parser.add_argument('--model', choices=('gd5446-pci', 'gd5446a-pci',
                                            'gd5446b-pci'),
                        help='run only the selected explicit device')
    parser.add_argument('--machine', default='pc',
                        help='machine for the focused device test')
    parser.add_argument('--cpu', help='CPU for the focused device test')
    parser.add_argument('--rom-chip', choices=('auto', *ROM_CAPACITY),
                        default='auto', help='system ROM backend for focused test')
    parser.add_argument('--legacy-decode', choices=('off', 'on', 'both'),
                        default='both', help='legacy PCI decoding for focused test')
    args = parser.parse_args()
    if args.stack_limit_only:
        check_real_mode_stack_limit(args.qemu.resolve(strict=True))
        return
    if args.bound_trace_only:
        qemu = args.qemu.resolve(strict=True)
        check_real_mode_bound_trace(qemu)
        check_real_mode_bound_segment(qemu)
        return
    if args.rom_read_only:
        check_sst020a_cpu_reads(args.qemu.resolve(strict=True))
        return
    if not args.bios or not args.vgabios:
        parser.error('--bios and --vgabios are required for POST tests')
    qemu, bios, vga = (p.resolve(strict=True)
                       for p in (args.qemu, args.bios, args.vgabios))
    require(vga.stat().st_size > 0, 'empty SeaVGABIOS')
    if args.rom_chip != 'auto' and not args.model:
        parser.error('--rom-chip requires --model')
    if args.model:
        if args.rom_chip != 'auto':
            require(bios.stat().st_size <= ROM_CAPACITY[args.rom_chip],
                    'BIOS exceeds selected ROM capacity')
        require(bios.stat().st_size in (64 * 1024, 128 * 1024, 256 * 1024),
                'expected a 64, 128 or 256 KiB SeaBIOS')
        aperture = (16 if args.model == 'gd5446a-pci' else 32) * MIB
        for decode in (False, True):
            if args.legacy_decode in ('both', 'on' if decode else 'off'):
                run_case(qemu, bios, vga, args.machine, args.model, aperture,
                         decode, cpu=args.cpu, rom_chip=args.rom_chip)
        return
    require(bios.stat().st_size == 256 * 1024, 'expected a 256 KiB SeaBIOS')
    check_sst020a_cpu_reads(qemu)
    check_real_mode_interrupt_log(qemu)
    check_real_mode_bound_trace(qemu)
    check_real_mode_bound_segment(qemu)
    check_real_mode_stack_limit(qemu)
    check_real_mode_iret_limit(qemu)
    # Exercise actual machine defaults first, then explicit device selection.
    run_case(qemu, bios, vga, 'pc', 'gd5446-pci', 32 * MIB, False,
             default_profile=True)
    run_case(qemu, bios, vga, 'pc', 'gd5446-pci', 32 * MIB, False)
    # Exercise exact-fit and larger flash arrays with the same 256 KiB BIOS.
    for chip in ('sst39sf020a', 'sst39sf040'):
        run_case(qemu, bios, vga, 'pc', 'gd5446b-pci', 32 * MIB, False,
                 rom_chip=chip)
    for machine in ('pc', 'pc-i440bx', 'q35'):
        for model, aperture in (('gd5446a-pci', 16 * MIB),
                                ('gd5446b-pci', 32 * MIB)):
            run_case(qemu, bios, vga, machine, model, aperture)
            if model == 'gd5446b-pci':
                run_case(qemu, bios, vga, machine, model, aperture, False)


if __name__ == '__main__':
    main()
