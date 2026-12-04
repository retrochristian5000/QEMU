/*
 * QEMU DMA emulation
 *
 * Copyright (c) 2003-2004 Vassili Karpov (malc)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "hw/isa/isa.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/dma/i8257.h"
#include "exec/cpu-common.h"
#include "system/physmem.h"
#include "qapi/error.h"
#include "qemu/main-loop.h"
#include "qemu/module.h"
#include "qemu/log.h"
#include "trace.h"
#include "isa-dma-transfer.h"


/* #define DEBUG_DMA */

#define dolog(...) fprintf (stderr, "dma: " __VA_ARGS__)
#ifdef DEBUG_DMA
#define linfo(...) fprintf (stderr, "dma: " __VA_ARGS__)
#define ldebug(...) fprintf (stderr, "dma: " __VA_ARGS__)
#else
#define linfo(...)
#define ldebug(...)
#endif

#define ADDR 0
#define COUNT 1

enum {
    CMD_MEMORY_TO_MEMORY = 0x01,
    CMD_FIXED_ADDRESS    = 0x02,
    CMD_BLOCK_CONTROLLER = 0x04,
    CMD_COMPRESSED_TIME  = 0x08,
    CMD_CYCLIC_PRIORITY  = 0x10,
    CMD_EXTENDED_WRITE   = 0x20,
    CMD_LOW_DREQ         = 0x40,
    CMD_LOW_DACK         = 0x80,
    CMD_NOT_SUPPORTED    = CMD_MEMORY_TO_MEMORY | CMD_FIXED_ADDRESS
    | CMD_COMPRESSED_TIME | CMD_CYCLIC_PRIORITY | CMD_EXTENDED_WRITE
    | CMD_LOW_DREQ | CMD_LOW_DACK

};

static void i8257_dma_run(void *opaque);
static int i8257_phony_handler(void *opaque, int nchan, int dma_pos,
                               int dma_len);

/* A change to the high controller can unblock the low controller. */
static void i8257_dma_run_pair(I8257State *d)
{
    i8257_dma_run(d);
    if (d->cascade_slave) {
        i8257_dma_run(d->cascade_slave);
    }
}

static const int channels[8] = {-1, 2, 3, 1, -1, -1, -1, 0};

static void i8257_write_page(void *opaque, uint32_t nport, uint32_t data)
{
    I8257State *d = opaque;
    int ichan;

    ichan = channels[nport & 7];
    if (-1 == ichan) {
        qemu_log_mask(LOG_GUEST_ERROR, "dma: invalid channel %#x %#x\n",
                      nport, data);
        return;
    }
    d->regs[ichan].page = data;
}

static void i8257_write_pageh(void *opaque, uint32_t nport, uint32_t data)
{
    I8257State *d = opaque;
    int ichan;

    ichan = channels[nport & 7];
    if (-1 == ichan) {
        qemu_log_mask(LOG_GUEST_ERROR, "dma: invalid channel %#x %#x\n",
                      nport, data);
        return;
    }
    d->regs[ichan].pageh = data;
}

static uint32_t i8257_read_page(void *opaque, uint32_t nport)
{
    I8257State *d = opaque;
    int ichan;

    ichan = channels[nport & 7];
    if (-1 == ichan) {
        qemu_log_mask(LOG_GUEST_ERROR, "dma: invalid channel read %#x\n",
                      nport);
        return 0;
    }
    return d->regs[ichan].page;
}

static uint32_t i8257_read_pageh(void *opaque, uint32_t nport)
{
    I8257State *d = opaque;
    int ichan;

    ichan = channels[nport & 7];
    if (-1 == ichan) {
        qemu_log_mask(LOG_GUEST_ERROR, "dma: invalid channel read %#x\n",
                      nport);
        return 0;
    }
    return d->regs[ichan].pageh;
}

static inline void i8257_init_chan(I8257State *d, int ichan)
{
    I8257Regs *r;

    r = d->regs + ichan;
    r->now[ADDR] = r->base[ADDR] << d->dshift;
    r->now[COUNT] = 0;
}

static inline int i8257_getff(I8257State *d)
{
    int ff;

    ff = d->flip_flop;
    d->flip_flop = !ff;
    return ff;
}

