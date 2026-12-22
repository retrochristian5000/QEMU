#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the actual ATAPI PIO submission and completion reset boundaries."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / "hw/ide/atapi.c").read_text()
body = src[src.index("static void cd_read_sector_cb("):
           src.index("void ide_atapi_cmd_ok(")]
sense_body = src[src.index("void ide_atapi_io_error("):
                 src.index("static uint16_t atapi_byte_count_limit(")]
sense_body = sense_body.replace("ide_atapi_io_error(", "test_io_error(")
stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <stddef.h>
#define BUSY_STAT 0x80
#define ATAPI_INT_REASON_IO 2
#define ATAPI_SECTOR_SIZE 2048
#define BLOCK_ACCT_READ 0
#define NOT_READY 2
#define MEDIUM_ERROR 3
#define ILLEGAL_REQUEST 5
#define ASC_MEDIUM_NOT_PRESENT 0x3a
#define ASC_LOGICAL_BLOCK_OOR 0x21
#define ASC_UNRECOVERED_READ_ERROR 0x11
#define DIV_ROUND_UP(x, y) (((x) + (y) - 1) / (y))
#define trace_cd_read_sector_cb(...) ((void)0)
#define trace_cd_read_sector(...) ((void)0)
typedef struct {
    int elementary_transfer_size, io_buffer_index, cd_sector_size;
    int lba, nsector, lcyl, hcyl, packet_transfer_size, status;
    uint32_t atapi_subq_lba;
    int io_buffer_total_len, qiov, acct;
    bool atapi_pio_resetting;
    void *blk, *pio_aiocb;
    uint8_t *io_buffer;
} IDEState;
static unsigned failed, done, invalid, started, reqs, errors, published;
static int last_error, expanded, acct, request;
static int sense_key, asc;
static void ide_atapi_cmd_error(IDEState *s, int key, int code)
{ (void)s; sense_key=key; asc=code; }
static void *blk_get_stats(void *b) { return b; }
static void block_acct_failed(void *b, int *c) { (void)b; (void)c; failed++; }
static void block_acct_done(void *b, int *c) { (void)b; (void)c; done++; }
static void block_acct_invalid(void *b, int k) { (void)b; (void)k; invalid++; }
static void block_acct_start(void *b, int *c, int n, int k)
{ (void)b; (void)c; (void)n; (void)k; started++; }
static void ide_atapi_io_error(IDEState *s, int error)
{ (void)s; errors++; last_error=error; }
static void cd_expand_raw_sectors(IDEState *s, int n)
{ (void)s; expanded += n; }
static bool atapi_pio_start(IDEState *s, uint8_t *buf, int n)
{ assert(buf == s->io_buffer && n == s->cd_sector_size); published++; return false; }
static void ide_atapi_cmd_reply_end(IDEState *s) { (void)s; assert(0); }
static void qemu_iovec_init_buf(int *q, void *b, int n)
{ (void)b; *q=n; }
static void *ide_buffered_readv(IDEState *s, int64_t sector, int *q, int n,
                                void (*cb)(void*, int), void *opaque)
{
    (void)cb;
    assert(opaque == s && sector == 4 * s->lba && n == 4 && *q == 2048);
    reqs++;
    return &request;
}
"""
checks = r"""
int main(void)
{
    uint8_t buffer[4096];
    for (int raw = 0; raw < 2; raw++) {
        for (int resetting = 0; resetting < 2; resetting++) {
            for (int outcome = 0; outcome < 3; outcome++) {
                failed=done=invalid=started=reqs=errors=published=expanded=0;
                int size = raw ? 2352 : 2048;
                int ret = outcome == 0 ? 0 : outcome == 1 ? -ECANCELED : -EIO;
                IDEState s = { .io_buffer=buffer, .io_buffer_total_len=4096,
                               .cd_sector_size=size, .elementary_transfer_size=size,
                               .packet_transfer_size=size, .lba=17, .blk=&acct };
                assert(!cd_read_sector(&s) && s.pio_aiocb == &request);
                assert(reqs == 1 && started == 1 && (s.status & BUSY_STAT));
                s.atapi_pio_resetting = resetting;
                /* Reset or corrupted state must not divide by a cleared size. */
                if (resetting)
                    s.cd_sector_size = 0;
                cd_read_sector_cb(&s, ret);
                assert(s.pio_aiocb == NULL);
                if (resetting) {
                    assert(failed == 1 && !done && !errors && !published);
                    assert(s.lba == 17 && s.packet_transfer_size == size);
                } else if (ret) {
                    assert(failed == 1 && errors == 1 && last_error == ret);
                    assert(!done && !published);
                } else {
                    assert(done == 1 && published == 1 && !failed && !errors);
                    assert(s.lba == 18 && s.packet_transfer_size == 0);
                    assert(s.atapi_subq_lba == 17);
                    assert(expanded == raw);
                }
            }
        }
    }
    IDEState bad = {.io_buffer=buffer, .io_buffer_total_len=4096};
    invalid=0;
    assert(cd_read_sector(&bad) == -EINVAL && invalid == 1);
    failed=errors=0;
    cd_read_sector_cb(&bad, 0);
    assert(failed == 1 && errors == 1 && last_error == -EINVAL);
    test_io_error(&bad, -EIO);
    assert(sense_key == 3 && asc == 0x11);
    test_io_error(&bad, -ENOMEDIUM);
    assert(sense_key == 2 && asc == 0x3a);
    test_io_error(&bad, -EINVAL);
    assert(sense_key == 5 && asc == 0x21);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="qemu-atapi-pio-reset-") as temp:
    c = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    c.write_text(stub + body + sense_body + checks)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("ATAPI PIO reset: 12 completion/cancellation and 2 invalid-size checks passed")
print("ATAPI read error: media failure, absent medium and invalid address distinguished")
