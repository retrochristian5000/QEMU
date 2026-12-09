/*
 * ISA MPU-401 UART and CT1740 shared interrupt tests.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include <glib/gstdio.h>
#ifndef _WIN32
#include "qemu/sockets.h"
#endif

#define MIDI_FRAME_NS 320000

static void enter_uart(QTestState *s, unsigned int base)
{
    g_assert_cmphex(qtest_inb(s, base + 1), ==, 0x80);
    qtest_outb(s, base + 1, 0xff);
    g_assert_cmphex(qtest_inb(s, base + 1), ==, 0);
    g_assert_cmphex(qtest_inb(s, base), ==, 0xfe);
    g_assert_cmphex(qtest_inb(s, base + 1), ==, 0x80);
    qtest_outb(s, base + 1, 0x3f);
    g_assert_cmphex(qtest_inb(s, base + 1), ==, 0);
    g_assert_cmphex(qtest_inb(s, base), ==, 0xfe);
    g_assert_cmphex(qtest_inb(s, base + 1), ==, 0x80);
}

static void test_mpu_tx(void)
{
    static const uint8_t bytes[] = { 0x90, 0x3c, 0x7f };
    QTestState *s = qtest_init("-M pc -nodefaults "
                               "-chardev ringbuf,id=midi,size=4096 "
                               "-device mpu401-uart-compat,chardev=midi");
    QDict *reply;

    qtest_outb(s, 0x330, 0x55); /* Ignore data before UART mode. */
    enter_uart(s, 0x330);
    for (size_t i = 0; i < ARRAY_SIZE(bytes); i++) {
        qtest_outb(s, 0x330, bytes[i]);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0xc0);
        qtest_clock_step(s, MIDI_FRAME_NS - 1);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0xc0);
        qtest_clock_step(s, 1);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
    }
    reply = qtest_qmp_assert_success_ref(s,
        "{'execute':'ringbuf-read','arguments':"
        "{'device':'midi','size':16,'format':'base64'}}");
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "kDx/");
    qobject_unref(reply);

    qtest_outb(s, 0x330, 0x91);
    qtest_outb(s, 0x331, 0xff); /* Reset cancels pending transmit. */
    g_assert_cmphex(qtest_inb(s, 0x330), ==, 0xfe);
    qtest_clock_step(s, MIDI_FRAME_NS);
    reply = qtest_qmp_assert_success_ref(s,
        "{'execute':'ringbuf-read','arguments':"
        "{'device':'midi','size':16,'format':'base64'}}");
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, "");
    qobject_unref(reply);
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
    qtest_quit(s);
}

static void check_midi_capture(QTestState *s, const char *id,
                               const char *expected)
{
    QDict *reply = qtest_qmp_assert_success_ref(s,
        "{'execute':'ringbuf-read','arguments':"
        "{'device':%s,'size':16,'format':'base64'}}", id);

    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, expected);
    qobject_unref(reply);
}

static void test_sb16_waveblaster(gconstpointer opaque)
{
    const char *type = opaque;
    static const uint8_t bytes[] = { 0x90, 0x3c, 0x7f };
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                                "-chardev ringbuf,id=midi,size=4096 "
                                "-chardev ringbuf,id=wave,size=4096 "
                                "-device %s,id=card,audiodev=snd,gameport=off,"
                                "midi-chardev=midi,waveblaster-chardev=wave",
                                type);

    enter_uart(s, 0x330);
    for (size_t i = 0; i < ARRAY_SIZE(bytes); i++) {
        qtest_outb(s, 0x330, bytes[i]);
        qtest_clock_step(s, MIDI_FRAME_NS - 1);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0xc0);
        check_midi_capture(s, "midi", "");
        check_midi_capture(s, "wave", "");
        qtest_clock_step(s, 1);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
        /* Read each frame before starting the next one. */
        g_autofree char *expected = g_base64_encode(bytes + i, 1);
        check_midi_capture(s, "midi", expected);
        check_midi_capture(s, "wave", expected);
    }

    qtest_outb(s, 0x330, 0x91);
    qtest_outb(s, 0x331, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x330), ==, 0xfe);
    qtest_clock_step(s, MIDI_FRAME_NS);
    check_midi_capture(s, "midi", "");
    check_midi_capture(s, "wave", "");
    qtest_quit(s);
}