static uint64_t i8257_read_chan(void *opaque, hwaddr nport, unsigned size)
{
    I8257State *d = opaque;
    int ichan, nreg, iport, ff, val, dir;
    I8257Regs *r;

    iport = (nport >> d->dshift) & 0x0f;
    ichan = iport >> 1;
    nreg = iport & 1;
    r = d->regs + ichan;

    dir = ((r->mode >> 5) & 1) ? -1 : 1;
    ff = i8257_getff(d);
    if (nreg)
        val = (r->base[COUNT] << d->dshift) - r->now[COUNT];
    else
        val = r->now[ADDR] + r->now[COUNT] * dir;

    ldebug ("read_chan %#x -> %d\n", iport, val);
    return (val >> (d->dshift + (ff << 3))) & 0xff;
}

static void i8257_write_chan(void *opaque, hwaddr nport, uint64_t data,
                             unsigned int size)
{
    I8257State *d = opaque;
    int iport, ichan, nreg;
    I8257Regs *r;

    iport = (nport >> d->dshift) & 0x0f;
    ichan = iport >> 1;
    nreg = iport & 1;
    r = d->regs + ichan;
    if (i8257_getff(d)) {
        r->base[nreg] = (r->base[nreg] & 0xff) | ((data << 8) & 0xff00);
        i8257_init_chan(d, ichan);
    } else {
        r->base[nreg] = (r->base[nreg] & 0xff00) | (data & 0xff);
    }
}

static void i8257_write_cont(void *opaque, hwaddr nport, uint64_t data,
                             unsigned int size)
{
    I8257State *d = opaque;
    int iport, ichan = 0;

    iport = (nport >> d->dshift) & 0x0f;
    switch (iport) {
    case 0x00:                  /* command */
        if ((data != 0) && (data & CMD_NOT_SUPPORTED)) {
            qemu_log_mask(LOG_UNIMP, "%s: cmd 0x%02"PRIx64" not supported\n",
                          __func__, data);
            return;
        }
        d->command = data;
        if (d->piix_82c37) {
            i8257_dma_run_pair(d);
        }
        break;

    case 0x01:
        ichan = data & 3;
        if (data & 4) {
            d->status |= 1 << (ichan + 4);
        }
        else {
            d->status &= ~(1 << (ichan + 4));
        }
        d->status &= ~(1 << ichan);
        i8257_dma_run(d);
        break;

    case 0x02:                  /* single mask */
        if (data & 4)
            d->mask |= 1 << (data & 3);
        else
            d->mask &= ~(1 << (data & 3));
        i8257_dma_run_pair(d);
        break;

    case 0x03:                  /* mode */
        {
            ichan = data & 3;
#ifdef DEBUG_DMA
            {
                int op, ai, dir, opmode;
                op = (data >> 2) & 3;
                ai = (data >> 4) & 1;
                dir = (data >> 5) & 1;
                opmode = (data >> 6) & 3;

                linfo ("ichan %d, op %d, ai %d, dir %d, opmode %d\n",
                       ichan, op, ai, dir, opmode);
            }
#endif
            d->regs[ichan].mode = data;
            break;
        }

    case 0x04:                  /* clear flip flop */
        d->flip_flop = 0;
        break;

    case 0x05:                  /* reset */
        /* Do not carry a deferred DMA request across master clear. */
        if (d->dma_bh_scheduled) {
            qemu_bh_cancel(d->dma_bh);
            d->dma_bh_scheduled = false;
        }
        d->flip_flop = 0;
        d->mask = d->piix_82c37 ? 0x0f : 0xff;
        d->status = 0;
        d->command = 0;
        break;

    case 0x06:                  /* clear mask for all channels */
        d->mask = 0;
        i8257_dma_run_pair(d);
        break;

    case 0x07:                  /* write mask for all channels */
        d->mask = d->piix_82c37 ? data & 0x0f : data;
        i8257_dma_run_pair(d);
        break;

    default:
        qemu_log_mask(LOG_GUEST_ERROR, "dma: unknown iport %#x\n", iport);
        break;
    }

#ifdef DEBUG_DMA
    if (0xc != iport) {
        linfo ("write_cont: nport %#06x, ichan % 2d, val %#06x\n",
               nport, ichan, data);
    }
#endif
}

