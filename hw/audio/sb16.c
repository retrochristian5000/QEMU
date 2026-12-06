/*
 * QEMU Soundblaster 16 emulation
 *
 * Copyright (c) 2003-2005 Vassili Karpov (malc)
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
#include "hw/audio/model.h"
#include "hw/audio/pcspk.h"
#include "qemu/audio.h"
#include "hw/core/irq.h"
#include "hw/isa/isa.h"
#include "hw/input/isa-gameport.h"
#include "hw/audio/mpu401-uart.h"
#include "sb16-legacy.h"
#include "ct1745-mixer.h"
#include "ct1741-dsp.h"
#include "ct1741-firmware.h"
#include "ct1747.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qemu/timer.h"
#include "qemu/error-report.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "qom/object.h"

#define DEBUG 0
/* #define DEBUG_SB16_MOST */

#define ldebug(fmt, ...) do { \
        if (DEBUG) { \
            error_report("sb16: " fmt, ##__VA_ARGS__); \
        } \
    } while (0)

static const char e3[] = "COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992.";

#define TYPE_SB16 TYPE_SB16_GENERIC
OBJECT_DECLARE_SIMPLE_TYPE(SB16State, SB16)

struct SB16State {
    ISADevice parent_obj;

    AudioBackend *audio_be;
    qemu_irq pic;
    uint32_t irq;
    uint32_t dma;
    uint32_t hdma;
    uint32_t port;
    uint32_t ver;
    bool gameport_enabled;
    bool legacy_board; /* Immutable board policy, set during realization. */
    bool software_resources; /* CT2230, not ISA PnP. */
    ISADevice *gameport;
    ISADevice *mpu;
    uint32_t mpu_iobase;
    char *midi_chardev;
    char *waveblaster_chardev;
    char *waveblaster_soundfont;
    char *dsp_firmware;
    char *dsp_cpu;
    CT1741Firmware *firmware;
    bool dsp_midi_irq; /* Shares guest status bit 0 with 8-bit PCM. */
    CT1741DAC direct_dac;
    CT1745ToneState tone;
    bool speaker_softclip;
    bool pcspk_in;
    DeviceState *pcspk_source;
    bool opl3_probe;
    CT1747 fm;
    PortioList fm_local_ports;
    PortioList fm_global_ports;
    bool capture_line_in;
    SWVoiceIn *capture_voice;
    CT1745Inputs capture_inputs;
    bool adc_dma;
    QEMUTimer *adc_timer;
    int64_t adc_last_ns;
    uint64_t adc_fraction;
    unsigned int adc_rate;
    unsigned int adc_credit; /* Individual samples, not frames or bytes. */
    unsigned int adc_channel;
    bool direct_active;
    IsaDma *isa_dma;
    IsaDma *isa_hdma;

    int in_index;
    int out_data_len;
    int fmt_stereo;
    int fmt_signed;
    int fmt_bits;
    AudioFormat fmt;
    int dma_auto;
    int block_size;
    int fifo;
    int freq;
    int time_const;
    int speaker;
    int needed_bytes;
    int cmd;
    int use_hdma;
    int highspeed;
    int can_write;

    int v2x6;

    uint8_t csp_param;
    uint8_t csp_value;
    uint8_t csp_mode;
    uint8_t csp_regs[256];
    uint8_t csp_index;
    uint8_t csp_reg83[4];
    /* Historical migration order: write cursor, then read cursor. */
    int csp_reg83_write;
    int csp_reg83_read;

    uint8_t in2_data[10];
    uint8_t out_data[50];
    uint8_t test_reg;
    uint8_t last_read_byte;
    int nzero;

    int left_till_irq;

    int dma_running;
    bool dma_paused; /* Named, currently unmigratable DSP profiles only. */
    bool dma_id_pending;
    uint8_t dma_id_byte;
    uint8_t dma_id_value;
    uint8_t dma_id_mask;
    int bytes_per_second;
    int align;
    int audio_free;
    SWVoiceOut *voice;

    QEMUTimer *aux_ts;
    /* mixer state */
    int mixer_nreg;
    uint8_t mixer_regs[256];
    PortioList portio_list;
};

#define SAMPLE_RATE_MIN 5000
#define SAMPLE_RATE_MAX 45000

static void SB_audio_callback (void *opaque, int free);

static int magic_of_irq (int irq)
{
    switch (irq) {
    case 5:
        return 2;
    case 7:
        return 4;
    case 9:
        return 1;
    case 10:
        return 8;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "bad irq %d\n", irq);
        return 2;
    }
}

static int irq_of_magic (int magic)
{
    switch (magic) {
    case 1:
        return 9;
    case 2:
        return 5;
    case 4:
        return 7;
    case 8:
        return 10;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "bad irq magic %d\n", magic);
        return -1;
    }
}

#if 0
static void log_dsp (SB16State *dsp)
{
    ldebug("%s:%s:%d:%s:dmasize=%d:freq=%d:const=%d:speaker=%d",
            dsp->fmt_stereo ? "Stereo" : "Mono",
            dsp->fmt_signed ? "Signed" : "Unsigned",
            dsp->fmt_bits,
            dsp->dma_auto ? "Auto" : "Single",
            dsp->block_size,
            dsp->freq,
            dsp->time_const,
            dsp->speaker);
}
#endif

static void speaker (SB16State *s, int on)
{
    s->speaker = on;
    /* DSP 4.xx speaker status is not an analog output mute. */
}

static void sb16_capture_open(SB16State *s);
static void sb16_capture_stop(SB16State *s);

/* Limit catch-up after masked DMA or a long virtual-time jump. */
#define SB16_ADC_CREDIT_MAX 4096
#define SB16_ADC_TICK_NS 1000000

static void sb16_adc_tick(void *opaque)
{
    SB16State *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t elapsed, samples;
    IsaDma *dma = s->use_hdma ? s->isa_hdma : s->isa_dma;
    int channel = s->use_hdma ? s->hdma : s->dma;

    if (!s->adc_dma || !s->dma_running) {
        return;
    }
    elapsed = MIN(MAX(now - s->adc_last_ns, 0), 100000000);
    s->adc_last_ns = now;
    samples = elapsed * s->adc_rate * (1 + s->fmt_stereo) + s->adc_fraction;
    s->adc_fraction = samples % NANOSECONDS_PER_SECOND;
    s->adc_credit = MIN(s->adc_credit + samples / NANOSECONDS_PER_SECOND,
                        SB16_ADC_CREDIT_MAX);
    timer_mod(s->adc_timer, now + SB16_ADC_TICK_NS);
    if (s->adc_credit) {
        ISADMA_GET_CLASS(dma)->hold_DREQ(dma, channel);
    }
}

static void control (SB16State *s, int hold)
{
    int dma = s->use_hdma ? s->hdma : s->dma;
    IsaDma *isa_dma = s->use_hdma ? s->isa_hdma : s->isa_dma;
    IsaDmaClass *k = ISADMA_GET_CLASS(isa_dma);
    s->dma_running = hold;

    ldebug("hold %d high %d dma %d", hold, s->use_hdma, dma);

    if (s->adc_dma) {
        s->adc_credit = 0;
        s->adc_fraction = 0;
        if (hold) {
            sb16_capture_open(s);
            s->adc_last_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
            timer_mod(s->adc_timer, s->adc_last_ns + SB16_ADC_TICK_NS);
        } else {
            timer_del(s->adc_timer);
            k->release_DREQ(isa_dma, dma);
            sb16_capture_stop(s);
        }
        return;
    }

    if (hold) {
        if (s->legacy_board) {
            if (!s->voice) {
                s->dma_running = 0;
                qemu_log_mask(LOG_GUEST_ERROR,
                              "sb16: unable to open PCM output voice\n");
                return;
            }
            /* DREQ can invoke the controller synchronously. */
            audio_be_set_active_out(s->audio_be, s->voice, true);
            k->hold_DREQ(isa_dma, dma);
            return;
        }
        k->hold_DREQ(isa_dma, dma);
        audio_be_set_active_out(s->audio_be, s->voice, 1);
    }
    else {
        k->release_DREQ(isa_dma, dma);
        audio_be_set_active_out(s->audio_be, s->voice, 0);
    }
}

static uint8_t sb16_irq_status(SB16State *s)
{
    return s->mixer_regs[0x82] | (s->dsp_midi_irq ? 1 : 0);
}

static void sb16_firmware_midi_irq(void *opaque)
{
    SB16State *s = opaque;

    s->dsp_midi_irq = true;
    qemu_irq_raise(s->pic);
}

static void sb16_mpu_irq(void *opaque, int n, int level)
{
    SB16State *s = opaque;

    if (level) {
        s->mixer_regs[0x82] |= 4;
    } else {
        s->mixer_regs[0x82] &= ~4;
    }
    qemu_set_irq(s->pic, !!(sb16_irq_status(s) & 7));
}

static void aux_timer (void *opaque)
{
    SB16State *s = opaque;
    s->can_write = 1;
    if (s->legacy_board) {
        s->mixer_regs[0x82] |= 1;
    }
    qemu_irq_raise (s->pic);
}

#define DMA8_AUTO 1
#define DMA8_HIGH 2

static void continue_dma8 (SB16State *s)
{
    if (s->freq > 0) {
        struct audsettings as;

        s->audio_free = 0;

        as.freq = s->freq;
        as.nchannels = s->legacy_board ? 2 : 1 << s->fmt_stereo;
        as.fmt = s->legacy_board ? AUDIO_FORMAT_S16 : s->fmt;
        as.big_endian = false;

        s->voice = audio_be_open_out(
            s->audio_be,
            s->voice,
            "sb16",
            s,
            SB_audio_callback,
            &as
            );
    }

    control (s, 1);
}

static inline int restrict_sampling_rate(int freq)
{
    if (freq < SAMPLE_RATE_MIN) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "sampling range too low: %d, increasing to %u\n",
                      freq, SAMPLE_RATE_MIN);
        return SAMPLE_RATE_MIN;
    } else if (freq > SAMPLE_RATE_MAX) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "sampling range too high: %d, decreasing to %u\n",
                      freq, SAMPLE_RATE_MAX);
        return SAMPLE_RATE_MAX;
    } else {
        return freq;
    }
}

/* DMA identification owns only the low channel, never the audio voice. */
static void ct1741_cancel_dma_id(SB16State *s)
{
    if (s->dma_id_pending) {
        s->dma_id_pending = false;
        ISADMA_GET_CLASS(s->isa_dma)->release_DREQ(s->isa_dma, s->dma);
    }
}

static void ct1741_request_dma_id(SB16State *s, uint8_t value)
{
    if (s->dma_running || s->dma_paused || s->dma_id_pending) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ct1741: DMA identification requires an idle DSP\n");
        return;
    }
    s->dma_id_byte = value;
    s->dma_id_pending = true;
    ISADMA_GET_CLASS(s->isa_dma)->hold_DREQ(s->isa_dma, s->dma);
}

static void ct1741_compat_dma_id(SB16State *s, uint8_t challenge)
{
    /* Same undocumented identification sequence as the provider firmware.
     * This path is used only when the named board has no MCU ROM loaded. */
    s->dma_id_value += challenge ^ s->dma_id_mask;
    s->dma_id_mask = (s->dma_id_mask >> 2) | (s->dma_id_mask << 6);
    ct1741_request_dma_id(s, s->dma_id_value);
}

