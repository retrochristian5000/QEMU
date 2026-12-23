#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check AC adapter, battery and power cord behaviour from a Linux guest.

A busybox initramfs reports /sys/class/power_supply and the per-GPE
interrupt counters in /sys/firmware/acpi/interrupts over the serial port.
Linux re-reads _PSR when sysfs is read, so only a GPE counter that moves
proves the GPE -> SCI -> Notify path.

Laptop (-device acad -device battery), on pc and q35:
  AC adapter on, battery charging, then pulling and replugging the cord
  must switch adapter and battery without stopping the machine.
Desktop (no battery):
  pulling the cord stops the machine (G3); on ICH9 the next boot sees
  GEN_PMCON_3.PWR_FLR. When the cord returns, q35 boots with AFTERG3_EN=0
  and stays off with AFTERG3_EN=1; pc follows ac-power-loss-boot. A CF9h
  write of 06h clears AFTERG3_EN (Intel 316972, 13.8.1.3).
"""

import argparse
import gzip
import json
from pathlib import Path
import re
import select
import shutil
import socket
import subprocess
import tempfile
import time

INIT = r'''#!/bin/busybox sh
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sys /sys
sysfs() { cat "$1" 2>/dev/null || echo -; }
snapshot() {
    line=""
    for s in /sys/class/power_supply/*; do
        [ -e "$s" ] || continue
        n=${s##*/}
        case "$(sysfs $s/type)" in
        Mains) line="$line $n:online=$(sysfs $s/online)" ;;
        Battery) line="$line $n:$(sysfs $s/status),$(sysfs $s/capacity)" ;;
        esac
    done
    for g in 08 0B; do
        n=$(sysfs /sys/firmware/acpi/interrupts/gpe$g | awk '{print $1}')
        line="$line gpe$g=$n"
    done
    echo "$line"
}
lpc=/sys/bus/pci/devices/0000:00:1f.0/config
if [ -e $lpc ]; then
    v=$(dd if=$lpc bs=1 skip=164 count=1 2>/dev/null | od -An -tx1)
    echo "PWRTEST: pmcon3=$(echo $v | tr -d ' ')"
fi
echo "PWRTEST: ready"
last=""
while :; do
    now=$(snapshot)
    if [ "$now" != "$last" ]; then
        echo "PWRTEST: state$now"
        last="$now"
    fi
    sleep 0.1
done
'''


def cpio_newc(entries):
    """entries: (name, mode, data). Returns a newc archive."""
    out = bytearray()
    ino = 1
    for name, mode, data in list(entries) + [('TRAILER!!!', 0, b'')]:
        raw = name.encode() + b'\0'
        out += b'070701' + b''.join(b'%08X' % v for v in (
            ino, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(raw), 0))
        out += raw
        out += b'\0' * (-len(out) % 4)
        out += data
        out += b'\0' * (-len(out) % 4)
        ino += 1
    return bytes(out)


class Qmp:
    def __init__(self, path, deadline):
        while True:
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.connect(str(path))
                break
            except OSError:
                self.sock.close()
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.05)
        self.buf = b''
        self.read(deadline)
        self.cmd('qmp_capabilities')

    def read(self, deadline):
        while b'\n' not in self.buf:
            left = deadline - time.monotonic()
            if left <= 0:
                raise TimeoutError('QMP')
            if select.select([self.sock], [], [], left)[0]:
                chunk = self.sock.recv(65536)
                if not chunk:
                    raise EOFError('QMP closed')
                self.buf += chunk
        line, self.buf = self.buf.split(b'\n', 1)
        return json.loads(line)

    def cmd(self, name, **arguments):
        msg = {'execute': name}
        if arguments:
            msg['arguments'] = arguments
        self.sock.sendall((json.dumps(msg) + '\n').encode())
        deadline = time.monotonic() + 30
        while True:
            reply = self.read(deadline)
            if 'return' in reply:
                return reply['return']
            if 'error' in reply:
                raise RuntimeError(f'{name}: {reply["error"]["desc"]}')

    def hmp(self, line):
        return self.cmd('human-monitor-command', **{'command-line': line})


class Guest:
    def __init__(self, args, root, label, machine, devices):
        self.label = label
        self.log = root / f'{label}.serial'
        qmp_path = root / f'{label}.qmp'
        cmd = [str(args.qemu), '-M', f'{machine},accel=tcg', '-m', '512M',
               '-nodefaults', '-display', 'none', '-no-shutdown',
               '-kernel', str(args.kernel), '-initrd', str(root / 'initrd.gz'),
               '-append', 'console=ttyS0 quiet panic=-1',
               '-chardev', f'file,id=ser,path={self.log}',
               '-serial', 'chardev:ser',
               '-chardev', f'socket,id=qmp,path={qmp_path},server=on,wait=on',
               '-mon', 'chardev=qmp,mode=control']
        for dev in devices:
            cmd += ['-device', dev]
        for d in args.rom_path:
            cmd += ['-L', d]
        if args.bios:
            cmd += ['-bios', str(args.bios)]
        self.proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.PIPE, text=True)
        self.qmp = Qmp(qmp_path, time.monotonic() + 30)
        self.seen = 0

    def text(self):
        return self.log.read_text(errors='replace') if self.log.exists() else ''

    def wait(self, pattern, timeout, what):
        """Wait for a new serial line matching pattern; return its match."""
        rx = re.compile(pattern)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            lines = self.text().splitlines()
            for i in range(self.seen, len(lines)):
                m = rx.search(lines[i])
                if m:
                    self.seen = i + 1
                    return m
            if self.proc.poll() is not None:
                break
            time.sleep(0.2)
        raise AssertionError(f'{what}: no line matching {pattern!r}')

    def quiet_for(self, seconds, what):
        before = len(self.text())
        time.sleep(seconds)
        if len(self.text()) != before:
            raise AssertionError(f'{what}: guest kept running')

    def status(self):
        return self.qmp.cmd('query-status')['status']

    def close(self):
        try:
            self.qmp.cmd('quit')
        except Exception:
            pass
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        err = self.proc.stderr.read().strip() if self.proc.stderr else ''
        return err


def pmcon3(q):
    """ICH9 GEN_PMCON_3 via config mechanism #1 (00:1f.0, offset A4h)."""
    q.hmp('o /l 0xcf8 0x8000f8a4')
    return int(q.hmp('i /b 0xcfc').split()[-1], 16)