static uint64_t i8257_read_cont(void *opaque, hwaddr nport, unsigned size)
{
    I8257State *d = opaque;
    int iport, val;

    iport = (nport >> d->dshift) & 0x0f;
    switch (iport) {
    case 0x00:                  /* status */
        val = d->status;
        d->status &= 0xf0;
        break;
    case 0x01:                  /* legacy mask alias / PIIX write request */
        val = d->piix_82c37 ? 0 : d->mask;
        break;
    case 0x07:                  /* PIIX read all mask bits */
        val = d->piix_82c37 ? d->mask & 0x0f : 0;
        break;
    default:
        val = 0;
        break;
    }

    ldebug ("read_cont: nport %#06x, iport %#04x val %#x\n", nport, iport, val);
    return val;
}

static bool i8257_dma_has_autoinitialization(IsaDma *obj, int nchan)
{
    I8257State *d = I8257(obj);
    return (d->regs[nchan & 3].mode >> 4) & 1;
}

static void i8257_dma_hold_DREQ(IsaDma *obj, int nchan)
{
    I8257State *d = I8257(obj);
    int ichan;

    ichan = nchan & 3;
    d->status |= 1 << (ichan + 4);
    i8257_dma_run(d);
}

static void i8257_dma_release_DREQ(IsaDma *obj, int nchan)
{
    I8257State *d = I8257(obj);
    int ichan;

    ichan = nchan & 3;
    d->status &= ~(1 << (ichan + 4));
    i8257_dma_run(d);
}

static void i8257_channel_run(I8257State *d, int ichan)
{
    int ncont = d->dshift;
    int n;
    I8257Regs *r = &d->regs[ichan];
#ifdef DEBUG_DMA
    int dir, opmode;

    dir = (r->mode >> 5) & 1;
    opmode = (r->mode >> 6) & 3;

    if (dir) {
        dolog ("DMA in address decrement mode\n");
    }
    if (opmode != 1) {
        dolog ("DMA not in single mode select %#x\n", opmode);
    }
#endif

    n = r->transfer_handler (r->opaque, ichan + (ncont << 2),
                             r->now[COUNT], (r->base[COUNT] + 1) << ncont);
    r->now[COUNT] = n;
    ldebug ("dma_pos %d size %d\n", n, (r->base[COUNT] + 1) << ncont);
    if (n == (r->base[COUNT] + 1) << ncont) {
        ldebug("transfer done\n");
        d->status |= (1 << ichan);
        if (r->mode & 0x10) {
            /* Auto-init reloads the address and count at terminal count. */
            i8257_init_chan(d, ichan);
        } else if (d->piix_82c37) {
            /* A non-auto-init 82C37 channel is masked at terminal count. */
            d->mask |= 1 << ichan;
        }
    }
}

/*
 * PIIX DMA1 is cascaded through DMA2 channel 0 (system channel 4).
 * Both command-disable bits and the cascade mask gate service.
 * Requests remain pending until the group is enabled again.
 */
static bool i8257_dma_group_enabled(const I8257State *d)
{
    const I8257State *master = d->cascade_master;

    if (!d->piix_82c37) {
        return true;
    }
    if (d->command & CMD_BLOCK_CONTROLLER) {
        return false;
    }
    return !master || (!(master->command & CMD_BLOCK_CONTROLLER) &&
                       !(master->mask & 1));
}

static void i8257_dma_run(void *opaque)
{
    I8257State *d = opaque;
    int ichan;
    int rearm = 0;

    if (!i8257_dma_group_enabled(d)) {
        return;
    }
    if (d->running) {
        rearm = 1;
        goto out;
    } else {
        d->running = 1;
    }

    for (ichan = 0; ichan < 4 && i8257_dma_group_enabled(d); ichan++) {
        int mask = 1 << ichan;
        I8257Regs *r = &d->regs[ichan];
        int total = (r->base[COUNT] + 1) << d->dshift;

        if (!(d->mask & mask) && (d->status & (mask << 4)) &&
            r->transfer_handler != i8257_phony_handler &&
            ((r->mode & 0x10) || r->now[COUNT] < total)) {
            i8257_channel_run(d, ichan);
            total = (r->base[COUNT] + 1) << d->dshift;
            if ((d->status & (mask << 4)) && !(d->mask & mask) &&
                ((r->mode & 0x10) || r->now[COUNT] < total)) {
                rearm = 1;
            }
        }
    }

    d->running = 0;
out:
    if (rearm) {
        qemu_bh_schedule_idle(d->dma_bh);
        d->dma_bh_scheduled = true;
    }
}

/* The idle bottom half has consumed its pending notification. */
static void i8257_dma_bh(void *opaque)
{
    I8257State *d = opaque;

    d->dma_bh_scheduled = false;
    i8257_dma_run(d);
}