/* Host capture is explicitly enabled and opened only on a guest ADC read. */
static void sb16_capture_callback(void *opaque, int avail)
{
    SB16State *s = opaque;
    int16_t samples[512 * 2];
    size_t bytes = MIN((size_t)MAX(avail, 0), sizeof(samples));
    size_t frames;

    bytes -= bytes % (2 * sizeof(int16_t));
    if (!bytes || !s->capture_voice) {
        return;
    }
    frames = audio_be_read(s->audio_be, s->capture_voice, samples, bytes) /
             (2 * sizeof(int16_t));
    if (frames) {
        s->capture_inputs.line[0] = samples[2 * (frames - 1)];
        s->capture_inputs.line[1] = samples[2 * (frames - 1) + 1];
    }
}

static void sb16_capture_stop(SB16State *s)
{
    if (s->capture_voice) {
        audio_be_set_active_in(s->audio_be, s->capture_voice, false);
        audio_be_close_in(s->audio_be, s->capture_voice);
        s->capture_voice = NULL;
    }
    s->capture_inputs = (CT1745Inputs) { 0 };
}

static void sb16_capture_open(SB16State *s)
{
    const struct audsettings as = {
        .freq = 44100,
        .nchannels = 2,
        .fmt = AUDIO_FORMAT_S16,
        .big_endian = HOST_BIG_ENDIAN,
    };

    if (s->capture_line_in && !s->capture_voice) {
        s->capture_voice = audio_be_open_in(s->audio_be, NULL, "sb16-line-in",
                                           s, sb16_capture_callback, &as);
        if (s->capture_voice) {
            audio_be_set_active_in(s->audio_be, s->capture_voice, true);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "sb16: unable to open line input\n");
        }
    }
}

/* Both direct ADC and DMA recording sample the same physical input bus. */
static void sb16_capture_sample(SB16State *s, int16_t out[2])
{
    CT1745Inputs inputs = s->capture_inputs;

    if (s->mpu) {
        mpu401_uart_waveblaster_return(DEVICE(s->mpu), inputs.midi);
    }
    ct1745_capture(s->mixer_regs, &inputs, out);
}

static uint8_t sb16_direct_adc(SB16State *s)
{
    int16_t out[2];

    sb16_capture_open(s);
    sb16_capture_sample(s, out);
    /* Direct ADC is unsigned 8-bit mono from the left input mixer. */
    return ((int32_t)out[0] + 32768) / 256;
}

static void ct1741_stop_direct(SB16State *s)
{
    if (s->direct_active) {
        s->direct_active = false;
        audio_be_set_active_out(s->audio_be, s->voice, false);
        ct1741_dac_reset(&s->direct_dac, 0, 0x80);
    }
}

static void ct1741_direct_write(SB16State *s, uint8_t sample)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    struct audsettings as = {
        .freq = CT1741_DAC_RATE,
        .nchannels = 2,
        .fmt = AUDIO_FORMAT_S16,
        .big_endian = false,
    };

    if (s->dma_running || s->dma_paused || s->dma_id_pending) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "sb16: direct DAC requires idle DMA\n");
        return;
    }
    if (!s->direct_active) {
        s->voice = audio_be_open_out(s->audio_be, s->voice, "sb16",
                                     s, SB_audio_callback, &as);
        if (!s->voice) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "sb16: unable to open direct DAC voice\n");
            return;
        }
        s->tone = (CT1745ToneState) { 0 };
        ct1741_dac_reset(&s->direct_dac, now, sample);
        s->direct_active = true;
        audio_be_set_active_out(s->audio_be, s->voice, true);
    } else {
        ct1741_dac_write(&s->direct_dac, now, sample);
    }
}

static void ct1741_stop_previous_dma(SB16State *s)
{
    ct1741_stop_direct(s);
    ct1741_cancel_dma_id(s);
    if (s->dma_running) {
        control(s, 0);
    }
    s->dma_paused = false;
    s->adc_dma = false;
    if (s->legacy_board) {
        s->tone = (CT1745ToneState) { 0 };
    }
}

static void sb16_start_adc(SB16State *s, bool wide, bool stereo,
                           bool is_signed, bool auto_init, unsigned int bytes)
{
    if (!bytes) {
        return;
    }
    ct1741_stop_previous_dma(s);
    s->adc_dma = true;
    s->adc_channel = 0;
    s->use_hdma = wide;
    s->fmt_bits = wide ? 16 : 8;
    s->fmt_stereo = stereo;
    s->fmt_signed = is_signed;
    s->dma_auto = auto_init;
    s->block_size = bytes;
    s->left_till_irq = bytes;
    s->align = wide ? 1 : 0;
    s->audio_free = 0;
    if (s->time_const >= 0) {
        int divisor = 256 - s->time_const;

        s->freq = (1000000 + divisor / 2) / divisor;
        s->time_const = -1;
    }
    s->adc_rate = restrict_sampling_rate(s->freq > 0 ? s->freq : 11025);
    control(s, 1);
}

static void dma_cmd8 (SB16State *s, int mask, int dma_len)
{
    if (s->legacy_board) {
        if (dma_len == -1 && s->block_size <= 0) {
            qemu_log_mask(LOG_GUEST_ERROR, "sb16: DMA start without a valid "
                          "block size\n");
            return;
        }
    }
    ct1741_stop_previous_dma(s);
    s->fmt = AUDIO_FORMAT_U8;
    s->use_hdma = 0;
    s->fmt_bits = 8;
    s->fmt_signed = 0;
    s->fmt_stereo = (s->mixer_regs[0x0e] & 2) != 0;
    if (-1 == s->time_const) {
        if (s->freq <= 0)
            s->freq = 11025;
    }
    else {
        int tmp = (256 - s->time_const);
        s->freq = (1000000 + (tmp / 2)) / tmp;
    }
    s->freq = restrict_sampling_rate(s->freq);

    if (dma_len != -1) {
        s->block_size = s->legacy_board ? dma_len : dma_len << s->fmt_stereo;
    }
    else {
        /* This is apparently the only way to make both Act1/PL
           and SecondReality/FC work

           Act1 sets block size via command 0x48 and it's an odd number
           SR does the same with even number
           Both use stereo, and Creatives own documentation states that
           0x48 sets block size in bytes less one.. go figure */
        if (!s->legacy_board) {
            s->block_size &= ~s->fmt_stereo;
        }
    }

    s->freq >>= s->fmt_stereo;
    if (s->legacy_board && s->freq <= 0) {
        s->freq = 11025;
    }
    s->left_till_irq = s->block_size;
    s->bytes_per_second = (s->freq << s->fmt_stereo);
    /* s->highspeed = (mask & DMA8_HIGH) != 0; */
    s->dma_auto = (mask & DMA8_AUTO) != 0;
    s->align = (1 << s->fmt_stereo) - 1;

    if (s->block_size & s->align) {
        qemu_log_mask(LOG_GUEST_ERROR, "warning: misaligned block size %d,"
                      " alignment %d\n", s->block_size, s->align + 1);
    }

    ldebug("freq %d, stereo %d, sign %d, bits %d, "
            "dma %d, auto %d, fifo %d, high %d",
            s->freq, s->fmt_stereo, s->fmt_signed, s->fmt_bits,
            s->block_size, s->dma_auto, s->fifo, s->highspeed);

    continue_dma8 (s);
    if (!s->legacy_board) {
        speaker (s, 1);
    }
}

static void dma_cmd (SB16State *s, uint8_t cmd, uint8_t d0, int dma_len)
{
    ct1741_stop_previous_dma(s);
    s->use_hdma = cmd < 0xc0;
    s->fifo = (cmd >> 1) & 1;
    s->dma_auto = (cmd >> 2) & 1;
    s->fmt_signed = (d0 >> 4) & 1;
    s->fmt_stereo = (d0 >> 5) & 1;

    switch (cmd >> 4) {
    case 11:
        s->fmt_bits = 16;
        break;

    case 12:
        s->fmt_bits = 8;
        break;
    }

    if (-1 != s->time_const) {
#if 1
        int tmp = 256 - s->time_const;
        s->freq = (1000000 + (tmp / 2)) / tmp;
#else
        /* s->freq = 1000000 / ((255 - s->time_const) << s->fmt_stereo); */
        s->freq = 1000000 / ((255 - s->time_const));
#endif
        s->time_const = -1;
    }

    if (s->legacy_board) {
        s->freq = restrict_sampling_rate(s->freq > 0 ? s->freq : 11025);
        s->block_size = ct1741_pcm_block_bytes(dma_len, s->use_hdma);
    } else {
        s->block_size = (dma_len + 1) << (s->fmt_bits == 16);
    }
    if (!s->legacy_board && !s->dma_auto) {
        /* It is clear that for DOOM and auto-init this value
           shouldn't take stereo into account, while Miles Sound Systems
           setsound.exe with single transfer mode wouldn't work without it
           wonders of SB16 yet again */
        s->block_size <<= s->fmt_stereo;
    }

    ldebug("freq %d, stereo %d, sign %d, bits %d, "
            "dma %d, auto %d, fifo %d, high %d",
            s->freq, s->fmt_stereo, s->fmt_signed, s->fmt_bits,
            s->block_size, s->dma_auto, s->fifo, s->highspeed);

    if (16 == s->fmt_bits) {
        if (s->fmt_signed) {
            s->fmt = AUDIO_FORMAT_S16;
        }
        else {
            s->fmt = AUDIO_FORMAT_U16;
        }
    }
    else {
        if (s->fmt_signed) {
            s->fmt = AUDIO_FORMAT_S8;
        }
        else {
            s->fmt = AUDIO_FORMAT_U8;
        }
    }

    s->left_till_irq = s->block_size;

    s->bytes_per_second = (s->freq << s->fmt_stereo) << (s->fmt_bits == 16);
    s->highspeed = 0;
    s->align = (1 << (s->fmt_stereo + (s->fmt_bits == 16))) - 1;
    if (s->block_size & s->align) {
        qemu_log_mask(LOG_GUEST_ERROR, "warning: misaligned block size %d,"
                      " alignment %d\n", s->block_size, s->align + 1);
    }

    if (s->freq) {
        struct audsettings as;

        s->audio_free = 0;

        as.freq = s->freq;
        as.nchannels = s->legacy_board ? 2 : 1 << s->fmt_stereo;
        as.fmt = s->legacy_board ? AUDIO_FORMAT_S16 : s->fmt;
        as.big_endian = false;

        s->voice = audio_be_open_out(
            s->audio_be,
            s->voice,
            "sb16",
            s,
            SB_audio_callback,
            &as
            );
    }

    control (s, 1);
    if (!s->legacy_board) {
        speaker (s, 1);
    }
}

static inline void dsp_out_data (SB16State *s, uint8_t val)
{
    ldebug("outdata 0x%x", val);
    if ((size_t) s->out_data_len < sizeof (s->out_data)) {
        s->out_data[s->out_data_len++] = val;
    }
}

static inline uint8_t dsp_get_data (SB16State *s)
{
    if (s->in_index) {
        return s->in2_data[--s->in_index];
    }
    else {
        warn_report("sb16: buffer underflow");
        return 0;
    }
}