def gpe(m, n):
    return int(m.group(n)) if m.group(n).isdigit() else -1


STATE = (r'state ADP0:online=(\d) BAT0:([A-Za-z ]+),(\d+) '
         r'gpe08=(\d+|-) gpe0B=(\d+|-)')


def laptop(g):
    q = g.qmp
    g.wait('PWRTEST: ready', 240, 'boot')
    m = g.wait(STATE, 30, 'initial state')
    assert m.group(1) == '0' and m.group(2) == 'Discharging', m.group(0)
    bat, adp = gpe(m, 4), gpe(m, 5)

    q.cmd('ac-adapter-set-state', connected=True)
    m = re.search(STATE, g.wait(r'state ADP0:online=1 ', 30,
                                'adapter on').string)
    assert gpe(m, 5) > adp, f'GPE 0Bh did not fire: {m.group(0)}'
    adp = gpe(m, 5)

    q.cmd('battery-set-state', state={
        'present': True, 'charging': True, 'discharging': False,
        'charge-percent': 80, 'rate': 1500})
    m = re.search(STATE, g.wait(r'BAT0:Charging,80 ', 30, 'charging').string)
    assert gpe(m, 4) > bat, f'GPE 08h did not fire: {m.group(0)}'
    bat = gpe(m, 4)

    q.cmd('power-cord-set-state', connected=False)
    m = re.search(STATE, g.wait(r'ADP0:online=0 BAT0:Discharging,80 ',
                                30, 'cord pulled on battery').string)
    assert gpe(m, 4) > bat and gpe(m, 5) > adp, m.group(0)
    assert g.status() == 'running', 'laptop stopped on cord pull'
    cord = q.cmd('query-power-cord')
    assert cord == {'connected': False, 'power-lost': False}, cord

    q.cmd('power-cord-set-state', connected=True)
    g.wait(r'ADP0:online=1 BAT0:Charging,80 ', 30, 'cord back')
    return 'adapter, charging and cord pull/replug reached the guest via GPE'