static bool i8257_dma_channel_available(IsaDma *obj, int nchan)
{
    I8257State *d = I8257(obj);

    /* AT channels 0-3 are byte channels; 5-7 are word channels.
     * Channel 4 is cascade, not an expansion-card DMA request. */
    return nchan >= 0 && nchan <= 7 && nchan != 4 &&
           (nchan >> 2) == d->dshift &&
           d->regs[nchan & 3].transfer_handler == i8257_phony_handler;
}

static bool i8257_dma_rebind_channel(IsaDma *obj, int oldchan, int newchan,
                                     IsaDmaTransferHandler handler,
                                     void *opaque)
{
    I8257State *d = I8257(obj);
    I8257Regs *old, *next;

    if (oldchan < 0 || oldchan > 7 || oldchan == 4 ||
        (oldchan >> 2) != d->dshift ||
        !i8257_dma_channel_available(obj, newchan)) {
        return false;
    }
    old = &d->regs[oldchan & 3];
    next = &d->regs[newchan & 3];
    if (old->transfer_handler != handler || old->opaque != opaque ||
        (d->status & ((0x10 << (oldchan & 3)) |
                      (0x10 << (newchan & 3)))) || d->running) {
        return false;
    }
    next->transfer_handler = handler;
    next->opaque = opaque;
    old->transfer_handler = i8257_phony_handler;
    old->opaque = NULL;
    return true;
}

static void i8257_dma_register_channel(IsaDma *obj, int nchan,
                                       IsaDmaTransferHandler transfer_handler,
                                       void *opaque)
{
    I8257State *d = I8257(obj);
    I8257Regs *r;
    int ichan;

    ichan = nchan & 3;

    r = d->regs + ichan;
    r->transfer_handler = transfer_handler;
    r->opaque = opaque;
}

static bool i8257_is_verify_transfer(I8257Regs *r)
{
    return (r->mode & 0x0c) == 0;
}

/*
 * One data path for all ISA controller profiles. Keep ordinary increasing
 * transfers contiguous and use a bounded scratch buffer only for reversed
 * runs. Never write into the device's source buffer.
 */
static int i8257_dma_memory(IsaDma *obj, int nchan, void *buf, int pos,
                           int len, bool write)
{
    I8257State *d = I8257(obj);
    I8257Regs *r = &d->regs[nchan & 3];
    unsigned shift = d->dshift;
    bool linear = d->pageh_base >= 0;
    bool decrement = r->mode & 0x20;
    uint32_t page = ((uint32_t)(r->pageh & 0x7f) << 24) |
                    ((uint32_t)r->page << 16);
    uint32_t start = r->now[ADDR];
    uint8_t scratch[4096];
    uint8_t *data = buf;
    int done = 0;
    unsigned total = ((unsigned)r->base[COUNT] + 1) << shift;

    if (pos < 0 || len <= 0 || (unsigned)pos >= total) {
        return 0;
    }
    len = MIN((unsigned)len, total - pos);
    if (i8257_is_verify_transfer(r)) {
        if (!write) {
            memset(buf, 0, len);
        }
        return len;
    }

    /*
     * The PIIX 82C37 transfer type controls the memory bus strobes.
     * Never perform a transfer opposite to the programmed direction,
     * or treat the reserved transfer type as a valid memory cycle.
     * Keep the legacy controller's historical behavior unchanged.
     */
    if (d->piix_82c37 &&
        (r->mode & 0x0c) != (write ? 0x04 : 0x08)) {
        return 0;
    }

    if (linear) {
        start |= page;
    }
    while (done < len) {
        unsigned remaining = len - done;
        ISADMASpan span = isa_dma_span(page, start, shift, linear,
                                     decrement, pos + done,
                                     decrement ? MIN(remaining,
                                                     sizeof(scratch))
                                               : remaining);

        if (span.reverse) {
            if (write) {
                isa_dma_reverse_units(scratch, data + done, span.len, shift);
                physical_memory_write(span.addr, scratch, span.len);
            } else {
                physical_memory_read(span.addr, scratch, span.len);
                isa_dma_reverse_units(data + done, scratch, span.len, shift);
            }
        } else if (write) {
            physical_memory_write(span.addr, data + done, span.len);
        } else {
            physical_memory_read(span.addr, data + done, span.len);
        }
        done += span.len;
    }
    return done;
}