#ifndef _WIN32
/* Fill an actual nonblocking FIFO before launch: deterministic EAGAIN. */
static void test_waveblaster_backpressure(gconstpointer data)
{
    bool block_wave = GPOINTER_TO_UINT(data);
    const char *fast = block_wave ? "midi" : "wave";
    g_autofree char *dir = g_dir_make_tmp("qemu-wave-pipe-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *in_path = NULL;
    g_autofree char *out_path = NULL;
    g_autofree char *arg = NULL;
    uint8_t fill[4096] = { 0 };
    uint8_t expected[256];
    uint8_t received[256];
    size_t filled = 0;
    size_t got = 0;
    ssize_t n;
    int fd;
    QTestState *s;

    g_assert_nonnull(dir);
    path = g_build_filename(dir, "blocked", NULL);
    in_path = g_strconcat(path, ".in", NULL);
    out_path = g_strconcat(path, ".out", NULL);
    g_assert_cmpint(mkfifo(in_path, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out_path, 0600), ==, 0);
    fd = open(out_path, O_RDWR | O_NONBLOCK);
    g_assert_cmpint(fd, >=, 0);
    while ((n = write(fd, fill, sizeof(fill))) > 0) {
        filled += n;
    }
    g_assert_cmpint(errno, ==, EAGAIN);
    /* A short write might fit when a PIPE_BUF-sized write cannot. */
    while ((n = write(fd, fill, 1)) == 1) {
        filled++;
    }
    g_assert_cmpint(errno, ==, EAGAIN);
    g_assert_cmpuint(filled, >, 0);

    arg = g_shell_quote(path);
    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-chardev pipe,id=blocked,path=%s "
                    "-chardev ringbuf,id=%s,size=4096 "
                    "-device sb16-ct1740,audiodev=snd,"
                    "midi-chardev=%s,waveblaster-chardev=%s",
                    arg, fast, block_wave ? fast : "blocked",
                    block_wave ? "blocked" : fast);
    enter_uart(s, 0x330);
    for (unsigned int i = 0; i < ARRAY_SIZE(expected) + 2; i++) {
        uint8_t byte = i & 0x7f;
        g_autofree char *encoded = g_base64_encode(&byte, 1);

        if (i < ARRAY_SIZE(expected)) {
            expected[i] = byte;
        }
        qtest_outb(s, 0x330, byte);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0xc0);
        qtest_clock_step(s, MIDI_FRAME_NS);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
        check_midi_capture(s, fast, encoded);
    }

    /* UART reset does not retract completed frames from host queues. */
    qtest_outb(s, 0x331, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x330), ==, 0xfe);
    while (filled) {
        n = read(fd, fill, MIN(filled, sizeof(fill)));
        g_assert_cmpint(n, >, 0);
        filled -= n;
    }
    qtest_clock_step(s, MIDI_FRAME_NS);
    while (got < sizeof(received)) {
        n = read(fd, received + got, sizeof(received) - got);
        g_assert_cmpint(n, >, 0);
        got += n;
    }
    g_assert_cmpmem(received, sizeof(received), expected, sizeof(expected));
    g_assert_cmpint(read(fd, fill, 1), ==, -1);
    g_assert_cmpint(errno, ==, EAGAIN);

    qtest_quit(s);
    close(fd);
    unlink(in_path);
    unlink(out_path);
    rmdir(dir);
}
#endif

static void test_sb16_soundfont_error(void)
{
    if (g_test_subprocess()) {
        g_autofree char *dir = g_dir_make_tmp("qemu-wave-XXXXXX", NULL);
        g_autofree char *missing = NULL;
        g_autofree char *arg = NULL;

        g_assert_nonnull(dir);
        missing = g_build_filename(dir, "missing.sf2", NULL);
        arg = g_shell_quote(missing);
        /* Ensure the path does not exist without leaving a temporary file. */
        g_assert_cmpint(g_rmdir(dir), ==, 0);
        QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                                   "-device sb16,audiodev=snd,"
                                   "waveblaster-soundfont=%s", arg);
        qtest_quit(s);
        return;
    }

    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
