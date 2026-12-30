/*
 * Creative CT1745 mixer register state.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Creative Sound Blaster Series Hardware Programming Guide, chapter 4.
 * Register state and digital approximation of the PCM output mixer.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "ct1745-mixer.h"

typedef struct CT1745VolumePair {
    uint8_t compat;
    uint8_t left;
} CT1745VolumePair;

static const CT1745VolumePair volume_pairs[] = {
    { 0x22, 0x30 }, /* Master */
    { 0x04, 0x32 }, /* Voice */
    { 0x26, 0x34 }, /* MIDI */
    { 0x28, 0x36 }, /* CD */
    { 0x2e, 0x38 }, /* Line */
};

static void ct1745_sync_pair(uint8_t regs[256],
                             const CT1745VolumePair *pair)
{
    unsigned int left = pair->left;

    regs[pair->compat] = (regs[left] & 0xf0) | (regs[left + 1] >> 4);
}

void ct1745_reset(uint8_t regs[256])
{
    /* Unimplemented indices read as 0xff; preserve board resources. */
    memset(regs, 0xff, 0x80);
    memset(regs + 0x83, 0xff, 0x100 - 0x83);
    regs[0x00] = 0;
    /* Legacy SB Pro controls retained for compatibility only. */
    regs[0x0c] = 0;
    regs[0x0e] = 0;
    memset(regs + 0x30, 0, 0x18);
    memset(regs + 0x30, 0xc0, 6); /* 24 of 31: master, voice, MIDI */
    regs[0x3c] = 0x1f;
    regs[0x3d] = 0x15;
    regs[0x3e] = 0x0b;
    memset(regs + 0x44, 0x80, 4); /* Neutral treble and bass */
    regs[0x0a] = 0;
    for (size_t i = 0; i < ARRAY_SIZE(volume_pairs); i++) {
        ct1745_sync_pair(regs, &volume_pairs[i]);
    }
}

bool ct1745_write(uint8_t regs[256], uint8_t reg, uint8_t value)
{
    for (size_t i = 0; i < ARRAY_SIZE(volume_pairs); i++) {
        const CT1745VolumePair *pair = &volume_pairs[i];
        unsigned int left = pair->left;

        if (reg == pair->compat) {
            /*
             * Map the four-bit controls to the upper four bits of the
             * five-bit controls, clearing the extra precision bit.
             */
            regs[left] = value & 0xf0;
            regs[left + 1] = (value & 0x0f) << 4;
        } else if (reg == left || reg == left + 1) {
            regs[reg] = value & 0xf8;
        } else {
            continue;
        }
        ct1745_sync_pair(regs, pair);
        return true;
    }

    switch (reg) {
    case 0x00:
        ct1745_reset(regs);
        return true;
    case 0x0c:
        regs[reg] = value & 0x2e;
        return true;
    case 0x0e:
        regs[reg] = value & 0x22;
        return true;
    case 0x0a:
        regs[0x0a] = value & 7;
        regs[0x3a] = (value & 7) << 5;
        return true;
    case 0x3a:
        regs[0x3a] = value & 0xf8;
        regs[0x0a] = value >> 5;
        return true;
    case 0x3b:
    case 0x3f ... 0x42:
        regs[reg] = value & 0xc0;
        return true;
    case 0x3c:
        regs[reg] = value & 0x1f;
        return true;
    case 0x3d:
    case 0x3e:
        regs[reg] = value & 0x7f;
        return true;
    case 0x43:
        regs[reg] = value & 1;
        return true;
    case 0x44 ... 0x47:
        regs[reg] = value & 0xf0;
        return true;
    default:
        return false;
    }
}


/* Q24 amplitude multipliers for -124 to +18 dB, in 2 dB steps.
 * The two attenuators are cascaded before the output gain stage.
 * Integer coefficients keep results independent of the host FP library. */
static const uint32_t pcm_gain[] = {
    11, 13, 17, 21, 27, 33,
    42, 53, 67, 84, 106, 133,
    168, 211, 266, 335, 421, 531,
    668, 841, 1059, 1333, 1678, 2112,
    2659, 3347, 4214, 5305, 6679, 8409,
    10586, 13327, 16777, 21121, 26590, 33475,
    42142, 53054, 66791, 84085, 105857, 133266,
    167772, 211213, 265901, 334749, 421425, 530542,
    667913, 840853, 1058571, 1332662, 1677722, 2112126,
    2659010, 3347495, 4214246, 5305422, 6679130, 8408526,
    10585708, 13326616, 16777216, 21121264, 26590095, 33474947,
    42142461, 53054215, 66791300, 84085265, 105857077, 133266164,
};

