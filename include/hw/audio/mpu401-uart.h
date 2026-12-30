/*
 * Reusable ISA MPU-401 UART-compatible interface.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_AUDIO_MPU401_UART_H
#define HW_AUDIO_MPU401_UART_H

#include "qemu/audio.h"

#define TYPE_MPU401_UART "mpu401-uart-compat"

/* irq=UINT32_MAX routes the named irq output through a containing board. */
#define MPU401_UART_SHARED_IRQ UINT32_MAX

/* Attach a board-owned MIDI synth to this UART, before guest execution.
 * Mixer registers are borrowed from the containing board until unrealize. */
bool mpu401_uart_attach_waveblaster(DeviceState *dev, AudioBackend *be,
                                   const char *soundfont,
                                   const uint8_t *mixer_regs, Error **errp);

/* Read the daughterboard analog return before mixer gain. */
void mpu401_uart_waveblaster_return(DeviceState *dev, int16_t frame[2]);

/* Non-UART SB-MIDI uses the board's shared physical serial output. */
bool mpu401_uart_dsp_busy(DeviceState *dev);
bool mpu401_uart_dsp_write(DeviceState *dev, uint8_t value);
void mpu401_uart_dsp_reset(DeviceState *dev);
void mpu401_uart_dsp_poll(DeviceState *dev);
void mpu401_uart_dsp_poll_set(DeviceState *dev, bool enabled);
void mpu401_uart_dsp_uart_enter(DeviceState *dev, bool timestamp);
void mpu401_uart_dsp_uart_exit(DeviceState *dev);
/* Low byte is MIDI; upper 24 bits are milliseconds. -1 means empty. */
int64_t mpu401_uart_dsp_read(DeviceState *dev, bool consume);

#endif
