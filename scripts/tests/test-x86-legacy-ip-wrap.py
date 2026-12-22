#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise near relative IP wrapping inside a linear translation page."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROM = r"""
    .code16
    .text
    .org 0
    .globl start
start:
    cli
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movw %ax, %ds

    /* CS=0101h has base 1010h, not a page boundary. FFFCh and
     * the untruncated destination 10004h share the same linear page. */
    movw $0x101, %ax
    movw %ax, %es
    movw $0x06eb, %es:0xfffc
    movb $0xea, %es:4
    movw $forward_ok, %es:5
    movw $0xf000, %es:7
    /* If the branch selects the unmasked linear target, fail explicitly. */
    movw $0x1101, %ax
    movw %ax, %es
    movw $0x11b0, %es:4
    movw $0xf4e6, %es:6
    ljmp $0x101, $0xfffc
forward_ok:
    /* Backward branch across IP zero in another unaligned segment. */
    movw $0x201, %ax
    movw %ax, %es
    movw $0xf2eb, %es:4     /* next IP=6, minus 14 -> FFF8 */
    movb $0xea, %es:0xfff8
    movw $backward_ok, %es:0xfff9
    movw $0xf000, %es:0xfffb
    movw $0x200, %ax
    movw %ax, %es
    movw $0x11b0, %es:8
    movw $0xf4e6, %es:10
    ljmp $0x201, $4
backward_ok:
    /* Ordinary same-page branch must continue working. */
    movw $0x301, %ax
    movw %ax, %es
    movw $0x02eb, %es:4
    movb $0xea, %es:8
    movw $finish, %es:9
    movw $0xf000, %es:11
    ljmp $0x301, $4
finish:
    movb $0x10, %al
    outb %al, $0xf4
    hlt
    jmp finish
    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


def check_emitter(work):
    source = (Path(__file__).resolve().parents[2] /
              'target/i386/tcg/translate-generic.c.inc').read_text()
    start = source.index('static void gen_jmp_rel(DisasContext *s, MemOp ot, int diff, int tb_num)\n{')
    body = source[start:source.index('\n}', start) + 2]
    stub = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
typedef uint64_t target_ulong;
typedef unsigned MemOp;
#define MO_16 1
#define MO_32 2
#define MO_64 3
#define CF_PCREL 1
#define TARGET_PAGE_MASK (~UINT64_C(0xfff))
#define DISAS_JUMP 1
#define DISAS_EOB_ONLY 2
#define DISAS_NORETURN 3
typedef struct { target_ulong pc_first; void *tb; int is_jmp; } Base;
typedef struct {
    Base base; target_ulong pc, pc_save, cs_base;
    bool code64, code32, jmp_opt, cc_op_dirty;
} DisasContext;
#define CODE64(s) ((s)->code64)
#define CODE32(s) ((s)->code32)
static unsigned cflags;
#define tb_cflags(tb) (cflags)
static target_ulong ip;
#define cpu_eip (&ip)
static bool chained;
static bool translator_is_same_page(const Base *b, target_ulong v)
{ return ((b->pc_first ^ v) & TARGET_PAGE_MASK) == 0; }
static bool translator_use_goto_tb(const Base *b, target_ulong v)
{ return translator_is_same_page(b, v); }
static void tcg_gen_addi_tl(target_ulong *d, target_ulong *s, target_ulong v)
{ *d = *s + v; }
static void tcg_gen_andi_tl(target_ulong *d, target_ulong *s, target_ulong v)
{ *d = *s & v; }
static void tcg_gen_movi_tl(target_ulong *d, target_ulong v) { *d = v; }
static void tcg_gen_goto_tb(int n) { (void)n; chained = true; }
static void tcg_gen_exit_tb(void *tb, int n) { (void)tb; (void)n; }
static void gen_eob(DisasContext *s, int j) { s->base.is_jmp = j; }
"""
    checks = r"""
static void check(target_ulong cs, target_ulong pc, unsigned length,
                  int diff, MemOp ot, bool code32, bool code64,
                  unsigned flags, target_ulong initial, target_ulong expected,
                  bool chain)
{
    DisasContext s = {.base.pc_first=pc, .pc=pc+length, .pc_save=pc,
                      .cs_base=cs, .code32=code32, .code64=code64, .jmp_opt=true};
    ip=initial; cflags=flags; chained=false;
    gen_jmp_rel(&s, ot, diff, 0);
    if (ip != expected || chained != chain) {
        fprintf(stderr, "ip=%llx expected=%llx chain=%d expected=%d\n",
                (unsigned long long)ip, (unsigned long long)expected,
                chained, chain);
        assert(0);
    }
}
int main(void)
{
    check(0x1010,0x1100c,2,6,MO_16,0,0,CF_PCREL,0xfffc,4,0);
    check(0x2010,0x2014,2,-14,MO_16,0,0,CF_PCREL,4,0xfff8,0);
    check(0x3010,0x3014,2,2,MO_16,0,0,CF_PCREL,4,8,1);
    check(0x1010,0x100c,2,6,MO_32,1,0,CF_PCREL,0xfffffffc,4,0);
    check(0x1010,0x1014,2,-14,MO_32,1,0,CF_PCREL,4,0xfffffff8,0);
    /* Alias: translated page differs from the executing page, a wrap
     * must still be safe even if the translation-time result fits. */
    check(0x1010,0x200c,2,6,MO_16,0,0,CF_PCREL,0xfffc,4,0);
    check(0,0x100000004,2,2,MO_64,0,1,CF_PCREL,0x100000004,0x100000008,1);
    check(0x1000,0x1004,2,2,MO_16,0,0,CF_PCREL,4,8,1);
    check(0x1010,0x1100c,2,6,MO_16,0,0,0,0xfffc,4,0);
}
"""
    c, exe = work / 'emitter.c', work / 'emitter'
    c.write_text(stub + body + checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
    print('9 legacy relative IP wrap/chaining cases passed')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--qemu', required=True, type=Path)
    parser.add_argument('--assemble-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='qemu-legacy-ip-') as tmp:
        work = Path(tmp)
        check_emitter(work)
        asm, obj, rom = (work / name for name in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0', '--oformat',
                        'binary', '-e', 'start', str(obj), '-o', str(rom)], check=True)
        assert rom.stat().st_size == 65536
        if args.assemble_only:
            print('Real-mode unaligned CS branch ROM assembled')
            return
        for cpu, extras in (('max', []), ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(rom), '-device',
                'isa-debug-exit,iobase=0xf4,iosize=0x4', *extras,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extras}: exit={result.returncode}\n{result.stderr}')
            print(f'{cpu} {extras}: unaligned CS near branches passed')


if __name__ == '__main__':
    main()