#ifdef CONFIG_FSYNTH
    g_test_trap_assert_stderr("*Wave Blaster: unable to load SoundFont*");
#else
    g_test_trap_assert_stderr("*Wave Blaster: Fsynth support is not built in*");
#endif
}

#ifdef CONFIG_FSYNTH
static void wave_mixer_write(QTestState *s, uint8_t reg, uint8_t value)
{
    qtest_outb(s, 0x224, reg);
    qtest_outb(s, 0x225, value);
}

static uint8_t wave_adc_read(QTestState *s)
{
    qtest_outb(s, 0x22c, 0x20);
    return qtest_inb(s, 0x22a);
}

static void test_sb16_soundfont(gconstpointer opaque)
{
    const char *board = opaque;
    const char *font = g_getenv("QTEST_WAVEBLASTER_SOUNDFONT");
    bool audible = false;
    static const uint8_t notes[] = { 0x90, 60, 100, 0x80, 60, 0 };
    QTestState *s;

    if (!font || !*font) {
        g_test_skip("Set QTEST_WAVEBLASTER_SOUNDFONT to a local SF2 fixture");
        return;
    }

    g_auto(GStrv) parts = g_strsplit(font, ",", -1);
    g_autofree char *escaped = g_strjoinv(",,", parts);
    g_autofree char *device = g_strdup_printf(
        "%s,id=card,audiodev=snd,waveblaster-soundfont=%s", board, escaped);
    g_autofree char *arg = g_shell_quote(device);

    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd -device %s", arg);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    enter_uart(s, 0x330);
    wave_mixer_write(s, 0x34, 0xf8);
    wave_mixer_write(s, 0x35, 0xf8);
    wave_mixer_write(s, 0x30, 0);
    wave_mixer_write(s, 0x31, 0);
    wave_mixer_write(s, 0x3f, 0xc0);
    wave_mixer_write(s, 0x3d, 0);
    for (size_t i = 0; i < ARRAY_SIZE(notes); i++) {
        qtest_outb(s, 0x330, notes[i]);
        qtest_clock_step(s, MIDI_FRAME_NS);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
        if (i == 2) {
            /* Fixture must contain an audible program 0, MIDI note 60. */
            for (unsigned int tick = 0; tick < 250; tick++) {
                qtest_clock_step(s, 1000000);
                wave_mixer_write(s, 0x3d, 0);
                g_assert_cmphex(wave_adc_read(s), ==, 0x80);
                wave_mixer_write(s, 0x3d, 0x60);
                audible |= wave_adc_read(s) != 0x80;
                if (audible) {
                    break;
                }
            }
            g_assert_true(audible);
        }
    }
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    wave_mixer_write(s, 0x3d, 0x60);
    g_assert_cmphex(wave_adc_read(s), ==, 0x80);
    qtest_quit(s);
}
#endif

static uint8_t sb16_pending(QTestState *s)
{
    qtest_outb(s, 0x224, 0x82);
    return qtest_inb(s, 0x225) & 7;
}