static uint32_t ct1745_source_gain(const uint8_t regs[256],
                                   unsigned int source, unsigned int channel)
{
    unsigned int level = (regs[0x30 + channel] >> 3) +
                         (regs[source + channel] >> 3) +
                         3 * (regs[0x41 + channel] >> 6);

    return pcm_gain[level];
}

static int32_t pcm_decode(const uint8_t *src, bool wide, bool is_signed)
{
    if (wide) {
        uint32_t v = lduw_le_p(src);

        if (is_signed) {
            v ^= 0x8000;
        }
        return (int32_t)v - 32768;
    }

    return ((int32_t)(is_signed ? (*src ^ 0x80) : *src) - 128) * 256;
}

/*
 * Illustrative speaker amplifier soft knee, in normalized S16 units.
 * Linear to 75% full scale; a quadratic joins the saturation rail
 * with zero slope at 125%. The line path retains hard S16 clipping.
 */
static int16_t pcm_output(int64_t sample, bool speaker_softclip)
{
    const int64_t knee = 24576;
    const int64_t span = 8192;
    int64_t magnitude, over;

    if (!speaker_softclip) {
        return CLAMP(sample, -32768, 32767);
    }

    /* Bound the magnitude before squaring, including extreme overdrive. */
    magnitude = sample < 0 ? -MAX(sample, -40960) : MIN(sample, 40960);
    if (magnitude > knee) {
        over = magnitude - knee;
        magnitude -= over * over / (4 * span);
    }

    /* Symmetric rails for the nonlinear path. */
    magnitude = MIN(magnitude, 32767);
    return sample < 0 ? -magnitude : magnitude;
}

/*
 * Wave Blaster stereo return shares the FM/MIDI attenuator pair, not
 * the DSP voice pair. Keep native-endian samples for the synth backend.
 * The separate host voice cannot yet share the final analog sum.
 */
void ct1745_midi_gain(const uint8_t regs[256], int16_t *pcm, size_t frames)
{
    uint32_t left = ct1745_source_gain(regs, 0x34, 0);
    uint32_t right = ct1745_source_gain(regs, 0x34, 1);

    for (size_t i = 0; i < frames; i++) {
        pcm[0] = pcm_output((int64_t)pcm[0] * left / (1 << 24), false);
        pcm[1] = pcm_output((int64_t)pcm[1] * right / (1 << 24), false);
        pcm += 2;
    }
}

void ct1745_pcspk_render(const uint8_t regs[256], const uint8_t *src,
                          size_t frames, bool softclip, int16_t *dst)
{
    /* 3Bh: -18, -12, -6, 0 dB; master and output gain per side. */
    unsigned int speaker = 22 + 3 * (regs[0x3b] >> 6);
    uint32_t gain[2];

    for (unsigned int ch = 0; ch < 2; ch++) {
        gain[ch] = pcm_gain[speaker + (regs[0x30 + ch] >> 3) +
                            3 * (regs[0x41 + ch] >> 6)];
    }
    for (size_t i = 0; i < frames; i++) {
        int32_t sample = ((int32_t)src[i] - 128) * 256;

        for (unsigned int ch = 0; ch < 2; ch++) {
            *dst++ = pcm_output((int64_t)sample * gain[ch] / (1 << 24),
                                softclip);
        }
    }
}

/*
 * Figure 4-5: attenuate individual sources, sum the selected signals
 * independently, then apply the ADC input gain. Keep the sum wide.
 * Mic AGC is not modeled; bit 0 of 43h selects fixed +20 dB when set.
 */