static int i8257_dma_read_memory(IsaDma *obj, int nchan, void *buf, int pos,
                                 int len)
{
    return i8257_dma_memory(obj, nchan, buf, pos, len, false);
}

static int i8257_dma_write_memory(IsaDma *obj, int nchan, void *buf, int pos,
                                  int len)
{
    return i8257_dma_memory(obj, nchan, buf, pos, len, true);
}

/* request the emulator to transfer a new DMA memory block ASAP (even
 * if the idle bottom half would not have exited the iothread yet).
 */
static void i8257_dma_schedule(IsaDma *obj)
{
    I8257State *d = I8257(obj);
    if (d->dma_bh_scheduled) {
        qemu_notify_event();
    }
}

static void i8257_reset(DeviceState *dev)
{
    I8257State *d = I8257(dev);
    i8257_write_cont(d, (0x05 << d->dshift), 0, 1);
}

static int i8257_phony_handler(void *opaque, int nchan, int dma_pos,
                               int dma_len)
{
    trace_i8257_unregistered_dma(nchan, dma_pos, dma_len);
    return dma_pos;
}


static const MemoryRegionOps channel_io_ops = {
    .read = i8257_read_chan,
    .write = i8257_write_chan,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

/* IOport from page_base */
static const MemoryRegionPortio page_portio_list[] = {
    { 0x01, 3, 1, .write = i8257_write_page, .read = i8257_read_page, },
    { 0x07, 1, 1, .write = i8257_write_page, .read = i8257_read_page, },
    PORTIO_END_OF_LIST(),
};

/* IOport from pageh_base */
static const MemoryRegionPortio pageh_portio_list[] = {
    { 0x01, 3, 1, .write = i8257_write_pageh, .read = i8257_read_pageh, },
    { 0x07, 3, 1, .write = i8257_write_pageh, .read = i8257_read_pageh, },
    PORTIO_END_OF_LIST(),
};

static const MemoryRegionOps cont_io_ops = {
    .read = i8257_read_cont,
    .write = i8257_write_cont,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static const VMStateDescription vmstate_i8257_regs = {
    .name = "dma_regs",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_INT32_ARRAY(now, I8257Regs, 2),
        VMSTATE_UINT16_ARRAY(base, I8257Regs, 2),
        VMSTATE_UINT8(mode, I8257Regs),
        VMSTATE_UINT8(page, I8257Regs),
        VMSTATE_UINT8(pageh, I8257Regs),
        VMSTATE_UINT8(dack, I8257Regs),
        VMSTATE_UINT8(eop, I8257Regs),
        VMSTATE_END_OF_LIST()
    }
};

static int i8257_post_load(void *opaque, int version_id)
{
    I8257State *d = opaque;
    i8257_dma_run(d);

    return 0;
}

static const VMStateDescription vmstate_i8257 = {
    .name = "dma",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = i8257_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(command, I8257State),
        VMSTATE_UINT8(mask, I8257State),
        VMSTATE_UINT8(flip_flop, I8257State),
        VMSTATE_INT32(dshift, I8257State),
        VMSTATE_STRUCT_ARRAY(regs, I8257State, 4, 1, vmstate_i8257_regs,
                             I8257Regs),
        VMSTATE_END_OF_LIST()
    }
};

static void i8257_realize(DeviceState *dev, Error **errp)
{
    ISADevice *isa = ISA_DEVICE(dev);
    I8257State *d = I8257(dev);
    int i;

    if (d->dshift != 0 && d->dshift != 1) {
        error_setg(errp, "ISA DMA address shift must be 0 or 1");
        return;
    }

    memory_region_init_io(&d->channel_io, OBJECT(dev), &channel_io_ops, d,
                          "dma-chan", 8 << d->dshift);
    memory_region_add_subregion(isa_address_space_io(isa),
                                d->base, &d->channel_io);

    isa_register_portio_list(isa, &d->portio_page,
                             d->page_base, page_portio_list, d,
                             "dma-page");
    if (d->pageh_base >= 0) {
        isa_register_portio_list(isa, &d->portio_pageh,
                                 d->pageh_base, pageh_portio_list, d,
                                 "dma-pageh");
    }

    memory_region_init_io(&d->cont_io, OBJECT(isa), &cont_io_ops, d,
                          "dma-cont", 8 << d->dshift);
    memory_region_add_subregion(isa_address_space_io(isa),
                                d->base + (8 << d->dshift), &d->cont_io);

    for (i = 0; i < ARRAY_SIZE(d->regs); ++i) {
        d->regs[i].transfer_handler = i8257_phony_handler;
    }

    d->dma_bh = qemu_bh_new(i8257_dma_bh, d);
}