static void test_sb16_firmware_midi(void)
{
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    static const uint8_t bytes[] = { 0x90, 0x3c, 0x7f, 0xf2, 0xe1 };
    QTestState *s;

    if (!filename || !*filename) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }
    g_auto(GStrv) parts = g_strsplit(filename, ",", -1);
    g_autofree char *escaped = g_strjoinv(",,", parts);
    g_autofree char *device = g_strdup_printf(
        "sb16-ct1740,audiodev=snd,midi-chardev=midi,dsp-firmware=%s",
        escaped);
    g_autofree char *arg = g_shell_quote(device);

    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-chardev ringbuf,id=midi,size=4096 -device %s", arg);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* MPU mode is never entered: the DSP owns these command frames. */
    for (size_t i = 0; i < ARRAY_SIZE(bytes); i++) {
        g_autofree char *expected = g_base64_encode(bytes + i, 1);

        g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0);
        qtest_outb(s, 0x22c, 0x38);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0);
        check_midi_capture(s, "midi", "");
        qtest_outb(s, 0x22c, bytes[i]);
        /* Wait for the MCU to commit the byte, then observe wire busy. */
        for (unsigned int j = 0; j < 200 &&
             !(qtest_inb(s, 0x331) & 0x40); j++) {
            qtest_clock_step(s, 10000);
        }
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0xc0);
        g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0x80);
        check_midi_capture(s, "midi", "");
        qtest_clock_step(s, MIDI_FRAME_NS + 1000000);
        check_midi_capture(s, "midi", expected);
        g_assert_cmphex(sb16_pending(s), ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
    }
    /* An MPU data write outside UART mode remains ignored. */
    qtest_outb(s, 0x330, 0x55);
    qtest_clock_step(s, MIDI_FRAME_NS);
    check_midi_capture(s, "midi", "");
    /* A DSP reset cancels its own in-flight frame but preserves MPU mode. */
    enter_uart(s, 0x330);
    qtest_outb(s, 0x22c, 0x38);
    qtest_clock_step(s, 1000000);
    qtest_outb(s, 0x22c, 0x90);
    for (unsigned int j = 0; j < 200 &&
         !(qtest_inb(s, 0x331) & 0x40); j++) {
        qtest_clock_step(s, 10000);
    }
    g_assert_cmphex(qtest_inb(s, 0x331), ==, 0xc0);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    check_midi_capture(s, "midi", "");
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x330, 0xf8);
    qtest_clock_step(s, MIDI_FRAME_NS);
    check_midi_capture(s, "midi", "+A==");
    qtest_quit(s);
}

static void test_sb16_shared_irq(gconstpointer opaque)
{
    unsigned int base = GPOINTER_TO_UINT(opaque);
    QTestState *s = qtest_initf("-M pc -nodefaults "
                                "-audiodev none,id=snd "
                                "-device sb16-ct1740,id=card,audiodev=snd,"
                                "mpu-iobase=0x%x", base);

    g_assert_true(qtest_qom_get_bool(s,
                      "/machine/peripheral/card/mpu401", "realized"));
    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_inb(s, 0x22a);
    qtest_outb(s, base + 1, 0xff);
    g_assert_cmphex(qtest_inb(s, base), ==, 0xfe);
    qtest_outb(s, base + 1, 0x3f);
    g_assert_cmphex(sb16_pending(s), ==, 4);
    g_assert_true(qtest_get_irq(s, 5));

    qtest_outb(s, 0x22c, 0xf2);
    qtest_outb(s, 0x22c, 0xf3);
    g_assert_cmphex(sb16_pending(s), ==, 7);
    qtest_inb(s, 0x22e);
    g_assert_cmphex(sb16_pending(s), ==, 6);
    g_assert_true(qtest_get_irq(s, 5));
    g_assert_cmphex(qtest_inb(s, base), ==, 0xfe);
    g_assert_cmphex(sb16_pending(s), ==, 2);
    g_assert_true(qtest_get_irq(s, 5));
    qtest_inb(s, 0x22f);
    g_assert_cmphex(sb16_pending(s), ==, 0);
    g_assert_false(qtest_get_irq(s, 5));

    qtest_outb(s, base + 1, 0xff);
    qtest_inb(s, base);
    qtest_outb(s, base + 1, 0x3f);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(sb16_pending(s), ==, 4);
    g_assert_true(qtest_get_irq(s, 5));
    g_assert_cmphex(qtest_inb(s, base), ==, 0xfe);
    g_assert_cmphex(sb16_pending(s), ==, 0);
    g_assert_false(qtest_get_irq(s, 5));
    qtest_quit(s);
}