/* Include the actual QOM type and configured I/O base in DSP diagnostics. */
#define sb16_log_unimp(s, fmt, ...) \
    qemu_log_mask(LOG_UNIMP, "%s (iobase=0x%x): DSP " fmt, \
                  object_get_typename(OBJECT(s)), (s)->port, ##__VA_ARGS__)

static void ct1741_dma_command(SB16State *s, uint8_t cmd)
{
    bool wide = cmd == 0xd5 || cmd == 0xd6 || cmd == 0xd9;

    if (!!s->use_hdma != wide) {
        return;
    }
    switch (cmd) {
    case 0xd0:
    case 0xd5:
        if (s->dma_running) {
            control(s, 0);
            s->dma_paused = true;
        }
        break;
    case 0xd4:
    case 0xd6:
        if (s->dma_paused) {
            s->dma_paused = false;
            control(s, 1);
        }
        break;
    case 0xd9:
    case 0xda:
        if (s->dma_running || s->dma_paused) {
            s->dma_auto = 0;
        }
        break;
    }
}

static void ct1741_dac_pause(SB16State *s, unsigned int periods)
{
    /* Creative Hardware Programming Guide, command 80h (p. 6-20).
     * Count sampling periods, not PCM bytes. Model the idle-DAC timer. */
    int rate = s->freq > 0 ? s->freq : 11025;
    int64_t ticks;

    if (s->time_const >= 0 && s->time_const <= 255) {
        rate = restrict_sampling_rate(1000000 / (256 - s->time_const));
    }
    ticks = ((int64_t)periods * NANOSECONDS_PER_SECOND + rate - 1) / rate;
    timer_mod(s->aux_ts, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + ticks);
}

/* Apply completed MCU actions to the board hardware. No host command
 * stream is replayed through the compatibility DSP parser. Validate the
 * private ABI before invoking the shared PCM/DMA engine. */
static int64_t sb16_firmware_midi_read(void *opaque, bool consume)
{
    SB16State *s = opaque;

    return s->mpu ? mpu401_uart_dsp_read(DEVICE(s->mpu), consume) : -1;
}

static void sb16_firmware_action(void *opaque, uint8_t action,
                                 const uint8_t args[4])
{
    SB16State *s = opaque;
    unsigned int length = args[2] | (args[3] << 8);
    uint8_t cmd = args[0];

    switch (action) {
    case CT1741_ACTION_RATE:
        s->time_const = -1;
        s->freq = restrict_sampling_rate((args[0] << 8) | args[1]);
        return;
    case CT1741_ACTION_TIME_CONST:
        s->freq = -1;
        s->time_const = args[0];
        return;
    case CT1741_ACTION_BLOCK:
        s->block_size = (args[0] | (args[1] << 8)) + 1;
        return;
    case CT1741_ACTION_START:
        if (((cmd & 0xf0) == 0xb0 || (cmd & 0xf0) == 0xc0) &&
            !(cmd & 9) && !(args[1] & 0xcf)) {
            dma_cmd(s, cmd, args[1], length);
            return;
        }
        break;
    case CT1741_ACTION_LEGACY_START:
        switch (cmd) {
        case 0x14:
            dma_cmd8(s, 0, (args[1] | (args[2] << 8)) + 1);
            return;
        case 0x1c:
            dma_cmd8(s, DMA8_AUTO, -1);
            return;
        case 0x90:
        case 0x91:
            dma_cmd8(s, (cmd == 0x90 ? DMA8_AUTO : 0) | DMA8_HIGH, -1);
            return;
        }
        break;
    case CT1741_ACTION_DMA_CONTROL:
        switch (cmd) {
        case 0xd0: case 0xd4: case 0xd5: case 0xd6: case 0xd9: case 0xda:
            ct1741_dma_command(s, cmd);
            return;
        }
        break;
    case CT1741_ACTION_SPEAKER:
        if (cmd <= 1) {
            speaker(s, cmd);
            return;
        }
        break;
    case CT1741_ACTION_DIRECT_DAC:
        ct1741_direct_write(s, cmd);
        return;
    case CT1741_ACTION_DAC_PAUSE:
        ct1741_dac_pause(s, (args[0] | (args[1] << 8)) + 1);
        return;
    case CT1741_ACTION_MIDI_TIMESTAMP:
    case CT1741_ACTION_MIDI_TIMESTAMP_IRQ:
    case CT1741_ACTION_MIDI_UART:
    case CT1741_ACTION_MIDI_UART_IRQ:
        s->dsp_midi_irq = false;
        qemu_set_irq(s->pic, !!(sb16_irq_status(s) & 7));
        if (s->mpu) {
            mpu401_uart_dsp_uart_enter(DEVICE(s->mpu),
                                      action == CT1741_ACTION_MIDI_TIMESTAMP ||
                                      action == CT1741_ACTION_MIDI_TIMESTAMP_IRQ);
            return;
        }
        break;
    case CT1741_ACTION_MIDI_POLL:
    case CT1741_ACTION_MIDI_INPUT_IRQ:
        s->dsp_midi_irq = false;
        qemu_set_irq(s->pic, !!(sb16_irq_status(s) & 7));
        if (s->mpu) {
            mpu401_uart_dsp_poll_set(DEVICE(s->mpu),
                                   action == CT1741_ACTION_MIDI_POLL || cmd);
            return;
        }
        break;
    case CT1741_ACTION_MIDI_OUT:
        if (s->mpu && mpu401_uart_dsp_write(DEVICE(s->mpu), cmd)) {
            return;
        }
        break;
    case CT1741_ACTION_DMA_ID:
        ct1741_request_dma_id(s, cmd);
        return;
    case CT1741_ACTION_IRQ:
        if (cmd <= 1) {
            s->mixer_regs[0x82] |= 1U << cmd;
            qemu_irq_raise(s->pic);
            return;
        }
        break;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ct1741: invalid PCM hardware action %u\n",
                  action);
}

static void command (SB16State *s, uint8_t cmd)
{
    ldebug("command 0x%x", cmd);

    if (s->legacy_board) {
        int count = ct1741_unimplemented_arg_count(cmd);

        if (count >= 0) {
            s->needed_bytes = count;
            sb16_log_unimp(s, "command 0x%02x not implemented "
                          "(expected parameter bytes=%d)\n", cmd, count);
            goto exit;
        }
        switch (cmd) {
        case 0xd0:
        case 0xd4:
        case 0xd5:
        case 0xd6:
        case 0xd9:
        case 0xda:
            ct1741_dma_command(s, cmd);
            goto exit;
        case 0xd8:
            dsp_out_data(s, s->speaker ? 0xff : 0);
            goto exit;
        }
    }

    if (cmd > 0xaf && cmd < 0xd0) {
        if ((cmd & 8) && !s->legacy_board) {
            sb16_log_unimp(s, "command 0x%02x: ADC not implemented\n", cmd);
        }

        switch (cmd >> 4) {
        case 11:
        case 12:
            break;
        default:
            qemu_log_mask(LOG_GUEST_ERROR, "0x%x wrong bits\n", cmd);
        }
        s->needed_bytes = 3;
    }
    else {
        s->needed_bytes = 0;

        switch (cmd) {
        case 0x03:
            /* Legacy board without the optional CT1748 CSP must not report it. */
            dsp_out_data(s, s->legacy_board ? 0xff : 0x10);
            goto warn;

        case 0x04:
            s->needed_bytes = 1;
            goto warn;

        case 0x05:
            s->needed_bytes = 2;
            goto warn;

        case 0x08:
            /* __asm__ ("int3"); */
            goto warn;

        case 0x0e:              /* CSP register write: index, value */
            s->needed_bytes = 2;
            break;

        case 0x09:
            dsp_out_data(s, s->legacy_board ? 0xff : 0xf8);
            goto warn;

        case 0x0f:              /* CSP register read: index */
            s->needed_bytes = 1;
            break;

        case 0x10:
            s->needed_bytes = 1;
            if (s->legacy_board) {
                break;
            }
            goto warn;

        case 0x14:
            s->needed_bytes = 2;
            if (!s->legacy_board) {
                s->block_size = 0;
            }
            break;

        case 0x1c:              /* Auto-Initialize DMA DAC, 8-bit */
            dma_cmd8 (s, DMA8_AUTO, -1);
            break;

        case 0x24:              /* Single-cycle legacy ADC */
            if (s->legacy_board) {
                s->needed_bytes = 2;
                break;
            }
            goto warn;

        case 0x2c:              /* Auto-init legacy ADC */
            if (s->legacy_board && s->block_size > 0) {
                sb16_start_adc(s, false, false, false, true, s->block_size);
                break;
            }
            goto warn;

        case 0x20:              /* Direct ADC */
            if (s->legacy_board) {
                dsp_out_data(s, sb16_direct_adc(s));
                break;
            }
            dsp_out_data (s, 0xff);
            goto warn;

        case 0x35:
            sb16_log_unimp(s, "command 0x%02x: MIDI not implemented\n", cmd);
            break;

        case 0x40:
            s->freq = -1;
            s->time_const = -1;
            s->needed_bytes = 1;
            break;

        case 0x41:
            s->freq = -1;
            s->time_const = -1;
            s->needed_bytes = 2;
            break;

        case 0x42:
            s->freq = -1;
            s->time_const = -1;
            s->needed_bytes = 2;
            if (s->legacy_board) {
                break;
            }
            goto warn;

        case 0x45:
            dsp_out_data (s, 0xaa);
            goto warn;

        case 0x47:                /* Continue Auto-Initialize DMA 16bit */
            break;

        case 0x48:
            s->needed_bytes = 2;
            break;

        case 0x74:
            s->needed_bytes = 2; /* DMA DAC, 4-bit ADPCM */
            sb16_log_unimp(s, "command 0x%02x: DMA DAC, 4-bit ADPCM "
                          "not implemented\n", cmd);
            break;

        case 0x75:              /* DMA DAC, 4-bit ADPCM Reference */
            s->needed_bytes = 2;
            sb16_log_unimp(s, "command 0x%02x: DMA DAC, 4-bit ADPCM "
                          "with reference not implemented\n", cmd);
            break;

        case 0x76:              /* DMA DAC, 2.6-bit ADPCM */
            s->needed_bytes = 2;
            sb16_log_unimp(s, "command 0x%02x: DMA DAC, 2.6-bit ADPCM "
                          "not implemented\n", cmd);
            break;

        case 0x77:              /* DMA DAC, 2.6-bit ADPCM Reference */
            s->needed_bytes = 2;
            sb16_log_unimp(s, "command 0x%02x: DMA DAC, 2.6-bit ADPCM "
                          "with reference not implemented\n", cmd);
            break;

        case 0x7d:
            sb16_log_unimp(s, "command 0x%02x: auto-initialize DMA DAC, "
                          "4-bit ADPCM with reference not implemented\n", cmd);
            break;

        case 0x7f:
            sb16_log_unimp(s, "command 0x%02x: auto-initialize DMA DAC, "
                          "2.6-bit ADPCM with reference not implemented\n", cmd);
            break;

        case 0x80:
            s->needed_bytes = 2;
            break;

        case 0x90:
        case 0x91:
            dma_cmd8 (s, ((cmd & 1) == 0) | DMA8_HIGH, -1);
            break;

        case 0xd0:              /* halt DMA operation. 8bit */
            control (s, 0);
            break;

        case 0xd1:              /* speaker on */
            speaker (s, 1);
            break;

        case 0xd3:              /* speaker off */
            speaker (s, 0);
            break;

        case 0xd4:              /* continue DMA operation. 8bit */
            /* KQ6 (or maybe Sierras audblst.drv in general) resets
               the frequency between halt/continue */
            continue_dma8 (s);
            break;

        case 0xd5:              /* halt DMA operation. 16bit */
            control (s, 0);
            break;

        case 0xd6:              /* continue DMA operation. 16bit */
            control (s, 1);
            break;

        case 0xd9:              /* exit auto-init DMA after this block. 16bit */
            s->dma_auto = 0;
            break;

        case 0xda:              /* exit auto-init DMA after this block. 8bit */
            s->dma_auto = 0;
            break;

        case 0xe0:              /* DSP identification */
            s->needed_bytes = 1;
            break;

        case 0xe1:
            dsp_out_data (s, s->ver & 0xff);
            dsp_out_data (s, s->ver >> 8);
            break;

        case 0xe2:
            s->needed_bytes = 1;
            if (s->legacy_board) {
                break;
            }
            goto warn;

        case 0xe3:
            {
                int i;
                for (i = sizeof (e3) - 1; i >= 0; --i)
                    dsp_out_data (s, e3[i]);
            }
            break;

        case 0xe4:              /* write test reg */
            s->needed_bytes = 1;
            break;

        case 0xe7:
            sb16_log_unimp(s, "command 0x%02x: possible ESS probe\n", cmd);
            break;

        case 0xe8:              /* read test reg */
            dsp_out_data (s, s->test_reg);
            break;

        case 0xf2:
        case 0xf3:
            dsp_out_data (s, 0xaa);
            s->mixer_regs[0x82] |= (cmd == 0xf2) ? 1 : 2;
            qemu_irq_raise (s->pic);
            break;

        case 0xf9:
            s->needed_bytes = 1;
            goto warn;

        case 0xfa:
            dsp_out_data (s, 0);
            goto warn;

        case 0xfc:              /* FIXME */
            dsp_out_data (s, 0);
            goto warn;

        default:
            sb16_log_unimp(s, "unrecognized command 0x%02x\n", cmd);
            break;
        }
    }

    if (!s->needed_bytes) {
        ldebug("!needed_bytes");
    }

 exit:
    if (!s->needed_bytes) {
        s->cmd = -1;
    }
    else {
        s->cmd = cmd;
    }
    return;

 warn:
    sb16_log_unimp(s, "command 0x%02x: emulation incomplete "
                  "(expected parameter bytes=%d)\n", cmd, s->needed_bytes);
    goto exit;

}

static uint16_t dsp_get_lohi (SB16State *s)
{
    uint8_t hi = dsp_get_data (s);
    uint8_t lo = dsp_get_data (s);
    return (hi << 8) | lo;
}

static uint16_t dsp_get_hilo (SB16State *s)
{
    uint8_t lo = dsp_get_data (s);
    uint8_t hi = dsp_get_data (s);
    return (hi << 8) | lo;
}

static void complete (SB16State *s)
{
    int d0, d1, d2;
    ldebug("complete command 0x%x, in_index %d, needed_bytes %d",
            s->cmd, s->in_index, s->needed_bytes);

    if (s->legacy_board && ct1741_unimplemented_arg_count(s->cmd) >= 0) {
        return; /* The caller discards the completed parameter frame. */
    }

    if (s->cmd > 0xaf && s->cmd < 0xd0) {
        d2 = dsp_get_data (s);
        d1 = dsp_get_data (s);
        d0 = dsp_get_data (s);

        if (s->legacy_board && ((s->cmd & 1) || (d0 & ~0x30))) {
            sb16_log_unimp(s, "invalid PCM command or mode 0x%02x/0x%02x\n",
                          s->cmd, d0);
        } else if (s->legacy_board && (s->cmd & 8)) {
            bool wide = s->cmd < 0xc0;

            sb16_start_adc(s, wide, d0 & 0x20, d0 & 0x10, s->cmd & 4,
                           ct1741_pcm_block_bytes(d1 + (d2 << 8), wide));
        } else if (s->cmd & 8) {
            warn_report("sb16: ADC params cmd = 0x%x d0 = %d, d1 = %d, d2 = %d",
                   s->cmd, d0, d1, d2);
        }
        else {
            ldebug("cmd = 0x%x d0 = %d, d1 = %d, d2 = %d",
                    s->cmd, d0, d1, d2);
            dma_cmd (s, s->cmd, d0, d1 + (d2 << 8));
        }
    }
    else {
        switch (s->cmd) {
        case 0x04:
            d0 = dsp_get_data(s);
            if (s->legacy_board) {
                break;
            }
            s->csp_mode = d0;
            s->csp_reg83_write = 0;
            s->csp_reg83_read = 0;
            ldebug("CSP command 0x04: mode=0x%x", s->csp_mode);
            break;

        case 0x05:
            d0 = dsp_get_data(s);
            d1 = dsp_get_data(s);
            if (s->legacy_board) {
                break;
            }
            s->csp_param = d0;
            s->csp_value = d1;
            ldebug("CSP command 0x05: param=0x%x value=0x%x",
                    s->csp_param,
                    s->csp_value);
            break;

        case 0x0e:
            /* Register storage only; CSP microcode execution is not emulated. */
            d0 = dsp_get_data (s);
            d1 = dsp_get_data (s);
            if (s->legacy_board) {
                break;
            }
            ldebug("write CSP register %d <- 0x%x", d1, d0);
            if (d1 == 0x83) {
                unsigned pos = (unsigned)s->csp_reg83_write & 3;

                ldebug("0x83[%u] <- 0x%x", pos, d0);
                s->csp_reg83[pos] = d0;
                s->csp_reg83_write = (pos + 1) & 3;
            }
            else {
                s->csp_regs[d1] = d0;
            }
            break;

        case 0x0f:
            d0 = dsp_get_data (s);
            if (s->legacy_board) {
                /* Consume the probe but expose no writable CSP state. */
                dsp_out_data(s, 0xff);
                break;
            }
            ldebug("read CSP register 0x%x -> 0x%x, mode=0x%x",
                    d0, s->csp_regs[d0], s->csp_mode);
            if (d0 == 0x83) {
                unsigned pos = (unsigned)s->csp_reg83_read & 3;

                ldebug("0x83[%u] -> 0x%x", pos, s->csp_reg83[pos]);
                dsp_out_data(s, s->csp_reg83[pos]);
                s->csp_reg83_read = (pos + 1) & 3;
            }
            else {
                dsp_out_data (s, s->csp_regs[d0]);
            }
            break;

        case 0x10:
            d0 = dsp_get_data (s);
            if (s->legacy_board) {
                ct1741_direct_write(s, d0);
            } else {
                warn_report("sb16: cmd 0x10 d0=0x%x", d0);
            }
            break;

        case 0x14:
            dma_cmd8 (s, 0, dsp_get_lohi (s) + 1);
            break;

        case 0x24:
            if (s->legacy_board) {
                sb16_start_adc(s, false, false, false, false,
                               dsp_get_lohi(s) + 1);
            }
            break;

        case 0x40:
            s->time_const = dsp_get_data (s);
            ldebug("set time const %d", s->time_const);
            break;

        case 0x41:
        case 0x42:
            /*
             * 0x41 is documented as setting the output sample rate,
             * and 0x42 the input sample rate, but in fact SB16 hardware
             * seems to have only a single sample rate under the hood,
             * and FT2 sets output freq with this (go figure).  Compare:
             * http://homepages.cae.wisc.edu/~brodskye/sb16doc/sb16doc.html#SamplingRate
             */
            s->freq = restrict_sampling_rate(dsp_get_hilo(s));
            if (s->legacy_board) {
                /* The explicit rate supersedes the legacy time constant,
                 * as in CT1741_ACTION_RATE on the MCU-backed path.
                 * Do not let a later DMA start or DAC pause reuse it. */
                s->time_const = -1;
            }
            ldebug("set freq %d", s->freq);
            break;

        case 0x48:
            s->block_size = dsp_get_lohi (s) + 1;
            ldebug("set dma block len %d", s->block_size);
            break;

        case 0x74:
        case 0x75:
        case 0x76:
        case 0x77:
            /* ADPCM stuff, ignore */
            break;

        case 0x80:
            if (s->legacy_board) {
                ct1741_dac_pause(s, dsp_get_lohi(s) + 1);
                break;
            }
            {
                int freq, samples, bytes;
                int64_t ticks;

                freq = s->freq > 0 ? s->freq : 11025;
                samples = dsp_get_lohi (s) + 1;
                bytes = samples << s->fmt_stereo << (s->fmt_bits == 16);
                ticks = muldiv64(bytes, NANOSECONDS_PER_SECOND, freq);
                if (ticks < NANOSECONDS_PER_SECOND / 1024) {
                    qemu_irq_raise (s->pic);
                }
                else {
                    if (s->aux_ts) {
                        timer_mod (
                            s->aux_ts,
                            qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + ticks
                            );
                    }
                }
                ldebug("mix silence %d %d %" PRId64, samples, bytes, ticks);
            }
            break;

        case 0xe0:
            d0 = dsp_get_data (s);
            s->out_data_len = 0;
            ldebug("E0 data = 0x%x", d0);
            dsp_out_data (s, ~d0);
            break;

        case 0xe2:
            if (s->legacy_board) {
                ct1741_compat_dma_id(s, dsp_get_data(s));
            }
#if DEBUG
            else {
                d0 = dsp_get_data(s);
                warn_report("sb16: E2 = 0x%x", d0);
            }
#endif
            break;

        case 0xe4:
            s->test_reg = dsp_get_data (s);
            break;

        case 0xf9:
            d0 = dsp_get_data (s);
            ldebug("command 0xf9 with 0x%x", d0);
            switch (d0) {
            case 0x0e:
                dsp_out_data (s, 0xff);
                break;

            case 0x0f:
                dsp_out_data (s, 0x07);
                break;

            case 0x37:
                dsp_out_data (s, 0x38);
                break;

            default:
                dsp_out_data (s, 0x00);
                break;
            }
            break;

        default:
            sb16_log_unimp(s, "unrecognized command 0x%02x at completion\n",
                          s->cmd);
            return;
        }
    }

    ldebug("");
    s->cmd = -1;
}

static void legacy_reset (SB16State *s)
{
    struct audsettings as;

    s->freq = 11025;
    s->fmt_signed = 0;
    s->fmt_bits = 8;
    s->fmt_stereo = 0;

    as.freq = s->freq;
    as.nchannels = s->legacy_board ? 2 : 1;
    as.fmt = s->legacy_board ? AUDIO_FORMAT_S16 : AUDIO_FORMAT_U8;
    as.big_endian = false;

    s->voice = audio_be_open_out(
        s->audio_be,
        s->voice,
        "sb16",
        s,
        SB_audio_callback,
        &as
        );

    /* Not sure about that... */
    /* audio_be_set_active_out (s->voice, 1); */
}

static void reset (SB16State *s)
{
    if (s->legacy_board) {
        sb16_capture_stop(s);
        ct1741_stop_direct(s);
        ct1741_cancel_dma_id(s);
        s->tone = (CT1745ToneState) { 0 };
        s->dma_id_value = 0xaa;
        s->dma_id_mask = 0x96;
        if (s->mpu) {
            mpu401_uart_dsp_reset(DEVICE(s->mpu));
        }
        /* DSP reset is not a reset of the separate MPU UART. */
        s->dsp_midi_irq = false;
        s->mixer_regs[0x82] &= 4;
        qemu_set_irq(s->pic, !!(s->mixer_regs[0x82] & 4));
        timer_del(s->aux_ts);
        s->can_write = 1;
    } else {
        qemu_irq_lower (s->pic);
        if (s->dma_auto) {
            qemu_irq_raise (s->pic);
            qemu_irq_lower (s->pic);
        }
        s->mixer_regs[0x82] = 0;
    }
    s->dma_auto = 0;
    s->in_index = 0;
    s->out_data_len = 0;
    s->left_till_irq = 0;
    s->needed_bytes = 0;
    s->block_size = -1;
    s->nzero = 0;
    s->highspeed = 0;
    s->v2x6 = 0;
    s->cmd = -1;

    dsp_out_data (s, 0xaa);
    speaker (s, 0);
    control (s, 0);
    s->adc_dma = false;
    legacy_reset (s);
    if (s->legacy_board) {
        s->dma_paused = false;
        s->use_hdma = 0;
        s->time_const = -1;
        s->fmt = AUDIO_FORMAT_U8;
        s->fifo = 0;
        s->align = 0;
        s->audio_free = 0;
        s->bytes_per_second = 11025;
    }
}

static bool sb16_firmware_busy(SB16State *s)
{
    return ct1741_fw_busy(s->firmware) ||
           (s->mpu && mpu401_uart_dsp_busy(DEVICE(s->mpu)));
}

static void dsp_write(void *opaque, uint32_t nport, uint32_t val)
{
    SB16State *s = opaque;
    int iport;

    iport = nport - s->port;

    if (s->firmware) {
        if (iport == 0x06) {
            if (ct1741_fw_uart_active(s->firmware)) {
                if (ct1741_fw_uart_exit(s->firmware, val & 1)) {
                    s->dsp_midi_irq = false;
                    qemu_set_irq(s->pic, !!(sb16_irq_status(s) & 7));
                    if (s->mpu) {
                        mpu401_uart_dsp_uart_exit(DEVICE(s->mpu));
                    }
                }
            } else {
                if (val & 1) {
                    reset(s);
                    s->out_data_len = 0; /* MCU owns the reset response. */
                }
                ct1741_fw_reset(s->firmware, val & 1);
            }
        } else if (iport == 0x0c && !sb16_firmware_busy(s)) {
            ct1741_fw_write(s->firmware, val);
        }
        return;
    }

    ldebug("write 0x%x <- 0x%x", nport, val);
    switch (iport) {
    case 0x06:
        switch (val) {
        case 0x00:
            if (s->v2x6 == 1) {
                reset (s);
            }
            s->v2x6 = 0;
            break;

        case 0x01:
        case 0x03:              /* FreeBSD kludge */
            s->v2x6 = 1;
            break;

        case 0xc6:
            s->v2x6 = 0;        /* Prince of Persia, csp.sys, diagnose.exe */
            break;

        case 0xb8:              /* Panic */
            reset (s);
            break;

        case 0x39:
            dsp_out_data (s, 0x38);
            reset (s);
            s->v2x6 = 0x39;
            break;

        default:
            s->v2x6 = val;
            break;
        }
        break;

    case 0x0c:                  /* write data or command | write status */
/*         if (s->highspeed) */
/*             break; */

        if (s->needed_bytes == 0) {
            command (s, val);
#if 0
            if (0 == s->needed_bytes) {
                log_dsp (s);
            }
#endif
        }
        else {
            if (s->in_index == sizeof (s->in2_data)) {
                warn_report("sb16: in data overrun");
            }
            else {
                s->in2_data[s->in_index++] = val;
                if (s->in_index == s->needed_bytes) {
                    s->needed_bytes = 0;
                    complete (s);
                    if (s->legacy_board) {
                        /* Discard even unsupported completed frames. */
                        s->in_index = 0;
                        s->cmd = -1;
                    }
#if 0
                    log_dsp (s);
#endif
                }
            }
        }
        break;

    default:
        ldebug("(nport=0x%x, val=0x%x)", nport, val);
        break;
    }
}

static uint32_t dsp_read(void *opaque, uint32_t nport)
{
    SB16State *s = opaque;
    int iport, retval, ack = 0;

    iport = nport - s->port;

    if (s->firmware) {
        switch (iport) {
        case 0x0a:
            return ct1741_fw_read(s->firmware);
        case 0x0c:
            return sb16_firmware_busy(s) ? 0x80 : 0;
        case 0x0e:
        case 0x0f:
            /* Both IRQ acknowledgements still belong to board hardware. */
            break;
        default:
            return 0xff;
        }
    }

    switch (iport) {
    case 0x06:                  /* reset */
        retval = 0xff;
        break;

    case 0x0a:                  /* read data */
        if (s->out_data_len) {
            retval = s->out_data[--s->out_data_len];
            s->last_read_byte = retval;
        }
        else {
            if (s->cmd != -1) {
                warn_report("sb16: empty output buffer for command 0x%x",
                       s->cmd);
            }
            retval = s->last_read_byte;
            /* goto error; */
        }
        break;

    case 0x0c:                  /* 0 can write */
        retval = s->can_write ? 0 : 0x80;
        break;

    case 0x0d:                  /* timer interrupt clear */
        /* warn_report("sb16: timer interrupt clear"); */
        retval = 0;
        break;

    case 0x0e:                  /* data available status | irq 8 ack */
        retval = s->firmware ? (ct1741_fw_ready(s->firmware) ? 0x80 : 0) :
                 ((!s->out_data_len || s->highspeed) ? 0 : 0x80);
        if (sb16_irq_status(s) & 1) {
            ack = 1;
            s->dsp_midi_irq = false;
            s->mixer_regs[0x82] &= ~1;
            if (!s->legacy_board || !(sb16_irq_status(s) & 7)) {
                qemu_irq_lower(s->pic);
            }
        }
        break;

    case 0x0f:                  /* irq 16 ack */
        retval = 0xff;
        if (s->mixer_regs[0x82] & 2) {
            ack = 1;
            s->mixer_regs[0x82] &= ~2;
            if (!s->legacy_board || !(sb16_irq_status(s) & 7)) {
                qemu_irq_lower(s->pic);
            }
        }
        break;

    default:
        goto error;
    }

    if (!ack) {
        ldebug("read 0x%x -> 0x%x", nport, retval);
    }

    return retval;

 error:
    warn_report("sb16: dsp_read 0x%x error", nport);
    return 0xff;
}

static void reset_mixer (SB16State *s)
{
    int i;

    if (s->legacy_board) {
        ct1745_reset(s->mixer_regs);
        s->tone = (CT1745ToneState) { 0 };
        return;
    }

    memset (s->mixer_regs, 0xff, 0x7f);
    memset (s->mixer_regs + 0x83, 0xff, sizeof (s->mixer_regs) - 0x83);

    s->mixer_regs[0x02] = 4;    /* master volume 3bits */
    s->mixer_regs[0x06] = 4;    /* MIDI volume 3bits */
    s->mixer_regs[0x08] = 0;    /* CD volume 3bits */
    s->mixer_regs[0x0a] = 0;    /* voice volume 2bits */

    /* d5=input filt, d3=lowpass filt, d1,d2=input source */
    s->mixer_regs[0x0c] = 0;

    /* d5=output filt, d1=stereo switch */
    s->mixer_regs[0x0e] = 0;

    /* voice volume L d5,d7, R d1,d3 */
    s->mixer_regs[0x04] = (4 << 5) | (4 << 1);
    /* master ... */
    s->mixer_regs[0x22] = (4 << 5) | (4 << 1);
    /* MIDI ... */
    s->mixer_regs[0x26] = (4 << 5) | (4 << 1);

    for (i = 0x30; i < 0x48; i++) {
        s->mixer_regs[i] = 0x20;
    }
}

static void mixer_write_indexb(void *opaque, uint32_t nport, uint32_t val)
{
    SB16State *s = opaque;
    (void) nport;
    s->mixer_nreg = val;
}

static int SB_read_DMA(void *opaque, int nchan, int dma_pos, int dma_len);

/* A boot-time ACPI/PnP IRQ inventory is not a live resource allocator. */
static bool sb16_reconfigure_irq(SB16State *s, uint8_t value)
{
    ISABus *bus = isa_bus_from_device(ISA_DEVICE(s));
    int irq = irq_of_magic(value & 0x0f);
    BusChild *kid;

    if (irq < 0 || !isa_bus_get_irq(bus, irq)) {
        return false;
    }
    if (irq == s->irq) {
        return true;
    }
    QTAILQ_FOREACH(kid, &BUS(bus)->children, sibling) {
        DeviceState *child = DEVICE(kid->child);

        if (child != DEVICE(s) && child->realized &&
            object_property_find(OBJECT(child), "irq") &&
            object_property_get_uint(OBJECT(child), "irq", NULL) == irq) {
            return false;
        }
    }
    s->pic = isa_bus_get_irq(bus, irq);
    s->irq = irq;
    s->mixer_regs[0x80] = magic_of_irq(irq);
    return true;
}

static bool sb16_reconfigure_dma(SB16State *s, uint8_t value)
{
    IsaDmaClass *low = ISADMA_GET_CLASS(s->isa_dma);
    IsaDmaClass *high = ISADMA_GET_CLASS(s->isa_hdma);
    unsigned int lo = value & 0x0b, hi = value & 0xe0;
    unsigned int dma, hdma;

    /* Require exactly one channel in each group. Low-only 16-bit
     * transfers are not implemented by the current PCM engine. */
    if (!lo || (lo & (lo - 1)) || !hi || (hi & (hi - 1))) {
        return false;
    }
    dma = ctz32(lo);
    hdma = ctz32(hi);
    if ((dma != s->dma &&
         (!low->rebind_channel || !low->channel_available ||
          !low->channel_available(s->isa_dma, dma))) ||
        (hdma != s->hdma &&
         (!high->rebind_channel || !high->channel_available ||
          !high->channel_available(s->isa_hdma, hdma)))) {
        return false;
    }
    if (dma != s->dma &&
        !low->rebind_channel(s->isa_dma, s->dma, dma, SB_read_DMA, s)) {
        return false;
    }
    if (hdma != s->hdma &&
        !high->rebind_channel(s->isa_hdma, s->hdma, hdma, SB_read_DMA, s)) {
        if (dma != s->dma) {
            bool restored = low->rebind_channel(s->isa_dma, dma, s->dma,
                                                SB_read_DMA, s);

            /* No callbacks or clock advance occur between these moves. */
            g_assert(restored);
        }
        return false;
    }
    s->dma = dma;
    s->hdma = hdma;
    s->mixer_regs[0x81] = lo | hi;
    return true;
}

static void mixer_write_datab(void *opaque, uint32_t nport, uint32_t val)
{
    SB16State *s = opaque;

    (void) nport;
    ldebug("mixer_write [0x%x] <- 0x%x", s->mixer_nreg, val);

    /*
     * The fixed-jumper board model uses fixed jumper-selected wiring. Do not
     * acknowledge resource changes that cannot be applied to the ISA bus.
     */
    if (s->legacy_board && (s->mixer_nreg == 0x80 || s->mixer_nreg == 0x81)) {
        uint8_t mask = s->mixer_nreg == 0x80 ? 0x0f : 0xeb;

        if (s->software_resources) {
            if ((val & mask) == s->mixer_regs[s->mixer_nreg]) {
                return;
            }
            if (s->dma_running || s->dma_paused || s->dma_id_pending ||
                s->direct_active || timer_pending(s->aux_ts) ||
                (sb16_irq_status(s) & 7) ||
                !(s->mixer_nreg == 0x80 ?
                  sb16_reconfigure_irq(s, val) :
                  sb16_reconfigure_dma(s, val))) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "sb16: rejected CT2230 resource change\n");
            }
            return;
        }
        if ((val & mask) != s->mixer_regs[s->mixer_nreg]) {
            qemu_log_mask(LOG_UNIMP, "sb16: fixed-jumper profile does not support changing "
                          "IRQ/DMA after realization\n");
        }
        return;
    }

    if (s->legacy_board && s->mixer_nreg != 0x82) {
        if (s->mixer_nreg == 0) {
            s->tone = (CT1745ToneState) { 0 };
        }
        if (!ct1745_write(s->mixer_regs, s->mixer_nreg, val)) {
            qemu_log_mask(LOG_UNIMP,
                          "sb16: unimplemented mixer register 0x%02x\n",
                          s->mixer_nreg);
        }
        return;
    }

    switch (s->mixer_nreg) {
    case 0x00:
        reset_mixer (s);
        break;

    case 0x80:
    case 0x81:
        /*
         * Generic SB16 resources are wired at realization. Do not report
         * guest selections that have not been applied to the ISA bus.
         */
        if (val != s->mixer_regs[s->mixer_nreg]) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "sb16: generic ISA resources are fixed at realization\n");
        }
        return;

    case 0x82:
        qemu_log_mask(LOG_GUEST_ERROR, "attempt to write into IRQ status"
                      " register (val=0x%x)\n", val);
        return;

    default:
        if (s->mixer_nreg >= 0x80) {
            ldebug("attempt to write mixer[0x%x] <- 0x%x", s->mixer_nreg, val);
        }
        break;
    }

    s->mixer_regs[s->mixer_nreg] = val;
}

