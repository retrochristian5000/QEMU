/* Creative CT1745 mixer register interface.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_AUDIO_CT1745_MIXER_H
#define HW_AUDIO_CT1745_MIXER_H

void ct1745_reset(uint8_t regs[256]);
bool ct1745_write(uint8_t regs[256], uint8_t reg, uint8_t value);

/* Apply CT1745 MIDI/master/output gain to native-endian stereo frames. */
void ct1745_midi_gain(const uint8_t regs[256], int16_t *pcm, size_t frames);

/* PC speaker is a mono output-only source, with four 6 dB steps. */
void ct1745_pcspk_render(const uint8_t regs[256], const uint8_t *src,
                          size_t frames, bool softclip, int16_t *dst);

/* Source order matches input selector bits 0 through 6. */
typedef struct CT1745Inputs {
    int16_t mic;
    int16_t cd[2];
    int16_t line[2];
    int16_t midi[2];
} CT1745Inputs;

/* Mono ADC callers use out[0]; all samples are native-endian signed PCM. */
void ct1745_capture(const uint8_t regs[256], const CT1745Inputs *inputs,
                    int16_t out[2]);

typedef struct CT1745ToneState {
    int64_t treble_lp[2];
    int64_t bass_lp[2];
    unsigned int rate;
} CT1745ToneState;

/* Caller supplies frames * (wide ? 2 : 1) * (stereo ? 2 : 1)
 * source bytes and frames * 4 output bytes. Output is signed LE stereo. */
size_t ct1745_pcm_render(const uint8_t regs[256], CT1745ToneState *tone,
                         unsigned int rate, const uint8_t *src,
                         size_t frames, bool wide, bool is_signed,
                         bool stereo, bool speaker_softclip, uint8_t *dst);

#endif