#ifndef _WIN32
static void test_sb16_firmware_midi_poll(gconstpointer opaque)
{
    unsigned int mode = GPOINTER_TO_UINT(opaque);
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    static const uint8_t bytes[] = { 0x90, 0x30, 0xff, 0xf2 };
    g_autofree char *dir = NULL;
    g_autofree char *path = NULL;
    g_autofree char *arg = NULL;
    QTestState *s;
    int listener, peer;

    if (!filename || !*filename) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }
    dir = g_dir_make_tmp("qemu-sbmidi-XXXXXX", NULL);
    g_assert_nonnull(dir);
    path = g_build_filename(dir, "midi.sock", NULL);
    arg = g_shell_quote(path);
    g_auto(GStrv) parts = g_strsplit(filename, ",", -1);
    g_autofree char *escaped = g_strjoinv(",,", parts);
    g_autofree char *device = g_strdup_printf(
        "sb16-ct1740,audiodev=snd,midi-chardev=midi,dsp-firmware=%s",
        escaped);
    g_autofree char *devarg = g_shell_quote(device);

    listener = qtest_socket_server(path);
    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-chardev socket,id=midi,path=%s -device %s",
                    arg, devarg);
    peer = accept(listener, NULL, NULL);
    g_assert_cmpint(peer, >=, 0);
    close(listener);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, mode);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
    g_assert_cmpint(send(peer, bytes, sizeof(bytes), 0), ==, sizeof(bytes));
    for (size_t i = 0; i < ARRAY_SIZE(bytes); i++) {
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

        while (mode == 0x31 ? !(sb16_pending(s) & 1) :
                              !(qtest_inb(s, 0x22e) & 0x80)) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
        g_assert_cmphex(sb16_pending(s), ==, mode == 0x31 ? 1 : 0);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
        g_assert_cmphex(qtest_inb(s, 0x330), ==, 0xff);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, bytes[i]);
        g_assert_cmphex(sb16_pending(s), ==, mode == 0x31 ? 1 : 0);
        qtest_inb(s, 0x22e);
        g_assert_cmphex(sb16_pending(s), ==, 0);
    }
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);

    if (mode == 0x31) {
        /* Ordinary DSP replies are not MIDI data or MIDI IRQs. */
        qtest_outb(s, 0x22c, 0xe1);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(sb16_pending(s), ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);
        g_assert_cmphex(sb16_pending(s), ==, 0);

        /* Disable reception with an unread MIDI byte and PCM8 IRQ. */
        qtest_outb(s, 0x22c, 0xf2);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(sb16_pending(s), ==, 1);
        qtest_inb(s, 0x22e);
        g_assert_cmpint(send(peer, bytes, 1, 0), ==, 1);
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (!(sb16_pending(s) & 1)) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
        qtest_outb(s, 0x22c, 0xf2);
        qtest_clock_step(s, 1000000);
        qtest_outb(s, 0x22c, 0x31);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0);
        g_assert_cmphex(sb16_pending(s), ==, 1);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
        g_assert_cmphex(sb16_pending(s), ==, 0);
        qtest_outb(s, 0x22c, 0xe1);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);
        g_assert_cmpint(send(peer, bytes, 1, 0), ==, 1);
        qtest_clock_step(s, 2000000);
        g_assert_cmphex(sb16_pending(s), ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
        /* Drain the backend byte through MPU below, not DSP. */
    }

    /* Reset restores the DSP command interface; MPU remains independent. */
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    enter_uart(s, 0x330);
    if (mode == 0x30) {
        g_assert_cmpint(send(peer, bytes, 1, 0), ==, 1);
    }
    /* For 31h, the byte sent while disabled is still at the backend. */
    {
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

        while (qtest_inb(s, 0x331) & 0x80) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
    }
    g_assert_cmphex(sb16_pending(s), ==, 4);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x330), ==, bytes[0]);
    g_assert_cmphex(sb16_pending(s), ==, 0);
    qtest_quit(s);
    close(peer);
    unlink(path);
    rmdir(dir);
}

