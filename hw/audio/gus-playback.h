/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_AUDIO_GUS_PLAYBACK_H
#define HW_AUDIO_GUS_PLAYBACK_H

#include <stddef.h>
#include <stdint.h>

typedef size_t (*GUSPlaybackWrite)(void *opaque, void *buf, size_t bytes);

/* Drain a linear stereo S16 buffer, retaining the accepted frame position. */
static inline int gus_playback_write(int16_t *buf, int capacity, int *pos,
                                     int frames, GUSPlaybackWrite write,
                                     void *opaque)
{
    const size_t frame_bytes = 2 * sizeof(*buf);
    int done = 0;

    if (*pos < 0 || *pos > capacity || frames <= 0) {
        return 0;
    }
    if (frames > capacity - *pos) {
        frames = capacity - *pos;
    }

    while (frames > 0) {
        size_t bytes = (size_t)frames * frame_bytes;
        size_t written = write(opaque, buf + (size_t)*pos * 2, bytes);
        int accepted;

        if (!written || written > bytes || written % frame_bytes) {
            break;
        }

        accepted = written / frame_bytes;
        *pos += accepted;
        done += accepted;
        frames -= accepted;
    }
    return done;
}

#endif