static uint32_t mixer_read(void *opaque, uint32_t nport)
{
    SB16State *s = opaque;

    (void) nport;
#ifndef DEBUG_SB16_MOST
    if (s->mixer_nreg != 0x82) {
        ldebug("mixer_read[0x%x] -> 0x%x",
                s->mixer_nreg, s->mixer_regs[s->mixer_nreg]);
    }
#else
    ldebug("mixer_read[0x%x] -> 0x%x",
            s->mixer_nreg, s->mixer_regs[s->mixer_nreg]);
#endif
    return s->mixer_nreg == 0x82 ? sb16_irq_status(s) :
                                  s->mixer_regs[s->mixer_nreg];
}

/* A speculative render must not advance the filter past accepted frames. */
static size_t sb16_mix_write(SB16State *s, const uint8_t *src,
                             size_t frames, unsigned int rate, bool wide,
                             bool is_signed, bool stereo, uint8_t *rendered)
{
    CT1745ToneState next = s->tone;
    size_t bytes, accepted;

    bytes = ct1745_pcm_render(s->mixer_regs, &next, rate, src, frames,
                              wide, is_signed, stereo, s->speaker_softclip,
                              rendered);
    accepted = MIN(audio_be_write(s->audio_be, s->voice, rendered, bytes),
                   bytes) / 4;
    if (accepted == frames) {
        s->tone = next;
    } else if (accepted) {
        ct1745_pcm_render(s->mixer_regs, &s->tone, rate, src, accepted,
                          wide, is_signed, stereo, s->speaker_softclip,
                          rendered);
    }
    return accepted;
}