static void test_sb16_firmware_midi_uart(gconstpointer opaque)
{
    unsigned int mode = GPOINTER_TO_UINT(opaque);
    bool irq = mode == 0x35 || mode == 0x37;
    bool timestamp = mode == 0x36 || mode == 0x37;
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    static const uint8_t bytes[] = { 0x90, 0x30, 0xff, 0xf2 };
    g_autofree char *dir = NULL;
    g_autofree char *path = NULL;
    g_autofree char *arg = NULL;
    QTestState *s;
    int listener, peer;

    if (!filename || !*filename) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }
    dir = g_dir_make_tmp("qemu-sbmidi-XXXXXX", NULL);
    g_assert_nonnull(dir);
    path = g_build_filename(dir, "midi.sock", NULL);
    arg = g_shell_quote(path);
    g_auto(GStrv) parts = g_strsplit(filename, ",", -1);
    g_autofree char *escaped = g_strjoinv(",,", parts);
    g_autofree char *device = g_strdup_printf(
        "sb16-ct1740,audiodev=snd,midi-chardev=midi,dsp-firmware=%s",
        escaped);
    g_autofree char *devarg = g_shell_quote(device);

    listener = qtest_socket_server(path);
    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-chardev socket,id=midi,path=%s -device %s",
                    arg, devarg);
    peer = accept(listener, NULL, NULL);
    g_assert_cmpint(peer, >=, 0);
    close(listener);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe4);
    qtest_clock_step(s, 1000000);
    qtest_outb(s, 0x22c, 0x5a);
    qtest_clock_step(s, 1000000);
    qtest_outb(s, 0x22c, mode);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
    qtest_clock_step(s, 260000000);
    g_assert_cmpint(send(peer, bytes, sizeof(bytes), 0), ==, sizeof(bytes));
    uint32_t previous = 0;
    for (size_t i = 0; i < ARRAY_SIZE(bytes); i++) {
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

        while (irq ? !(sb16_pending(s) & 1) :
                              !(qtest_inb(s, 0x22e) & 0x80)) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
        g_assert_cmphex(sb16_pending(s), ==, irq ? 1 : 0);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
        g_assert_cmphex(qtest_inb(s, 0x330), ==, 0xff);
        if (timestamp) {
            uint32_t stamp = qtest_inb(s, 0x22a);

            if (irq) {
                /* The full record is available at the first interrupt. */
                g_assert_cmphex(sb16_pending(s), ==, 1);
            } else {
                g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0x80);
            }
            stamp |= (uint32_t)qtest_inb(s, 0x22a) << 8;
            stamp |= (uint32_t)qtest_inb(s, 0x22a) << 16;
            g_assert_cmpuint(stamp, >=, 260);
            g_assert_cmpuint(stamp, >=, previous);
            previous = stamp;
        }
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, bytes[i]);
        /* Reading data does not acknowledge an interrupt. */
        g_assert_cmphex(sb16_pending(s), ==, irq ? 1 : 0);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
        g_assert_cmphex(sb16_pending(s), ==, 0);
    }
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);

    /* Raw command-like output is transmitted, not executed. */
    qtest_outb(s, 0x22c, 0xe1);
    qtest_clock_step(s, 2000000);
    {
        uint8_t received;
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        ssize_t n;

        do {
            n = recv(peer, &received, 1, MSG_DONTWAIT);
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                          errno == EINTR)) {
                g_assert_cmpint(g_get_monotonic_time(), <, deadline);
                qtest_clock_step(s, 10000);
                g_usleep(1000);
                continue;
            }
            break;
        } while (true);
        g_assert_cmpint(n, ==, 1);
        g_assert_cmphex(received, ==, 0xe1);
    }
    g_assert_cmphex(sb16_pending(s), ==, 0);

    /* Reset exits UART mode without clearing the saved DSP test register. */
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe8);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0x5a);
    if (irq) {
        /* A pending PCM16 IRQ survives both SB-MIDI ack and UART exit. */
        qtest_outb(s, 0x22c, 0xf3);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(sb16_pending(s), ==, 2);
        qtest_outb(s, 0x22c, mode);
        qtest_clock_step(s, 1000000);
        g_assert_cmpint(send(peer, bytes, 1, 0), ==, 1);
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (!(sb16_pending(s) & 1)) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
        g_assert_cmphex(sb16_pending(s), ==, 3);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0x80);
        g_assert_cmphex(sb16_pending(s), ==, 2);
        if (timestamp) {
            for (unsigned int i = 0; i < 3; i++) {
                qtest_inb(s, 0x22a);
                g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0x80);
                g_assert_cmphex(sb16_pending(s), ==, 2);
            }
        }
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, bytes[0]);

        g_assert_cmpint(send(peer, bytes, 1, 0), ==, 1);
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (!(sb16_pending(s) & 1)) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
        g_assert_cmphex(sb16_pending(s), ==, 3);
        if (timestamp) {
            /* Exit with a partially consumed record and unacknowledged IRQ. */
            qtest_inb(s, 0x22a);
            g_assert_cmphex(sb16_pending(s), ==, 3);
        }
        qtest_outb(s, 0x226, 1);
        qtest_outb(s, 0x226, 0);
        qtest_clock_step(s, 1000000);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
        g_assert_cmphex(sb16_pending(s), ==, 2);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
        qtest_inb(s, 0x22f);
        g_assert_cmphex(sb16_pending(s), ==, 0);
    }
    enter_uart(s, 0x330);
    g_assert_cmpint(send(peer, bytes, 1, 0), ==, 1);
    {
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

        while (qtest_inb(s, 0x331) & 0x80) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
    }
    g_assert_cmphex(sb16_pending(s), ==, 4);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x330), ==, bytes[0]);
    g_assert_cmphex(sb16_pending(s), ==, 0);
    qtest_quit(s);
    close(peer);
    unlink(path);
    rmdir(dir);
}
#endif