static const Property i8257_properties[] = {
    DEFINE_PROP_INT32("base", I8257State, base, 0x00),
    DEFINE_PROP_INT32("page-base", I8257State, page_base, 0x80),
    DEFINE_PROP_INT32("pageh-base", I8257State, pageh_base, 0x480),
    DEFINE_PROP_INT32("dshift", I8257State, dshift, 0),
};

static void i8257_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    IsaDmaClass *idc = ISADMA_CLASS(klass);

    dc->realize = i8257_realize;
    dc->desc = "PC ISA DMA controller";
    device_class_set_legacy_reset(dc, i8257_reset);
    dc->vmsd = &vmstate_i8257;
    device_class_set_props(dc, i8257_properties);

    idc->has_autoinitialization = i8257_dma_has_autoinitialization;
    idc->read_memory = i8257_dma_read_memory;
    idc->write_memory = i8257_dma_write_memory;
    idc->hold_DREQ = i8257_dma_hold_DREQ;
    idc->release_DREQ = i8257_dma_release_DREQ;
    idc->schedule = i8257_dma_schedule;
    idc->channel_available = i8257_dma_channel_available;
    idc->rebind_channel = i8257_dma_rebind_channel;
    idc->register_channel = i8257_dma_register_channel;
    /* Reason: needs to be wired up by isa_bus_dma() to work */
    dc->user_creatable = false;
}

static const TypeInfo i8257_info = {
    .name = TYPE_I8257,
    .parent = TYPE_ISA_DEVICE,
    .instance_size = sizeof(I8257State),
    .class_init = i8257_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { TYPE_ISADMA },
        { }
    }
};

static void piix_82c37_init(Object *obj)
{
    I8257(obj)->piix_82c37 = true;
}

static void piix_82c37_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Intel PIIX 82C37-compatible DMA controller";
    dc->hotpluggable = false;
}

static const TypeInfo piix_82c37_info = {
    .name = TYPE_PIIX_82C37,
    .parent = TYPE_I8257,
    .instance_init = piix_82c37_init,
    .class_init = piix_82c37_class_init,
};

static void i8257_register_types(void)
{
    type_register_static(&i8257_info);
    type_register_static(&piix_82c37_info);
}

type_init(i8257_register_types)

static void i8257_dma_init_pair(Object *parent, ISABus *bus,
                                bool high_page_enable, const char *type)
{
    ISADevice *isa1, *isa2;
    DeviceState *d;

    isa1 = isa_new(type);
    object_property_add_child(parent, "dma[*]", OBJECT(isa1));
    d = DEVICE(isa1);
    qdev_prop_set_int32(d, "base", 0x00);
    qdev_prop_set_int32(d, "page-base", 0x80);
    qdev_prop_set_int32(d, "pageh-base", high_page_enable ? 0x480 : -1);
    qdev_prop_set_int32(d, "dshift", 0);
    isa_realize_and_unref(isa1, bus, &error_fatal);

    isa2 = isa_new(type);
    object_property_add_child(parent, "dma[*]", OBJECT(isa2));
    d = DEVICE(isa2);
    qdev_prop_set_int32(d, "base", 0xc0);
    qdev_prop_set_int32(d, "page-base", 0x88);
    qdev_prop_set_int32(d, "pageh-base", high_page_enable ? 0x488 : -1);
    qdev_prop_set_int32(d, "dshift", 1);
    isa_realize_and_unref(isa2, bus, &error_fatal);

    if (I8257(isa1)->piix_82c37) {
        I8257(isa1)->cascade_master = I8257(isa2);
        I8257(isa2)->cascade_slave = I8257(isa1);
    }
    isa_bus_dma(bus, ISADMA(isa1), ISADMA(isa2));
}

void i8257_dma_init(Object *parent, ISABus *bus, bool high_page_enable)
{
    i8257_dma_init_pair(parent, bus, high_page_enable, TYPE_I8257);
}

void piix_82c37_dma_init(Object *parent, ISABus *bus)
{
    i8257_dma_init_pair(parent, bus, false, TYPE_PIIX_82C37);
}