static int write_audio (SB16State *s, int nchan, int dma_pos,
                        int dma_len, int len)
{
    IsaDma *isa_dma = nchan == s->dma ? s->isa_dma : s->isa_hdma;
    IsaDmaClass *k = ISADMA_GET_CLASS(isa_dma);
    int temp, net;
    QEMU_UNINITIALIZED uint8_t tmpbuf[4096];
    QEMU_UNINITIALIZED uint8_t rendered[4096];

    temp = len;
    net = 0;

    while (temp) {
        int left = dma_len - dma_pos;
        int copied;
        size_t to_copy;

        to_copy = MIN (temp, left);
        if (to_copy > sizeof (tmpbuf)) {
            to_copy = sizeof (tmpbuf);
        }

        if (s->legacy_board) {
            size_t frame = s->align + 1;
            size_t frames, accepted;

            /* Keep the DMA position in guest bytes; the mixer consumes
             * stereo S16 frames, independently of the guest PCM format. */
            to_copy = MIN(to_copy / frame, sizeof(rendered) / 4) * frame;
            if (!to_copy) {
                break;
            }
            copied = k->read_memory(isa_dma, nchan, tmpbuf, dma_pos, to_copy);
            if (copied <= 0) {
                break;
            }
            frames = copied / frame;
            accepted = sb16_mix_write(s, tmpbuf, frames, s->freq,
                                       s->fmt_bits == 16, s->fmt_signed,
                                       s->fmt_stereo, rendered);
            copied = accepted * frame;
        } else {
            copied = k->read_memory(isa_dma, nchan, tmpbuf, dma_pos, to_copy);
            copied = audio_be_write(s->audio_be, s->voice, tmpbuf, copied);
        }

        temp -= copied;
        dma_pos = (dma_pos + copied) % dma_len;
        net += copied;

        if (!copied) {
            break;
        }
    }

    return net;
}