#ifndef _WIN32
/* Exercise the raw receive path through a real local character backend. */
static void test_sb16_midi_receive(void)
{
    static const uint8_t bytes[] = { 0x90, 0x3c, 0x7f };
    g_autofree char *dir = g_dir_make_tmp("qemu-mpu401-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *arg = NULL;
    QTestState *s;
    int listener, peer;

    g_assert_nonnull(dir);
    path = g_build_filename(dir, "midi.sock", NULL);
    arg = g_shell_quote(path);
    listener = qtest_socket_server(path);
    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-chardev socket,id=midi,path=%s "
                    "-device sb16-ct1740,audiodev=snd,midi-chardev=midi", arg);
    peer = accept(listener, NULL, NULL);
    g_assert_cmpint(peer, >=, 0);
    close(listener);

    enter_uart(s, 0x330);
    g_assert_cmphex(sb16_pending(s), ==, 0);
    qtest_outb(s, 0x22c, 0xf2); /* Keep an unrelated PCM IRQ pending. */
    g_assert_cmpint(send(peer, bytes, sizeof(bytes), 0), ==, sizeof(bytes));
    for (size_t i = 0; i < ARRAY_SIZE(bytes); i++) {
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

        /* Poll in small virtual-time increments; socket delivery is async. */
        while (qtest_inb(s, 0x331) & 0x80) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
        g_assert_cmphex(sb16_pending(s), ==, 5);
        g_assert_cmphex(qtest_inb(s, 0x330), ==, bytes[i]);
        g_assert_cmphex(sb16_pending(s), ==, 1);

        /* No second serial frame can finish this soon after the first.
         * Allow for up to 10 us of polling latency. */
        qtest_clock_step(s, MIDI_FRAME_NS - 20000);
        g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
        g_assert_cmphex(sb16_pending(s), ==, 1);
    }
    qtest_inb(s, 0x22e);
    g_assert_cmphex(sb16_pending(s), ==, 0);

    /* Reset drops unread receive state, without cancelling a PCM IRQ. */
    g_assert_cmpint(send(peer, bytes, sizeof(bytes), 0), ==, sizeof(bytes));
    {
        int64_t deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

        while (qtest_inb(s, 0x331) & 0x80) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
            qtest_clock_step(s, 10000);
            g_usleep(1000);
        }
    }
    qtest_outb(s, 0x22c, 0xf2);
    g_assert_cmphex(sb16_pending(s), ==, 5);
    qtest_outb(s, 0x331, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x330), ==, 0xfe);
    qtest_clock_step(s, 3 * MIDI_FRAME_NS);
    g_assert_cmphex(qtest_inb(s, 0x331), ==, 0x80);
    g_assert_cmphex(sb16_pending(s), ==, 1);
    qtest_inb(s, 0x22e);
    g_assert_cmphex(sb16_pending(s), ==, 0);
    qtest_quit(s);
    close(peer);
    unlink(path);
    rmdir(dir);
}
#endif

