/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/audio/gus-playback.h"

typedef struct {
    int16_t received[10];
    size_t used;
    size_t limit;
} PlaybackSink;

static size_t sink_write(void *opaque, void *buf, size_t bytes)
{
    PlaybackSink *sink = opaque;
    size_t n = MIN(bytes, sink->limit);

    g_assert_cmpuint(sink->used + n, <=, sizeof(sink->received));
    memcpy((uint8_t *)sink->received + sink->used, buf, n);
    sink->used += n;
    sink->limit -= n;
    return n;
}

static void test_short_write(void)
{
    int16_t pcm[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    PlaybackSink sink = { .limit = 8 };
    int pos = 0;

    g_assert_cmpint(gus_playback_write(pcm, 5, &pos, 5, sink_write, &sink),
                    ==, 2);
    g_assert_cmpint(pos, ==, 2);
    g_assert_cmpint(gus_playback_write(pcm, 5, &pos, 3, sink_write, &sink),
                    ==, 0);
    g_assert_cmpint(pos, ==, 2);

    sink.limit = 4;
    g_assert_cmpint(gus_playback_write(pcm, 5, &pos, 3, sink_write, &sink),
                    ==, 1);
    g_assert_cmpint(pos, ==, 3);

    sink.limit = 8;
    g_assert_cmpint(gus_playback_write(pcm, 5, &pos, 9, sink_write, &sink),
                    ==, 2);
    g_assert_cmpint(pos, ==, 5);
    g_assert_cmpuint(sink.used, ==, sizeof(pcm));
    g_assert_cmpmem(sink.received, sizeof(sink.received), pcm, sizeof(pcm));

    g_assert_cmpint(gus_playback_write(pcm, 5, &pos, 1, sink_write, &sink),
                    ==, 0);
    g_assert_cmpint(pos, ==, 5);

    /* A newly mixed linear buffer starts at frame zero. */
    pos = 0;
    sink.used = 0;
    sink.limit = sizeof(pcm);
    g_assert_cmpint(gus_playback_write(pcm, 5, &pos, 5, sink_write, &sink),
                    ==, 5);
    g_assert_cmpmem(sink.received, sizeof(sink.received), pcm, sizeof(pcm));
}

static size_t subframe_write(void *opaque, void *buf, size_t bytes)
{
    return 1;
}

static void test_no_frame_progress(void)
{
    int16_t pcm[2] = { 0 };
    int pos = 0;

    g_assert_cmpint(gus_playback_write(pcm, 1, &pos, 1, subframe_write, NULL),
                    ==, 0);
    g_assert_cmpint(pos, ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/gus/playback/short-write", test_short_write);
    g_test_add_func("/gus/playback/no-frame-progress", test_no_frame_progress);
    return g_test_run();
}
