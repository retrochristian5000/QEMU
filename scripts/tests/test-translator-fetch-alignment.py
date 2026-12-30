#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check actual translator loads and execute raw x86 streams crossing pages."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def check_fetch(work):
    path = Path(__file__).resolve().parents[2] / "accel/tcg/translator.c"
    src = path.read_text()
    start = src.index("static bool translator_ld(")
    body = src[start:src.index("\nstatic void record_save(", start)]
    stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdalign.h>
typedef uint64_t vaddr;
typedef int64_t tb_page_addr_t;
typedef struct { int unused; } CPUArchState;
typedef struct { tb_page_addr_t page0, page1; } TranslationBlock;
typedef struct {
    TranslationBlock *tb;
    void *host_addr[2];
    vaddr pc_first;
    int max_insns, num_insns;
} DisasContextBase;
#define TARGET_PAGE_SIZE 4096u
#define TARGET_PAGE_MASK (~(vaddr)(TARGET_PAGE_SIZE - 1))
#define likely(x) (x)
#define unlikely(x) (x)
#define tcg_debug_assert assert
#define QEMU_IS_ALIGNED(a, n) (((a) & ((n)-1)) == 0)
static unsigned atomics, lookups;
static void *next_host;
#define qatomic_read(ptr) ({ \
    assert(QEMU_IS_ALIGNED((uintptr_t)(ptr), sizeof(*(ptr)))); \
    atomics++; __atomic_load_n(ptr, __ATOMIC_RELAXED); })
static tb_page_addr_t tb_page_addr0(TranslationBlock *tb) { return tb->page0; }
static tb_page_addr_t tb_page_addr1(TranslationBlock *tb) { return tb->page1; }
static void tb_set_page_addr0(TranslationBlock *tb, tb_page_addr_t a) { tb->page0 = a; }
static void tb_set_page_addr1(TranslationBlock *tb, tb_page_addr_t a) { tb->page1 = a; }
static void tb_unlock_pages(TranslationBlock *tb) { (void)tb; }
static void tb_unlock_page1(tb_page_addr_t a, tb_page_addr_t b) { (void)a; (void)b; }
static void tb_lock_page1(tb_page_addr_t a, tb_page_addr_t b) { (void)a; (void)b; }
static tb_page_addr_t get_page_addr_code_hostp(CPUArchState *env, vaddr pc, void **p)
{
    (void)env;
    assert(pc == 0x2000);
    lookups++;
    *p = next_host;
    return 0x9000;
}
static void stw_he_p(void *p, uint16_t v) { memcpy(p, &v, 2); }
static void stl_he_p(void *p, uint32_t v) { memcpy(p, &v, 4); }
static void stq_he_p(void *p, uint64_t v) { memcpy(p, &v, 8); }
"""
    checks = r"""
int main(void)
{
    alignas(16) uint8_t a[4112], b[4112];
    for (unsigned h0=0; h0<8; h0++) {
        for (unsigned h1=0; h1<8; h1++) {
            for (unsigned i=0; i<4096; i++) {
                a[h0+i] = (i*37+1)&255;
                b[h1+i] = (i*19+5)&255;
            }
            for (unsigned p=0; p<24; p++) {
                vaddr pc = p<8 ? 0x1000+p : 0x1ff8+(p-8);
                for (unsigned len=1; len<=8; len*=2) {
                    TranslationBlock tb = {0x3000, -1};
                    DisasContextBase db = {&tb, {a+h0, 0}, 0x1000, 1, 1};
                    next_host = b+h1;
                    uint8_t out[10];
                    memset(out, 0xcc, sizeof(out));
                    atomics = lookups = 0;
                    assert(translator_ld(NULL, &db, out+1, pc, len));
                    assert(out[0] == 0xcc && out[1+len] == 0xcc);
                    for (unsigned i=0; i<len; i++) {
                        vaddr pos=pc+i;
                        uint8_t want = pos<0x2000 ? a[h0+pos-0x1000] : b[h1+pos-0x2000];
                        assert(out[1+i] == want);
                    }
                    assert(lookups == (pc+len>0x2000));
                    vaddr final_pc=pc;
                    unsigned final_len=len;
                    uintptr_t host=(uintptr_t)(a+h0+(pc-0x1000));
                    if (pc>=0x2000) {
                        host=(uintptr_t)(b+h1+(pc-0x2000));
                    } else if (pc+len>0x2000) {
                        final_len=pc+len-0x2000;
                        final_pc=0x2000;
                        host=(uintptr_t)(b+h1);
                    }
                    unsigned should_atomic=(final_len==2 || final_len==4 || final_len==8)
                        && QEMU_IS_ALIGNED(final_pc|host, final_len);
                    assert(atomics == should_atomic);
                }
            }
        }
    }
}
"""
    c, exe = work / "fetch.c", work / "fetch"
    c.write_text(stub + body + checks)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("6144 translator read/alignment cases passed", flush=True)


def make_rom(work, clang, objcopy):
    snippets = (
        (bytes.fromhex("66 b8 78 56 34 12 cb"), 0x12345678),
        (bytes.fromhex("67 66 8b 05 00 60 00 00 cb"), 0x89abcdef),
        (bytes.fromhex("66 05 78 56 34 12 cb"), 0x225486b8),
        (bytes.fromhex("b8 66 f3 cb"), 0x1020f366),
        (bytes.fromhex("66 c7 06 10 60 67 66 f3 0f cb"), 0x10203040),
    )
    source = """