static void test_mpu_overlap(gconstpointer opaque)
{
    const char *devices = opaque;

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf("-M pc -nodefaults "
                                    "-audiodev none,id=snd %s", devices);
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*ISA I/O range*overlaps*");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("pc") && qtest_has_device("mpu401-uart-compat")) {
        qtest_add_func("/mpu401/tx", test_mpu_tx);
        if (qtest_has_device("sb16-ct1740")) {
            qtest_add_func("/mpu401/sb16/firmware-midi",
                           test_sb16_firmware_midi);
            qtest_add_func("/mpu401/sb16/soundfont-error",
                           test_sb16_soundfont_error);
#ifdef CONFIG_FSYNTH
            qtest_add_data_func("/mpu401/sb16/soundfont", "sb16",
                                test_sb16_soundfont);
            if (qtest_has_device("sb16-ct2230")) {
                qtest_add_data_func("/mpu401/ct2230/soundfont",
                                    "sb16-ct2230", test_sb16_soundfont);
            }
#endif
            qtest_add_data_func("/mpu401/sb16/waveblaster", "sb16-ct1740",
                                test_sb16_waveblaster);
            qtest_add_data_func("/mpu401/sb16/waveblaster-alias", "sb16",
                                test_sb16_waveblaster);
#ifndef _WIN32
            qtest_add_data_func("/mpu401/sb16/blocked-midi",
                                GUINT_TO_POINTER(0),
                                test_waveblaster_backpressure);
            qtest_add_data_func("/mpu401/sb16/blocked-wave",
                                GUINT_TO_POINTER(1),
                                test_waveblaster_backpressure);
            qtest_add_func("/mpu401/sb16/receive", test_sb16_midi_receive);
            qtest_add_data_func("/mpu401/sb16/firmware-midi-poll",
                                GUINT_TO_POINTER(0x30),
                                test_sb16_firmware_midi_poll);
            qtest_add_data_func("/mpu401/sb16/firmware-midi-input-irq",
                                GUINT_TO_POINTER(0x31),
                                test_sb16_firmware_midi_poll);
            qtest_add_data_func("/mpu401/sb16/firmware-midi-timestamp",
                                GUINT_TO_POINTER(0x36),
                                test_sb16_firmware_midi_uart);
            qtest_add_data_func("/mpu401/sb16/firmware-midi-uart",
                                GUINT_TO_POINTER(0x34),
                                test_sb16_firmware_midi_uart);
            qtest_add_data_func("/mpu401/sb16/firmware-midi-uart-irq",
                                GUINT_TO_POINTER(0x35),
                                test_sb16_firmware_midi_uart);
            qtest_add_data_func("/mpu401/sb16/firmware-midi-timestamp-irq",
                                GUINT_TO_POINTER(0x37),
                                test_sb16_firmware_midi_uart);
#endif
            qtest_add_data_func("/mpu401/sb16/default", GUINT_TO_POINTER(0x330),
                                test_sb16_shared_irq);
            qtest_add_data_func("/mpu401/sb16/alternate", GUINT_TO_POINTER(0x300),
                                test_sb16_shared_irq);
            qtest_add_data_func("/mpu401/sb16/overlap-first",
                                "-device mpu401-uart-compat "
                                "-device sb16-ct1740,audiodev=snd", test_mpu_overlap);
            qtest_add_data_func("/mpu401/sb16/overlap-last",
                                "-device sb16-ct1740,audiodev=snd "
                                "-device mpu401-uart-compat", test_mpu_overlap);
        }
    }
    return g_test_run();
}