static int sb16_adc_dma_write(SB16State *s, int nchan, int pos, int len)
{
    IsaDma *dma = s->use_hdma ? s->isa_hdma : s->isa_dma;
    IsaDmaClass *k = ISADMA_GET_CLASS(dma);
    unsigned int width = s->use_hdma ? 2 : 1;
    uint8_t buf[1024];
    int16_t input[2];
    unsigned int count, accepted;
    int done;

    count = MIN(s->adc_credit, sizeof(buf) / width);
    count = MIN(count, (len - pos) / width);
    count = MIN(count, s->left_till_irq / width);
    if (!count) {
        return pos;
    }
    sb16_capture_sample(s, input);
    for (unsigned int i = 0; i < count; i++) {
        unsigned int ch = s->fmt_stereo ? (s->adc_channel + i) & 1 : 0;

        ct1741_adc_encode(input[ch], width == 2, s->fmt_signed,
                          buf + i * width);
    }
    done = k->write_memory(dma, nchan, buf, pos, count * width);
    if (done <= 0) {
        return pos;
    }
    accepted = MIN((unsigned int)done / width, count);
    pos += accepted * width;
    s->adc_credit -= accepted;
    if (s->fmt_stereo) {
        s->adc_channel = (s->adc_channel + accepted) & 1;
    }
    s->left_till_irq -= accepted * width;
    if (!s->left_till_irq) {
        s->left_till_irq = s->block_size;
        s->mixer_regs[0x82] |= s->use_hdma ? 2 : 1;
        qemu_irq_raise(s->pic);
        if (!s->dma_auto) {
            control(s, 0);
            s->adc_dma = false;
            return pos;
        }
    }
    if (!s->adc_credit) {
        k->release_DREQ(dma, nchan);
    }
    return pos;
}

static int SB_read_DMA (void *opaque, int nchan, int dma_pos, int dma_len)
{
    SB16State *s = opaque;
    int till, copy, written, free;

    if (s->legacy_board && s->dma_id_pending && nchan == s->dma) {
        if (dma_pos >= 0 && dma_pos < dma_len) {
            IsaDmaClass *k = ISADMA_GET_CLASS(s->isa_dma);
            int done = k->write_memory(s->isa_dma, nchan, &s->dma_id_byte,
                                       dma_pos, 1);

            if (done == 1) {
                ct1741_cancel_dma_id(s);
                return dma_pos + 1;
            }
        }
        return dma_pos;
    }

    /* A stale request from a previous PCM transfer must not operate on
     * the newly selected channel or generate another completion IRQ. */
    if (!s->dma_running || nchan != (s->use_hdma ? s->hdma : s->dma) ||
        dma_len <= 0 || dma_pos < 0 || dma_pos >= dma_len) {
        return dma_pos;
    }
    if (s->block_size <= 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "invalid block size=%d nchan=%d"
                      " dma_pos=%d dma_len=%d\n", s->block_size, nchan,
                      dma_pos, dma_len);
        return dma_pos;
    }

    if (s->left_till_irq < 0) {
        s->left_till_irq = s->block_size;
    }

    if (s->adc_dma) {
        return sb16_adc_dma_write(s, nchan, dma_pos, dma_len);
    }

    if (s->voice) {
        free = s->audio_free & ~s->align;
        if ((free <= 0) || !dma_len) {
            return dma_pos;
        }
    }
    else {
        free = dma_len;
    }

    copy = free;
    till = s->left_till_irq;

#ifdef DEBUG_SB16_MOST
    warn_report("sb16: pos:%06d %d till:%d len:%d",
           dma_pos, free, till, dma_len);
#endif

    if (till <= copy) {
        if (s->dma_auto == 0 || s->firmware) {
            copy = till;
        }
    }

    if (s->legacy_board) {
        /*
         * Do not wrap the controller's byte position here. It must observe
         * terminal count and decide whether to reload an auto-init channel.
         */
        copy = MIN(copy, dma_len - dma_pos);
    }

    written = write_audio (s, nchan, dma_pos, dma_len, copy);
    if (s->legacy_board) {
        s->audio_free = MAX(0, s->audio_free - written);
    }
    dma_pos += written;
    if (!s->legacy_board) {
        dma_pos %= dma_len;
    }
    s->left_till_irq -= written;

    if (s->left_till_irq <= 0) {
        s->mixer_regs[0x82] |= (nchan & 4) ? 2 : 1;
        qemu_irq_raise (s->pic);
        if (s->dma_auto == 0) {
            control (s, 0);
            if (!s->legacy_board) {
                speaker (s, 0);
            }
        }
    }

#ifdef DEBUG_SB16_MOST
    ldebug("pos %5d free %5d size %5d till % 5d copy %5d written %5d size %5d",
            dma_pos, free, dma_len, s->left_till_irq, copy, written,
            s->block_size);
#endif

    while (s->left_till_irq <= 0) {
        s->left_till_irq = s->block_size + s->left_till_irq;
    }

    return dma_pos;
}

