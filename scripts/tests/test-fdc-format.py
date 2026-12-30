#!/usr/bin/env python3
"""Exercise the FDC's actual fixed-geometry FORMAT TRACK handlers."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[2] / "hw/block/fdc.c").read_text()


def extract(name):
    start = source.index(name + "(")
    start = source.rfind("\n", 0, start) + 1
    return source[start:source.index("\n}", start) + 2]


preamble = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define FD_SECTOR_LEN 512
#define FD_SECTOR_SC 2
#define NUM_SIDES(d) 2
#define FD_DOR_SELMASK 3
#define SET_CUR_DRV(c, n) ((c)->unit = (n))
#define FD_DOR_DMAEN 8
#define FD_DSR_DRATEMASK 3
#define FD_STATE_FORMAT 2
#define FD_STATE_MULTI 1
#define FD_DIR_WRITE 0
#define FD_MSR_RQM 128
#define FD_MSR_DIO 64
#define FD_MSR_NONDMA 32
#define FD_SR0_ABNTERM 0x40
#define FD_SR1_MA 1
#define FD_SR1_NW 2
typedef struct {
    bool inserted;
    uint8_t data[36][512];
} Block;
typedef struct {
    Block *blk;
    bool ro, media_validated;
    uint8_t track, head, sect, last_sect, max_track, media_rate;
} FDrive;
typedef struct {
    unsigned unit, dor, dsr, data_state, data_dir, data_pos, data_len, msr;
    void *dma;
    int dma_chann;
    FDrive drive;
    uint8_t fifo[512];
    unsigned st0, st1, finishes;
} FDCtrl;
typedef struct {
    void (*hold_DREQ)(void *, int);
    void (*schedule)(void *);
} IsaDmaClass;
static unsigned holds, schedules, writes;
static void hold(void *dma, int channel) {(void)dma; assert(channel == 2); holds++;}
static void schedule(void *dma) {(void)dma; schedules++;}
static IsaDmaClass klass = {hold, schedule};
#define ISADMA_GET_CLASS(dma) (&klass)
static FDrive *get_cur_drv(FDCtrl *c) {return &c->drive;}
static bool blk_is_inserted(Block *blk) {return blk->inserted;}
static int fd_offset(FDrive *drv) {return (drv->sect - 1) * 512;}
static int fdctrl_accounted_sector_io(Block *blk, int offset, void *buf, bool wr)
{
    assert(wr && offset >= 0 && offset < 36 * 512);
    memcpy(blk->data[offset / 512], buf, 512);
    writes++;
    return 0;
}
static void fdctrl_stop_transfer(FDCtrl *c, unsigned st0, unsigned st1, unsigned st2)
{
    assert(!st2);
    c->st0 = st0; c->st1 = st1; c->finishes++;
    c->data_state &= ~FD_STATE_FORMAT;
}
"""

tests = r"""
int main(void)
{
    unsigned cases = 0;
    for (unsigned count = 9; count <= 36; count *= 2)
    for (unsigned dma = 0; dma <= 1; dma++)
    for (unsigned fill = 0; fill < 256; fill++)
    for (unsigned fault = 0; fault < 9; fault++) {
        Block blk = { .inserted = true };
        FDCtrl c = { .drive = { .blk = &blk, .media_validated = true,
                               .track = 79, .last_sect = count,
                               .max_track = 80, .media_rate = 0 },
                      .dor = dma ? FD_DOR_DMAEN : 0,
                      .dma_chann = 2, .msr = FD_MSR_RQM };
        c.fifo[1] = 4; c.fifo[2] = 2; c.fifo[3] = count; c.fifo[5] = fill;
        if (fault == 1) c.fifo[3]--;
        if (fault == 2) c.drive.ro = true;
        if (fault == 3) c.dsr = 1;
        if (fault == 4) blk.inserted = false;
        holds = schedules = writes = 0;
        fdctrl_handle_format_track(&c, 0);
        assert(c.drive.last_sect == count);
        if (fault >= 1 && fault <= 4) {
            assert(c.finishes == 1 && c.st0 == FD_SR0_ABNTERM);
            assert(c.st1 == (fault == 2 ? FD_SR1_NW : FD_SR1_MA));
            assert(!writes && !holds && !schedules);
        } else {
            assert(!c.finishes && c.data_len == 4 * count);
            assert(holds == dma && schedules == dma);
            assert(!!(c.msr & FD_MSR_NONDMA) == !dma);
            assert(!!(c.msr & FD_MSR_RQM) == !dma);
            for (unsigned i = 0; i < count; i++) {
                c.fifo[4*i] = 79; c.fifo[4*i+1] = 1;
                c.fifo[4*i+2] = count - i; c.fifo[4*i+3] = 2;
            }
            if (fault == 5) c.fifo[0] = 80;
            if (fault == 6) c.fifo[1] = 0;
            if (fault == 7) c.fifo[2] = 0;
            if (fault == 8) c.fifo[6] = c.fifo[2];
            fdctrl_finish_format(&c);
            assert(c.finishes == 1 && writes == (fault ? 0 : count));
            assert(c.st0 == (fault ? FD_SR0_ABNTERM : 0));
            assert(c.st1 == (fault ? FD_SR1_MA : 0));
            for (unsigned i = 0; i < 36; i++)
            for (unsigned j = 0; j < 512; j++)
                assert(blk.data[i][j] == (!fault && i < count ? fill : 0));
        }
        cases++;
    }
    printf("%u fixed-geometry format command and ID/fill cases passed\n", cases);
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-fdc-format-") as temp:
    path = Path(temp)
    c = path / "test.c"
    c.write_text(preamble + "\n".join(extract(n) for n in (
        "fdctrl_format_ids_valid", "fdctrl_finish_format",
        "fdctrl_handle_format_track")) + tests)
    exe = path / "test"
    subprocess.run(["cc", "-std=c11", "-O1", "-Wall", "-Wextra",
                    "-Wno-unused-parameter", "-Werror", "-fsanitize=undefined",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