void ct1745_capture(const uint8_t regs[256], const CT1745Inputs *inputs,
                    int16_t out[2])
{
    const int16_t samples[] = {
        inputs->mic, inputs->cd[1], inputs->cd[0],
        inputs->line[1], inputs->line[0], inputs->midi[1], inputs->midi[0],
    };
    static const uint8_t volume[] = {
        0x3a, 0x37, 0x36, 0x39, 0x38, 0x35, 0x34,
    };
    int64_t source[ARRAY_SIZE(samples)];

    for (size_t i = 0; i < ARRAY_SIZE(samples); i++) {
        unsigned int level = 31 + (regs[volume[i]] >> 3);

        source[i] = (int64_t)samples[i] * pcm_gain[level];
        if (!i && (regs[0x43] & 1)) {
            source[i] *= 10;
        }
    }
    for (unsigned int ch = 0; ch < 2; ch++) {
        unsigned int select = regs[0x3d + ch];
        unsigned int gain = 3 * (regs[0x3f + ch] >> 6);
        int64_t sum = 0;

        for (size_t i = 0; i < ARRAY_SIZE(source); i++) {
            if (select & (1U << i)) {
                sum += source[i];
            }
        }
        /* Divide before multiplying to bound intermediate products. */
        sum = sum / (1 << 16) * pcm_gain[62 + gain] /
              (INT64_C(1) << 32);
        out[ch] = pcm_output(sum, false);
    }
}

/* One-pole digital shelves, not a measured CT1745 analog response.
 * Filter states use Q8 samples; the coefficient is Q16. */
static unsigned int tone_alpha(unsigned int rate, unsigned int omega)
{
    return ((uint64_t)omega << 16) / ((uint64_t)rate + omega);
}

static int64_t tone_lowpass(int64_t x, int64_t *history, unsigned int alpha)
{
    *history += (x - *history) * alpha / 65536;
    return *history;
}

static int64_t tone_delta(uint8_t reg)
{
    unsigned int level = reg >> 4;

    /* Both 7 and 8 are 0 dB; the existing table has unity at 62. */
    return (int64_t)pcm_gain[62 + level - (level < 8 ? 7 : 8)] -
           (1 << 24);
}

static int64_t pcm_tone(const uint8_t regs[256], CT1745ToneState *tone,
                        unsigned int channel, int32_t sample,
                        unsigned int treble_alpha, unsigned int bass_alpha,
                        int64_t treble_delta, int64_t bass_delta)
{
    unsigned int pre = (regs[0x30 + channel] >> 3) +
                       (regs[0x32 + channel] >> 3);
    unsigned int post = 3 * (regs[0x41 + channel] >> 6);
    int64_t x = (int64_t)sample * pcm_gain[pre] / 65536;
    int64_t low;

    /* Master/voice attenuation, treble, bass, then output gain. */
    low = tone_lowpass(x, &tone->treble_lp[channel], treble_alpha);
    x += (x - low) * treble_delta / (1 << 24);
    low = tone_lowpass(x, &tone->bass_lp[channel], bass_alpha);
    x += low * bass_delta / (1 << 24);
    if (!treble_delta && !bass_delta) {
        /* Retain bit-exact neutral PCM behavior, including rounding. */
        return (int64_t)sample * ct1745_source_gain(regs, 0x32, channel) /
               (1 << 24);
    }
    return x * pcm_gain[62 + post] / (INT64_C(1) << 32);
}

size_t ct1745_pcm_render(const uint8_t regs[256], CT1745ToneState *tone,
                         unsigned int rate, const uint8_t *src,
                         size_t frames, bool wide, bool is_signed,
                         bool stereo, bool speaker_softclip, uint8_t *dst)
{
    size_t width = wide ? 2 : 1;
    unsigned int treble_alpha = tone_alpha(rate, 18850);
    unsigned int bass_alpha = tone_alpha(rate, 1257);
    int64_t treble[2] = { tone_delta(regs[0x44]), tone_delta(regs[0x45]) };
    int64_t bass[2] = { tone_delta(regs[0x46]), tone_delta(regs[0x47]) };

    if (tone->rate != rate) {
        *tone = (CT1745ToneState) { .rate = rate };
    }
    for (size_t i = 0; i < frames; i++) {
        int32_t l = pcm_decode(src, wide, is_signed);
        int32_t r = stereo ? pcm_decode(src + width, wide, is_signed) : l;

        int64_t left = pcm_tone(regs, tone, 0, l, treble_alpha, bass_alpha,
                                treble[0], bass[0]);
        int64_t right = pcm_tone(regs, tone, 1, r, treble_alpha, bass_alpha,
                                 treble[1], bass[1]);

        stw_le_p(dst, (uint16_t)pcm_output(left, speaker_softclip));
        stw_le_p(dst + 2, (uint16_t)pcm_output(right, speaker_softclip));
        src += width * (stereo ? 2 : 1);
        dst += 4;
    }

    return frames * 4;
}