static void SB_audio_callback (void *opaque, int free)
{
    SB16State *s = opaque;

    if (s->adc_dma) {
        return;
    }
    if (s->direct_active) {
        uint8_t rendered[4096];
        size_t credit = MAX(free, 0) / 4;

        ct1741_dac_advance(&s->direct_dac,
                          qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        while (credit && s->direct_dac.count) {
            const uint8_t *samples;
            size_t frames = ct1741_dac_peek(&s->direct_dac, &samples);
            size_t written;

            frames = MIN(MIN(frames, credit), sizeof(rendered) / 4);
            written = sb16_mix_write(s, samples, frames, CT1741_DAC_RATE,
                                      false, false, false, rendered);
            ct1741_dac_consume(&s->direct_dac, written);
            credit -= written;
            if (written < frames) {
                break;
            }
        }
        return;
    }
    if (s->legacy_board) {
        /* Backend credit is in stereo S16 bytes, not ISA DMA bytes. */
        s->audio_free = MAX(0, free) / 4 * (s->align + 1);
        if (s->dma_running && s->audio_free > 0) {
            IsaDma *dma = s->use_hdma ? s->isa_hdma : s->isa_dma;

            ISADMA_GET_CLASS(dma)->schedule(dma);
        }
    } else {
        s->audio_free = free;
    }
}

static int sb16_post_load (void *opaque, int version_id)
{
    SB16State *s = opaque;


    if (s->in_index < 0 || s->in_index > (int)sizeof(s->in2_data)) {
        return -1;
    }
    if (s->out_data_len < 0 || s->out_data_len > (int)sizeof(s->out_data)) {
        return -1;
    }
    if (s->voice) {
        audio_be_close_out(s->audio_be, s->voice);
        s->voice = NULL;
    }

    if (s->dma_running) {
        if (s->freq) {
            struct audsettings as;

            s->audio_free = 0;

            as.freq = s->freq;
            as.nchannels = 1 << s->fmt_stereo;
            as.fmt = s->fmt;
            as.big_endian = false;

            s->voice = audio_be_open_out(
                s->audio_be,
                s->voice,
                "sb16",
                s,
                SB_audio_callback,
                &as
                );
        }

        control (s, 1);
        speaker (s, s->speaker);
    }
    return 0;
}

static const VMStateDescription vmstate_sb16 = {
    .name = "sb16",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = sb16_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UNUSED(  4 /* irq */
                       + 4 /* dma */
                       + 4 /* hdma */
                       + 4 /* port */
                       + 4 /* ver */),
        VMSTATE_INT32 (in_index, SB16State),
        VMSTATE_INT32 (out_data_len, SB16State),
        VMSTATE_INT32 (fmt_stereo, SB16State),
        VMSTATE_INT32 (fmt_signed, SB16State),
        VMSTATE_INT32 (fmt_bits, SB16State),
        VMSTATE_UINT32 (fmt, SB16State),
        VMSTATE_INT32 (dma_auto, SB16State),
        VMSTATE_INT32 (block_size, SB16State),
        VMSTATE_INT32 (fifo, SB16State),
        VMSTATE_INT32 (freq, SB16State),
        VMSTATE_INT32 (time_const, SB16State),
        VMSTATE_INT32 (speaker, SB16State),
        VMSTATE_INT32 (needed_bytes, SB16State),
        VMSTATE_INT32 (cmd, SB16State),
        VMSTATE_INT32 (use_hdma, SB16State),
        VMSTATE_INT32 (highspeed, SB16State),
        VMSTATE_INT32 (can_write, SB16State),
        VMSTATE_INT32 (v2x6, SB16State),

        VMSTATE_UINT8 (csp_param, SB16State),
        VMSTATE_UINT8 (csp_value, SB16State),
        VMSTATE_UINT8 (csp_mode, SB16State),
        VMSTATE_UINT8 (csp_param, SB16State),
        VMSTATE_BUFFER (csp_regs, SB16State),
        VMSTATE_UINT8 (csp_index, SB16State),
        VMSTATE_BUFFER (csp_reg83, SB16State),
        VMSTATE_INT32 (csp_reg83_write, SB16State),
        VMSTATE_INT32 (csp_reg83_read, SB16State),

        VMSTATE_BUFFER (in2_data, SB16State),
        VMSTATE_BUFFER (out_data, SB16State),
        VMSTATE_UINT8 (test_reg, SB16State),
        VMSTATE_UINT8 (last_read_byte, SB16State),

        VMSTATE_INT32 (nzero, SB16State),
        VMSTATE_INT32 (left_till_irq, SB16State),
        VMSTATE_INT32 (dma_running, SB16State),
        VMSTATE_INT32 (bytes_per_second, SB16State),
        VMSTATE_INT32 (align, SB16State),

        VMSTATE_INT32 (mixer_nreg, SB16State),
        VMSTATE_BUFFER (mixer_regs, SB16State),

        VMSTATE_END_OF_LIST ()
    }
};

