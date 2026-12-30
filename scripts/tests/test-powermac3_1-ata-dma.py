#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Guard MacIO ATA/ATAPI DMA dispatch, residuals and completion lifetime."""
from pathlib import Path

src = (Path(__file__).resolve().parents[2] / "hw/ide/macio.c").read_text()

def section(start, end):
    return src.split(start, 1)[1].split(end, 1)[0]

account = section("static void pmac_ide_dma_account(", "static void pmac_ide_atapi_finish(")
atapi_finish = section("static void pmac_ide_atapi_finish(", "static void pmac_ide_atapi_transfer_cb(")
atapi = section("static void pmac_ide_atapi_transfer_cb(", "static void pmac_ide_transfer_cb(")
ata = section("static void pmac_ide_transfer_cb(", "static void pmac_ide_transfer(DBDMA_io *io)")
dispatch = section("static void pmac_ide_transfer(DBDMA_io *io)", "static void pmac_ide_flush(")

assert "len = MIN(io->len, s->io_buffer_size);" in dispatch
assert "qemu_sglist_add(&s->sg, io->addr, len);" in dispatch
assert "io->len -= len;" in account
assert "s->io_buffer_size -= len;" in account
assert "s->io_buffer_index += len;" in account
assert "io->len = 0;" not in dispatch
assert "s->io_buffer + s->io_buffer_index" in dispatch
assert "result == MEMTX_OK" in dispatch
assert "block_acct_start" not in dispatch
assert "ide_atapi_cmd_ok(s);" in atapi_finish
assert "ide_atapi_io_error(s, ret);" in atapi_finish
assert "ret < 0 || s->io_buffer_size == 0" in atapi_finish
assert "if (s->io_buffer_size == 0)" in ata
assert "s->status = READY_STAT | SEEK_STAT;" in ata
assert "ide_bus_set_irq(s->bus);" in ata
assert "ide_dma_error(s);" in ata
for cb in (ata, atapi):
    assert "s->bus->dma->aiocb = NULL;" in cb
    assert "pmac_ide_dma_account(s, io, s->sg.size);" in cb
    assert "qemu_sglist_destroy(&s->sg);" in cb

assert "((int64_t)s->lba << 11)" in dispatch
assert "ide_get_sector(s) << 9" in dispatch
assert "pmac_ide_atapi_transfer_cb, io);" in dispatch
for label, next_label, fn in (
    ("case IDE_DMA_READ:", "case IDE_DMA_WRITE:", "dma_blk_read"),
    ("case IDE_DMA_WRITE:", "case IDE_DMA_TRIM:", "dma_blk_write"),
    ("case IDE_DMA_TRIM:", "default:", "ide_issue_trim"),
):
    body = dispatch.split(label, 1)[1].split(next_label, 1)[0]
    assert fn in body
    assert "pmac_ide_transfer_cb, io" in body
    assert "pmac_ide_atapi_transfer_cb" not in body

print("MacIO ATA/ATAPI DMA residual and completion source guards passed")
