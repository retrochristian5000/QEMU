#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify GUS realization rejects missing ISA routes and owned DMA."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
src = Path(sys.argv[1]).read_text() if len(sys.argv) > 1 else (
    root / "hw/audio/gus.c").read_text()
slot = Path(sys.argv[2]).read_text() if len(sys.argv) > 2 else (
    root / "include/hw/isa/isa-slot.h").read_text()
start = src.find("static bool gus_validate_isa_resources(")
if start < 0:
    start = src.index("static void gus_realizefn")
body = src[start:src.index("static const Property gus_properties", start)]

stub = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { int unused; } Error;
typedef struct { unsigned slot_width; } ISADevice;
typedef struct IsaDma { unsigned occupied; } IsaDma;
typedef struct { unsigned num_irqs; unsigned absent; IsaDma *low,*high; } ISABus;
typedef struct {
    int port; unsigned freq; ISADevice dev;
    struct { unsigned gusirq, gusdma; void *himemaddr,*gusdatapos,*opaque; } emu;
    void *audio_be,*voice,*mixbuf;
    unsigned shift,samples,portio_list1,portio_list2;
    unsigned char himem[1024*1024+32+4096];
    IsaDma *isa_dma; void *pic;
} GUSState;
typedef GUSState DeviceState;
typedef struct {
    bool (*channel_available)(IsaDma *,int);
    void (*register_channel)(IsaDma *,int,void *,void *);
} IsaDmaClass;
static ISABus bus;
static IsaDma low,high;
static unsigned claimed,ports,opened;
static Error error;
#define ISA_XT_NUM_IRQS 8
#define ISA_DEVICE(d) (&(d)->dev)
#define GUS(d) (d)
#define HOST_BIG_ENDIAN 0
#define AUDIO_FORMAT_S16 1
#define GUS_callback NULL
#define GUS_read_DMA NULL
#define gus_portio_list1 NULL
#define gus_portio_list2 NULL
#define g_malloc0(n) calloc(1,n)
struct audsettings { unsigned freq,nchannels,fmt,big_endian; };
static void error_setg(Error **e,const char *f,...) { (void)f;*e=&error; }
static ISABus *isa_bus_from_device(ISADevice *d) { (void)d;return &bus; }
static IsaDma *isa_bus_get_dma(ISABus *b,int n) {
    return n>=0 && n<4 ? b->low : n>4 && n<=7 ? b->high : NULL;
}
static void *isa_bus_get_irq(ISABus *b,unsigned n) {
    return n<b->num_irqs && n!=b->absent ? b : NULL;
}
static bool available(IsaDma *d,int n) { return !(d->occupied & (1U<<n)); }
static void claim(IsaDma *d,int n,void *h,void *s) {
    (void)h;(void)s;claimed++;d->occupied |= 1U<<n;
}
static IsaDmaClass dma_class={available,claim};
#define ISADMA_GET_CLASS(d) (&dma_class)
static bool audio_be_check(void **a,Error **e) { (void)a;(void)e;return true; }
static void *audio_be_open_out(void *a,void *b,const char *c,void *d,void *e,void *f) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;opened++;return &bus;
}
static unsigned audio_be_get_buffer_size_out(void *a,void *b) {
    (void)a;(void)b;return 4;
}
static void isa_register_portio_list(ISADevice *d,void *a,unsigned b,void *c,void *e,const char *f) {
    (void)d;(void)a;(void)b;(void)c;(void)e;(void)f;ports++;
}
static void audio_be_set_active_out(void *a,void *b,int c) {(void)a;(void)b;(void)c;}
"""
tests = r"""
int main(void)
{
    static const struct {
        unsigned width,irq,dma,count,absent,occupied;
        bool high,ok;
    } cases[] = {
        {0,7,3,16,99,0,true,true},
        {0,10,5,16,99,0,true,true},
        {0,10,3,8,99,0,false,false},
        {0,7,3,16,7,0,true,false},
        {0,31,3,16,99,0,true,false},
        {0,7,4,16,99,0,true,false},
        {0,7,5,8,99,0,false,false},
        {0,7,3,16,99,1U<<3,true,false},
        {0,7,5,16,99,1U<<5,true,false},
        {8,7,3,16,99,0,true,true},
        {8,9,3,16,99,0,true,true},
        {8,10,3,16,99,0,true,false},
        {8,7,5,16,99,0,true,false},
        {8,7,0,16,99,0,true,false},
        {8,2,3,8,99,0,false,true},
        {8,9,3,8,99,0,false,false},
        {16,10,5,16,99,0,true,true},
        {16,2,3,16,99,0,true,false},
        {12,7,3,16,99,0,true,false},
    };
    for (unsigned n=0;n<sizeof(cases)/sizeof(cases[0]);n++) {
        GUSState *s=calloc(1,sizeof(*s));
        Error *err=NULL;
        const unsigned occupied=cases[n].occupied;
        low.occupied=high.occupied=occupied;
        bus=(ISABus){cases[n].count,cases[n].absent,&low,
                      cases[n].high?&high:NULL};
        s->dev.slot_width=cases[n].width;
        s->emu.gusirq=cases[n].irq;
        s->emu.gusdma=cases[n].dma;
        claimed=ports=opened=0;
        gus_realizefn(s,&err);
        if (cases[n].ok) {
            assert(!err && claimed==1 && ports==2 && opened==1 && s->pic);
        } else {
            if (!err || claimed || ports || opened) {
                fprintf(stderr,"case %u: invalid wiring was realized\n",n);
                return 1;
            }
            assert(low.occupied==occupied && high.occupied==occupied);
        }
        free(s->mixbuf);free(s);
    }
    puts("19 GUS ISA connector and DMA ownership cases passed");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "test.c"
    binary = Path(tmp) / "test"
    source.write_text(slot + stub + body + tests)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