static uint32_t sb16_fm_read(void *opaque, uint32_t port)
{
    SB16State *s = opaque;

    return ct1747_read(&s->fm, port & 3,
                       qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

static void sb16_fm_write(void *opaque, uint32_t port, uint32_t value)
{
    SB16State *s = opaque;

    ct1747_write(&s->fm, port & 3, value,
                 qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

static const MemoryRegionPortio sb16_fm_local[] = {
    { 0, 4, 1, .read = sb16_fm_read, .write = sb16_fm_write },
    { 8, 2, 1, .read = sb16_fm_read, .write = sb16_fm_write },
    PORTIO_END_OF_LIST(),
};

static const MemoryRegionPortio sb16_fm_global[] = {
    { 0, 4, 1, .read = sb16_fm_read, .write = sb16_fm_write },
    PORTIO_END_OF_LIST(),
};

static const MemoryRegionPortio sb16_ioport_list[] = {
    {  4, 1, 1, .write = mixer_write_indexb },
    {  5, 1, 1, .read = mixer_read, .write = mixer_write_datab },
    {  6, 1, 1, .read = dsp_read, .write = dsp_write },
    { 10, 1, 1, .read = dsp_read },
    { 12, 1, 1, .write = dsp_write },
    { 12, 4, 1, .read = dsp_read },
    PORTIO_END_OF_LIST (),
};


static void sb16_initfn (Object *obj)
{
    SB16State *s = SB16 (obj);

    s->cmd = -1;
}

static bool sb16_realize_gameport(SB16State *s, ISABus *bus, Error **errp)
{
    ISADevice *gameport;

    if (!s->gameport_enabled) {
        return true;
    }

    /* Check the card's own future I/O mappings before realizing its child. */
    if (s->port <= ISA_GAMEPORT_IOBASE) {
        uint32_t offset = ISA_GAMEPORT_IOBASE - s->port;

        for (const MemoryRegionPortio *pio = sb16_ioport_list;
             pio->size; pio++) {
            if (offset >= pio->offset &&
                offset - pio->offset < pio->len + pio->size - 1) {
                error_setg(errp, "sb16: DSP/mixer I/O overlaps integrated "
                           "gameport at 0x201");
                return false;
            }
        }
    }

    gameport = isa_new(TYPE_CREATIVE_GAMEPORT);
    object_property_add_child(OBJECT(s), "gameport-device", OBJECT(gameport));
    if (!qdev_realize(DEVICE(gameport), BUS(bus), errp)) {
        object_unparent(OBJECT(gameport));
        object_unref(OBJECT(gameport));
        return false;
    }
    s->gameport = gameport;
    object_unref(OBJECT(gameport));
    return true;
}

static void sb16_remove_gameport(SB16State *s)
{
    if (s->gameport) {
        object_unparent(OBJECT(s->gameport));
        s->gameport = NULL;
    }
}

static bool sb16_realize_mpu(SB16State *s, ISABus *bus, Error **errp)
{
    DeviceState *mpu = DEVICE(isa_new(TYPE_MPU401_UART));

    object_property_add_child(OBJECT(s), "mpu401", OBJECT(mpu));
    qdev_prop_set_uint32(mpu, "iobase", s->mpu_iobase);
    qdev_prop_set_uint32(mpu, "irq", MPU401_UART_SHARED_IRQ);
    qdev_connect_gpio_out_named(mpu, "irq", 0,
                                qdev_get_gpio_in_named(DEVICE(s), "midi", 0));
    if ((s->midi_chardev &&
         !object_property_set_str(OBJECT(mpu), "chardev",
                                  s->midi_chardev, errp)) ||
        (s->waveblaster_chardev &&
         !object_property_set_str(OBJECT(mpu), "waveblaster-chardev",
                                  s->waveblaster_chardev, errp)) ||
        !qdev_realize(mpu, BUS(bus), errp)) {
        object_unparent(OBJECT(mpu));
        object_unref(OBJECT(mpu));
        return false;
    }
    if (s->waveblaster_soundfont &&
        !mpu401_uart_attach_waveblaster(mpu, s->audio_be,
                                      s->waveblaster_soundfont,
                                      s->mixer_regs, errp)) {
        object_unparent(OBJECT(mpu));
        object_unref(OBJECT(mpu));
        return false;
    }
    s->mpu = ISA_DEVICE(mpu);
    object_unref(OBJECT(mpu));
    return true;
}

static void sb16_remove_mpu(SB16State *s)
{
    if (s->mpu) {
        object_unparent(OBJECT(s->mpu));
        s->mpu = NULL;
    }
}

static void sb16_firmware_reset(DeviceState *dev)
{
    SB16State *s = SB16(dev);

    /* A machine reset resets the whole card, not just the optional MCU.
     * Release both registered DMA requests before resetting DSP state.
     * Do not synthesize the generic DSP-reset completion IRQ on system reset. */
    s->dma_auto = 0;
    s->dma_running = 0;
    ct1741_cancel_dma_id(s);
    ISADMA_GET_CLASS(s->isa_dma)->release_DREQ(s->isa_dma, s->dma);
    ISADMA_GET_CLASS(s->isa_hdma)->release_DREQ(s->isa_hdma, s->hdma);
    timer_del(s->aux_ts);
    s->mixer_regs[0x82] = 0;
    qemu_irq_lower(s->pic);
    if (s->legacy_board) {
        reset_mixer(s);
        s->mixer_nreg = 0;
    }
    ct1747_reset(&s->fm);
    reset(s);
    s->can_write = 1;
    s->audio_free = 0;
    s->use_hdma = 0;
    s->time_const = -1;
    s->fmt = AUDIO_FORMAT_U8;
    s->fifo = 0;
    s->align = 0;
    s->bytes_per_second = 11025;
    if (s->firmware) {
        s->out_data_len = 0;
        ct1741_fw_reset(s->firmware, true);
        ct1741_fw_reset(s->firmware, false);
    }
}

static void sb16_pcspk_render(void *opaque, const uint8_t *src,
                              size_t frames, int16_t *dst)
{
    SB16State *s = opaque;

    ct1745_pcspk_render(s->mixer_regs, src, frames, s->speaker_softclip, dst);
}

static PCSpkRouteClass *sb16_pcspk_class(DeviceState *dev)
{
    return (PCSpkRouteClass *)object_class_dynamic_cast(
        object_get_class(OBJECT(dev)), TYPE_PCSPK_ROUTE);
}

static bool sb16_attach_pcspk(SB16State *s, ISABus *bus, Error **errp)
{
    BusChild *kid;

    QTAILQ_FOREACH(kid, &BUS(bus)->children, sibling) {
        DeviceState *dev = DEVICE(kid->child);
        PCSpkRouteClass *rc = sb16_pcspk_class(dev);

        if (dev->realized && rc) {
            if (!rc->attach(dev, s->audio_be, sb16_pcspk_render, s, errp)) {
                return false;
            }
            s->pcspk_source = dev;
            object_ref(OBJECT(dev));
            return true;
        }
    }
    error_setg(errp, "sb16: pcspk-in requires a realized motherboard speaker");
    return false;
}

static void sb16_unrealize(DeviceState *dev)
{
    SB16State *s = SB16(dev);

    if (s->pcspk_source) {
        sb16_pcspk_class(s->pcspk_source)->detach(s->pcspk_source, s);
        object_unref(OBJECT(s->pcspk_source));
        s->pcspk_source = NULL;
    }
    if (s->adc_dma) {
        control(s, 0);
        s->adc_dma = false;
    }
    if (s->adc_timer) {
        timer_free(s->adc_timer);
        s->adc_timer = NULL;
    }
    if (s->opl3_probe) {
        portio_list_del(&s->fm_local_ports);
        portio_list_destroy(&s->fm_local_ports);
        portio_list_del(&s->fm_global_ports);
        portio_list_destroy(&s->fm_global_ports);
    }
    sb16_capture_stop(s);
    ct1741_stop_direct(s);
    ct1741_cancel_dma_id(s);
    ct1741_fw_free(s->firmware);
    s->firmware = NULL;
    sb16_remove_mpu(s);
    sb16_remove_gameport(s);
}

static void sb16_realizefn (DeviceState *dev, Error **errp)
{
    ISADevice *isadev = ISA_DEVICE (dev);
    ISABus *bus = isa_bus_from_device(isadev);
    SB16State *s = SB16 (dev);
    IsaDmaClass *k;

    s->legacy_board = sb16_legacy_model(OBJECT(dev)) != NULL;
    s->software_resources = !strcmp(object_get_typename(OBJECT(dev)),
                                    "sb16-ct2230");
    if (s->software_resources && s->dsp_firmware) {
        error_setg(errp, "sb16: CT2230 requires the compatibility DSP");
        return;
    }
    /* Both models expose a full AT attachment, not an 8-bit adaptation. */
    if (!isa_slot_supports_width(isadev->slot_width, ISA_SLOT_WIDTH_16)) {
        error_setg(errp, "sb16: %s requires a 16-bit ISA slot",
                   s->legacy_board ? sb16_legacy_model(OBJECT(dev)) : "generic");
        return;
    }
    if (s->legacy_board &&
        !sb16_legacy_validate(OBJECT(dev), s->port, s->irq, s->dma,
                              s->hdma, s->ver, s->mpu_iobase, errp)) {
        return;
    }

    /* Check before narrowing the base to the ISA registration API's u16. */
    if (s->port > UINT16_MAX) {
        error_setg(errp, "sb16: invalid ISA I/O base 0x%x", s->port);
        return;
    }

    /* Validate only the implemented DSP/mixer ranges, including generic. */
    for (const MemoryRegionPortio *pio = sb16_ioport_list;
         pio->size; pio++) {
        if (!isa_ioport_range_available(isadev, s->port + pio->offset,
                                        pio->len + pio->size - 1, errp)) {
            return;
        }
    }

    if (s->opl3_probe &&
        (!isa_ioport_range_available(isadev, s->port, 4, errp) ||
         !isa_ioport_range_available(isadev, s->port + 8, 2, errp) ||
         !isa_ioport_range_available(isadev, 0x388, 4, errp))) {
        return;
    }

    if (!audio_be_check(&s->audio_be, errp)) {
        return;
    }

    if (s->dma > 3 || !isa_at_slot_has_dma(isadev->slot_width, s->dma) ||
        !isa_at_slot_has_dma(isadev->slot_width, s->hdma)) {
        error_setg(errp, "sb16: invalid DMA channels (dma=%u, dma16=%u)",
                   (unsigned int)s->dma, (unsigned int)s->hdma);
        return;
    }

    s->isa_hdma = isa_bus_get_dma(bus, s->hdma);
    s->isa_dma = isa_bus_get_dma(bus, s->dma);
    if (!s->isa_dma || !s->isa_hdma) {
        error_setg(errp, "ISA controller does not support DMA");
        return;
    }

    /*
     * Check ownership before registering either callback. Generic boards
     * must not replace an existing device's DMA handler either.
     */
    IsaDmaClass *low = ISADMA_GET_CLASS(s->isa_dma);
    IsaDmaClass *high = ISADMA_GET_CLASS(s->isa_hdma);

    if ((s->legacy_board &&
         (!low->channel_available || !high->channel_available)) ||
        (low->channel_available &&
         !low->channel_available(s->isa_dma, s->dma)) ||
        (high->channel_available &&
         !high->channel_available(s->isa_hdma, s->hdma))) {
        error_setg(errp, "sb16: %s ISA DMA channels %u/%u are "
                   "unavailable (wrong width or already assigned)",
                   s->legacy_board ? sb16_legacy_model(OBJECT(dev)) : "generic",
                   s->dma, s->hdma);
        return;
    }
    s->pic = isa_bus_get_irq(bus, s->irq);
    if (!s->pic) {
        error_setg(errp, "sb16: %s has no ISA IRQ %u route",
                   s->legacy_board ? sb16_legacy_model(OBJECT(dev)) : "generic",
                   s->irq);
        return;
    }

    /* Fail before creating DSP timers or registering DMA callbacks. */
    if (!sb16_realize_gameport(s, bus, errp)) {
        return;
    }

    if (s->legacy_board && !sb16_realize_mpu(s, bus, errp)) {
        sb16_remove_gameport(s);
        return;
    }

    if (s->capture_line_in && s->dsp_firmware) {
        error_setg(errp, "sb16: capture-line-in requires the compatibility DSP");
        sb16_remove_mpu(s);
        sb16_remove_gameport(s);
        return;
    }
    if (s->dsp_cpu && !s->dsp_firmware) {
        error_setg(errp, "sb16: dsp-cpu requires dsp-firmware");
        sb16_remove_mpu(s);
        sb16_remove_gameport(s);
        return;
    }
    if (s->dsp_firmware) {
        s->firmware = ct1741_fw_new(s->dsp_firmware, s->dsp_cpu,
                                    sb16_firmware_action,
                                    sb16_firmware_midi_read,
                                    sb16_firmware_midi_irq, s, errp);
        if (!s->firmware) {
            sb16_remove_mpu(s);
            sb16_remove_gameport(s);
            return;
        }
    }

    s->mixer_regs[0x80] = magic_of_irq (s->irq);
    s->mixer_regs[0x81] = (1 << s->dma) | (1 << s->hdma);
    s->mixer_regs[0x82] = 2 << 5;

    s->csp_regs[5] = 1;
    s->csp_regs[9] = 0xf8;

    reset_mixer (s);
    s->aux_ts = timer_new_ns(QEMU_CLOCK_VIRTUAL, aux_timer, s);
    if (!s->aux_ts) {
        ct1741_fw_free(s->firmware);
        s->firmware = NULL;
        error_setg(errp, "Could not create SB16 auxiliary timer");
        sb16_remove_mpu(s);
        sb16_remove_gameport(s);
        return;
    }

    if (s->pcspk_in && !sb16_attach_pcspk(s, bus, errp)) {
        timer_free(s->aux_ts);
        s->aux_ts = NULL;
        ct1741_fw_free(s->firmware);
        s->firmware = NULL;
        sb16_remove_mpu(s);
        sb16_remove_gameport(s);
        return;
    }
    if (s->legacy_board) {
        s->adc_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, sb16_adc_tick, s);
    }

    isa_register_portio_list(isadev, &s->portio_list, s->port,
                             sb16_ioport_list, s, "sb16");
    if (s->opl3_probe) {
        ct1747_reset(&s->fm);
        isa_register_portio_list(isadev, &s->fm_local_ports, s->port,
                                 sb16_fm_local, s, "sb16-fm");
        isa_register_portio_list(isadev, &s->fm_global_ports, 0x388,
                                 sb16_fm_global, s, "sb16-fm-legacy");
    }

    k = ISADMA_GET_CLASS(s->isa_hdma);
    k->register_channel(s->isa_hdma, s->hdma, SB_read_DMA, s);

    k = ISADMA_GET_CLASS(s->isa_dma);
    k->register_channel(s->isa_dma, s->dma, SB_read_DMA, s);

    s->can_write = 1;
    s->dma_id_value = 0xaa;
    s->dma_id_mask = 0x96;
}

static const Property sb16_properties[] = {
    DEFINE_AUDIO_PROPERTIES(SB16State, audio_be),
    DEFINE_PROP_UINT32 ("version", SB16State, ver,  0x0405), /* 4.5 */
    DEFINE_PROP_UINT32 ("iobase",  SB16State, port, 0x220),
    DEFINE_PROP_UINT32 ("irq",     SB16State, irq,  5),
    DEFINE_PROP_UINT32 ("dma",     SB16State, dma,  1),
    DEFINE_PROP_UINT32 ("dma16",   SB16State, hdma, 5),
    DEFINE_PROP_UINT8("isa-slot-width", SB16State, parent_obj.slot_width,
                      ISA_SLOT_WIDTH_16),
    DEFINE_PROP_BOOL("gameport", SB16State, gameport_enabled, true),
};

static const Property sb16_legacy_midi_properties[] = {
    DEFINE_PROP_UINT32("mpu-iobase", SB16State, mpu_iobase, 0x330),
    DEFINE_PROP_STRING("midi-chardev", SB16State, midi_chardev),
    DEFINE_PROP_STRING("waveblaster-chardev", SB16State, waveblaster_chardev),
    DEFINE_PROP_STRING("waveblaster-soundfont", SB16State, waveblaster_soundfont),
    DEFINE_PROP_STRING("dsp-firmware", SB16State, dsp_firmware),
    DEFINE_PROP_STRING("dsp-cpu", SB16State, dsp_cpu),
    DEFINE_PROP_BOOL("speaker-softclip", SB16State, speaker_softclip, false),
    DEFINE_PROP_BOOL("pcspk-in", SB16State, pcspk_in, false),
    DEFINE_PROP_BOOL("capture-line-in", SB16State, capture_line_in, false),
    DEFINE_PROP_BOOL("opl3-probe", SB16State, opl3_probe, false),
};

void sb16_legacy_add_midi_properties(DeviceClass *dc)
{
    device_class_set_props(dc, sb16_legacy_midi_properties);
}

void sb16_legacy_midi_init(Object *obj)
{
    qdev_init_gpio_in_named(DEVICE(obj), sb16_mpu_irq, "midi", 1);
}

static void sb16_class_initfn(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS (klass);

    dc->realize = sb16_realizefn;
    dc->unrealize = sb16_unrealize;
    device_class_set_legacy_reset(dc, sb16_firmware_reset);
    set_bit(DEVICE_CATEGORY_SOUND, dc->categories);
    dc->desc = "Generic Sound Blaster 16 compatible (ISA, non-PnP)";
    dc->fw_name = "sb16";
    dc->vmsd = &vmstate_sb16;
    device_class_set_props(dc, sb16_properties);
}

static const TypeInfo sb16_info = {
    .name          = TYPE_SB16,
    .parent        = TYPE_ISA_DEVICE,
    .instance_size = sizeof (SB16State),
    .instance_init = sb16_initfn,
    .class_init    = sb16_class_initfn,
};

static void sb16_register_types (void)
{
    type_register_static (&sb16_info);
    audio_register_model("sb16-generic",
                         "Generic Sound Blaster 16 compatible (ISA, non-PnP)",
                         TYPE_SB16);
}

type_init (sb16_register_types)