def desktop(g, machine, boot_back):
    q = g.qmp
    m = g.wait(r'PWRTEST: (pmcon3=(\w+)|ready)', 240, 'boot')
    ich9 = m.group(1).startswith('pmcon3')
    if ich9:
        g.wait('PWRTEST: ready', 30, 'boot')
    if machine == 'q35' and not boot_back:
        # Firmware setup "stay off after AC loss": AFTERG3_EN = 1.
        q.hmp('o /l 0xcf8 0x8000f8a4')
        q.hmp('o /b 0xcfc 0x01')
    if machine == 'q35' and boot_back:
        assert not (pmcon3(q) & 2), 'PWR_FLR set before any power loss'
        q.hmp('o /b 0xcfc 0x02')                  # Software cannot set it.
        assert not (pmcon3(q) & 2), 'PWR_FLR became software-settable'
    q.cmd('power-cord-set-state', connected=False)
    st = g.status()
    assert st == 'shutdown', f'desktop still {st} without power'
    assert q.cmd('query-power-cord') == {'connected': False,
                                         'power-lost': True}
    g.quiet_for(2, 'cord pulled')
    try:
        q.cmd('cont')
        raise AssertionError('cont ran a machine without power')
    except RuntimeError:
        pass
    q.cmd('system_reset')                   # Power button, cord still out.
    q.cmd('cont')
    time.sleep(1)
    st = g.status()
    assert st == 'shutdown', f'ran without power after reset+cont: {st}'
    g.quiet_for(2, 'reset+cont without power')

    q.cmd('power-cord-set-state', connected=True)
    if boot_back:
        m = g.wait(r'PWRTEST: (pmcon3=(\w+)|ready)', 240, 'boot after power')
        if ich9:
            flags = int(m.group(2), 16)
            assert flags & 2, f'PWR_FLR not set after power loss: {m.group(0)}'
            q.hmp('o /b 0xcfc 0x02')              # R/WC: one clears it.
            assert not (pmcon3(q) & 2), 'PWR_FLR not cleared by writing 1'
        return 'power loss stopped it; it booted when the cord returned' + (
            ' with PWR_FLR set' if ich9 else '')
    g.quiet_for(3, 'stay off after AC loss')
    st = g.status()
    assert st == 'shutdown', f'should stay off, is {st}'
    if machine == 'q35':
        q.hmp('o /l 0xcf8 0x8000f8a4')
        assert int(q.hmp('i /b 0xcfc').split()[-1], 16) & 1, 'AFTERG3_EN lost'
    # Power button equivalent.
    q.cmd('system_reset')
    q.cmd('cont')
    g.wait('PWRTEST: ready', 240, 'switched on')
    if machine == 'q35':
        q.hmp('o /b 0xcf9 0x06')                  # Hard reset clears it.
        g.wait('PWRTEST: ready', 240, 'boot after CF9h reset')
        q.hmp('o /l 0xcf8 0x8000f8a4')
        val = int(q.hmp('i /b 0xcfc').split()[-1], 16)
        assert not (val & 1), f'CF9h 06h kept AFTERG3_EN: {val:#x}'
        return ('stayed off with AFTERG3_EN=1, power button booted it, '
                'CF9h 06h cleared AFTERG3_EN')
    return 'stayed off with ac-power-loss-boot=off, power button booted it'


RUNS = (
    ('pc laptop', 'pc', ['acad', 'battery'], lambda g: laptop(g)),
    ('q35 laptop', 'q35', ['acad', 'battery'], lambda g: laptop(g)),
    ('pc desktop, stay off', 'pc', [], lambda g: desktop(g, 'pc', False)),
    ('pc desktop, boot', 'pc,ac-power-loss-boot=on', [],
     lambda g: desktop(g, 'pc', True)),
    ('q35 desktop, AFTERG3_EN=0', 'q35', [], lambda g: desktop(g, 'q35', True)),
    ('q35 desktop, AFTERG3_EN=1', 'q35', [],
     lambda g: desktop(g, 'q35', False)),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', required=True, type=Path)
    parser.add_argument('--kernel', required=True, type=Path,
                        help='x86-64 Linux with ACPI AC/battery built in')
    parser.add_argument('--busybox', type=Path,
                        default=shutil.which('busybox'))
    parser.add_argument('--bios', type=Path, help='SeaBIOS image')
    parser.add_argument('--rom-path', action='append', default=[],
                        help='extra firmware directory (-L)')
    parser.add_argument('--only', action='append', default=[],
                        help='run only labels containing this text')
    args = parser.parse_args()
    if not args.busybox:
        parser.error('busybox not found; pass --busybox')
    ok = True
    with tempfile.TemporaryDirectory(prefix='acpi-power-') as tmp:
        root = Path(tmp)
        archive = cpio_newc([
            ('bin', 0o40755, b''), ('proc', 0o40755, b''),
            ('sys', 0o40755, b''), ('dev', 0o40755, b''),
            ('bin/busybox', 0o100755, Path(args.busybox).read_bytes()),
            ('init', 0o100755, INIT.encode())])
        (root / 'initrd.gz').write_bytes(gzip.compress(archive, 1))
        for label, machine, devices, check in RUNS:
            if args.only and not any(o in label for o in args.only):
                continue
            start = time.monotonic()
            g = Guest(args, root, label.replace(' ', '-').replace(',', ''),
                      machine, devices)
            try:
                result = check(g)
                print(f'{label}: passed, {result} '
                      f'({time.monotonic() - start:.0f}s)')
            except (AssertionError, RuntimeError, TimeoutError,
                    EOFError) as e:
                ok = False
                print(f'{label}: FAILED, {e}')
                for line in g.text().splitlines()[-6:]:
                    print(f'    {line}')
            err = g.close()
            if not ok and err:
                print('  ' + err.replace('\n', '\n  ')[:1500])
    return 0 if ok else 1


if __name__ == '__main__':
    raise SystemExit(main())
