#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Validate cooked-CD sub-Q metadata and READ CD transfer field handling."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
mmc = (root / "include/hw/block/mmc-rom.h").read_text()
subq = mmc[mmc.index("static inline void mmc_rom_subq_address("):
          mmc.rindex("#endif")]
ata = (root / "hw/ide/atapi.c").read_text()
read_cd = ata[ata.index("static void cmd_read_cd("):
              ata.index("static void cmd_seek(")]
stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define ILLEGAL_REQUEST 5
#define ASC_LOGICAL_BLOCK_OOR 0x21
#define ASC_INV_FIELD_IN_CMD_PACKET 0x24
#define ASC_ILLEGAL_MODE_FOR_TRACK 0x64
typedef struct { uint64_t nb_sectors; } IDEState;
typedef enum {CDROM_SECTOR_MATCH, CDROM_SECTOR_MISMATCH,
              CDROM_SECTOR_RESERVED} CdromSectorMatch;
static CdromSectorMatch cdrom_mode1_expected_type(uint8_t b)
{ unsigned type=(b>>2)&7; return type==0||type==2 ? CDROM_SECTOR_MATCH :
                               type<6 ? CDROM_SECTOR_MISMATCH : CDROM_SECTOR_RESERVED; }
static int asc, transfer, ok;
static uint32_t ldl_be_p(const uint8_t *p)
{ return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }
static void ide_atapi_cmd_error(IDEState *s, int key, int code)
{ (void)s; assert(key==5); asc=code; }
static void ide_atapi_cmd_ok(IDEState *s) { (void)s; ok++; }
static int validate_bcl(IDEState *s) { (void)s; return 1; }
static void ide_atapi_cmd_read(IDEState *s, unsigned lba, unsigned count, int size)
{ (void)s; assert(lba==0 && count==1); transfer=size; }
"""
checks = r"""
int main(void)
{
    uint8_t b[26];
    unsigned cases=0;
    for (unsigned f=0; f<256; f++) {
        for (unsigned track=0; track<3; track++) {
            memset(b,0xa5,sizeof(b));
            int want = f==1 && !track ? 16 :
                       (f==2 && !track)||(f==3 && track==1) ? 24 : -1;
            int n=mmc_rom_subchannel(b, true, f, track, false, 76);
            assert(n==want);
            if (n>0) {
                assert(b[0]==0 && b[1]==0 && b[2]==0 && b[3]==n-4);
                assert(b[4]==f && b[n]==0xa5);
                if (f==1) {
                    assert(b[5]==0x14 && b[6]==1 && b[7]==1);
                    assert(ldl_be_p(b+8)==76 && ldl_be_p(b+12)==76);
                } else {
                    assert(b[8]==0);
                }
            }
            cases++;
        }
    }
    assert(mmc_rom_subchannel(b, false, 255, 2, false, 0)==4);
    assert(ldl_be_p(b)==0);
    assert(mmc_rom_subchannel(b, true, 1, 0, true, 76)==16);
    assert(ldl_be_p(b+8)==0x00000301 && ldl_be_p(b+12)==0x00000101);
    IDEState s={.nb_sectors=64};
    for (unsigned extra=0; extra<8; extra++) {
        for (unsigned sub=0; sub<256; sub++) {
            uint8_t cmd[12]={0xbe,8,0,0,0,0,0,0,1,0x10|extra,sub};
            asc=transfer=ok=0;
            cmd_read_cd(&s,cmd);
            if (extra||sub) assert(asc==0x24 && !transfer && !ok);
            else assert(!asc && transfer==2048 && !ok);
            cases++;
        }
    }
    assert(cases==2816);
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-subq-") as tmp:
    c, exe = Path(tmp) / "test.c", Path(tmp) / "test"
    c.write_text(stub + subq + read_cd + checks)
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("2816 subchannel format/track and READ CD ancillary field checks passed")