.code16
.text
.global start
start:
    cli
    cld
    movw $0xf000, %ax
    movw %ax, %ds
    movw $0x1000, %ax
    movw %ax, %es
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movl $0x89abcdef, %es:0x6000
"""
    cases = 0
    for boundary in (0x2000, 0x4000):
        for offset in range(-8, 1):
            address = boundary + offset
            for n, (code, result) in enumerate(snippets):
                source += f"""
    movl $0, %es:0x6010
    movw $code{n}, %si
    movw ${address}, %di
    movw ${len(code)}, %cx
    rep movsb
    pushw %ds
    pushw %es
    popw %ds
    movl $0x10203040, %eax
    lcall $0x1000, ${address}
    popw %ds
    cmpl ${result}, %eax
    jne fail
"""
                if n == 4:
                    source += "    cmpl $0x0ff36667, %es:0x6010\n    jne fail\n"
                cases += 1
    source += """
    movb $0x10, %al
    jmp finish
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
1:  hlt
    jmp 1b
"""
    for n, (code, _) in enumerate(snippets):
        source += f"code{n}: .byte " + ",".join(hex(x) for x in code) + "\n"
    source += ".org 0xfff0\nljmp $0xf000, $start\n.org 0x10000\n"
    asm, obj, rom = (work / name for name in ("test.S", "test.o", "test.bin"))
    asm.write_text(source)
    if clang:
        subprocess.run([clang, "-target", "i386-unknown-none-elf", "-c",
                        str(asm), "-o", str(obj)], check=True)
    else:
        subprocess.run(["as", "--32", str(asm), "-o", str(obj)], check=True)
    subprocess.run([objcopy, "-O", "binary", "-j", ".text", str(obj), str(rom)],
                   check=True)
    assert rom.stat().st_size == 65536
    return rom, cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", type=Path)
    parser.add_argument("--clang")
    parser.add_argument("--objcopy", default="objcopy")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="translator-fetch-") as tmp:
        work = Path(tmp)
        check_fetch(work)
        rom, cases = make_rom(work, args.clang, args.objcopy)
        if args.qemu:
            for mode in ("off", "on"):
                result = subprocess.run([
                    str(args.qemu.resolve()), "-machine", "pc", "-cpu", "486",
                    "-accel", f"tcg,thread=single,split-wx={mode}", "-nodefaults",
                    "-display", "none", "-monitor", "none", "-serial", "none",
                    "-no-reboot", "-bios", str(rom), "-device",
                    "isa-debug-exit,iobase=0xf4,iosize=4",
                ], timeout=20, capture_output=True, text=True)
                if result.returncode != 33:
                    raise RuntimeError(f"split-wx={mode}: exit {result.returncode}\n{result.stderr}")
                print(f"{cases} real-mode opcode streams passed (split-wx={mode})",
                      flush=True)
        else:
            print(f"Assembled {cases} real-mode opcode stream cases")


if __name__ == "__main__":
    main()
