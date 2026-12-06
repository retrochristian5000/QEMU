/*
 * QEMU Hayes-compatible modem voice control tests
 *
 * Copyright 2026
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "chardev/modem-v21.h"
#include "chardev/modem-mnp5.h"
#include "qapi/error.h"
#include "qemu/config-file.h"
#include "qemu/module.h"
#include "qemu/option.h"
#include "qemu/sockets.h"
#include "qemu/main-loop.h"
#include "io/channel-socket.h"
#include "qapi/qapi-types-sockets.h"
#include "chardev/char-fe.h"
#include "chardev/char-serial.h"
#include "chardev/modem.h"
#include "system/system.h"

typedef struct ModemOutput {
    char buf[4096];
    size_t len;
} ModemOutput;

static int modem_can_read(void *opaque)
{
    ModemOutput *out = opaque;

    return sizeof(out->buf) - out->len - 1;
}

static void modem_read(void *opaque, const uint8_t *buf, int size)
{
    ModemOutput *out = opaque;

    g_assert_cmpint(size, <=, modem_can_read(opaque));
    memcpy(out->buf + out->len, buf, size);
    out->len += size;
    out->buf[out->len] = '\0';
}

static Chardev *modem_new_with_port(const char *label, const char *model,
                                   const char *port)
{
    QemuOpts *opts;
    Chardev *chr;

    opts = qemu_opts_create(qemu_find_opts("chardev"), label, 1,
                            &error_abort);
    qemu_opt_set(opts, "backend", "modem", &error_abort);
    if (model) {
        qemu_opt_set(opts, "model", model, &error_abort);
    }

    if (port) {
        qemu_opt_set(opts, "host", "127.0.0.1", &error_abort);
        qemu_opt_set(opts, "port", port, &error_abort);
    }
    chr = qemu_chr_new_from_opts(opts, NULL, &error_abort);
    qemu_opts_del(opts);
    return chr;
}

static Chardev *modem_new(const char *label, const char *model)
{
    return modem_new_with_port(label, model, NULL);
}

static const char *modem_command(CharFrontend *fe, ModemOutput *out,
                                 const char *command)
{
    int len = strlen(command);
    int ret;

    out->len = 0;
    out->buf[0] = '\0';
    ret = qemu_chr_fe_write(fe, (const uint8_t *)command, len);
    g_assert_cmpint(ret, ==, len);
    return out->buf;
}

static void assert_response_contains(const char *response, const char *text)
{
    g_assert_nonnull(strstr(response, text));
}

static void modem_frontend_init(CharFrontend *fe, ModemOutput *out,
                                Chardev *chr)
{
    qemu_chr_fe_init(fe, chr, &error_abort);
    qemu_chr_fe_set_handlers(fe, modem_can_read, modem_read,
                             NULL, NULL, out, NULL, true);
}

static void modem_frontend_cleanup(CharFrontend *fe, Chardev *chr)
{
    qemu_chr_fe_deinit(fe, false);
    object_unparent(OBJECT(chr));
}

/*
 * Microsoft KB153473 lists &Q6&K3 for Rockwell 14.4 V1.403/1.510.
 * Test the command family, not a claim of exact OEM firmware identity.
 */
static void test_msn_rockwell_init(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-msn-rockwell", "rockwell-v32bis");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT&Q5&K0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&Q6&K3\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "&Q6 ");
    assert_response_contains(modem_command(&fe, &out, "ATS39?\r"),
                             "\r\n003\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&W1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&Q5&K0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "&Q6 ");
    assert_response_contains(modem_command(&fe, &out, "ATS39?\r"),
                             "\r\n003\r\n");
    /* Command settings alone cannot establish a disconnected carrier. */
    assert_response_contains(modem_command(&fe, &out, "ATX4D0\r"),
                             "\r\nNO DIALTONE\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_rockwell_rc288dpi_flow(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-rockwell-reference", "rockwell-rc288dpi");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATI6\r"),
                             "RC288DPi (QEMU emulation)");
    assert_response_contains(modem_command(&fe, &out, "ATS39?\r"),
                             "\r\n003\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&K4S39?\r"),
                             "\r\n004\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS39=0S39?\r"),
                             "\r\n004\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&K2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS39?\r"),
                             "\r\n004\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&W1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&K0S39?\r"),
                             "\r\n000\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "&K4 S39:004");
    assert_response_contains(modem_command(&fe, &out, "AT&FS39?\r"),
                             "\r\n003\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&K3S39?\r"),
                             "\r\n003\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATA\r"),
                             "\r\nNO CARRIER\r\n");
    /* Disconnected line: blind dial cannot report a missing dial tone. */
    assert_response_contains(modem_command(&fe, &out, "ATX0D0\r"),
                             "\r\nNO CARRIER\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATX1D0\r"),
                             "\r\nNO CARRIER\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATX2D0\r"),
                             "\r\nNO DIALTONE\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATX3D0\r"),
                             "\r\nNO CARRIER\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATX4D0\r"),
                             "\r\nNO DIALTONE\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_rockwell_rc288dpi_s40(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-rockwell-s40", "rockwell-rc288dpi");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATS40?\r"),
                             "\r\n105\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\A0S40?\r"),
                             "\r\n041\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\A2S40?\r"),
                             "\r\n169\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\A3S40?\r"),
                             "\r\n233\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\K2S40?\r"),
                             "\r\n209\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS40=0S40?\r"),
                             "\r\n209\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\A4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\K6\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS40?\r"),
                             "\r\n209\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED MNP BLOCK SIZE:256");
    assert_response_contains(modem_command(&fe, &out, "AT&W1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&FS40?\r"),
                             "\r\n105\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\A3 \\K2 S40:209");
    modem_frontend_cleanup(&fe, chr);

    chr = modem_new("modem-paradyne-s40-isolation", "att-paradyne-3740");
    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT\\A3\\K2S40?\r"),
                             "\r\n000\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_rockwell_zoom_init(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-rockwell-zoom", "rockwell-rc288dpi");
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    /* Archived Zoom V.34X+ (2836) initialization, not an identity match. */
    reply = modem_command(&fe, &out,
                          "AT&FW2&C1&D2&K3&Q5%C3\\N3S7=50S46=138S48=7\r");
    assert_response_contains(reply, "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "&Q5 S36:007 S41:003 S46:138 S48:007");
    assert_response_contains(modem_command(&fe, &out, "AT%C0S41?S46?\r"),
                             "\r\n000\r\n\r\n136\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT%C1S41?S46?\r"),
                             "\r\n001\r\n\r\n136\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT%C2S41?S46?\r"),
                             "\r\n002\r\n\r\n138\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT%C4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\N2\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "&Q5 S36:004 S41:002 S46:138 S48:007");
    assert_response_contains(modem_command(&fe, &out, "AT\\N4S48?\r"),
                             "\r\n000\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\N5S48?\r"),
                             "\r\n128\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\N6\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS46=136S46?\r"),
                             "\r\n136\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS46=137\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&W1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "&Q5 S36:007 S41:003 S46:138 S48:007");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "&Q5 S36:004 S41:002 S46:136 S48:128");
    modem_frontend_cleanup(&fe, chr);

    chr = modem_new("modem-zoom-paradyne-isolation", "att-paradyne-3740");
    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT%C3\r"),
                             "\r\nERROR\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_selected_sreg(gconstpointer opaque)
{
    const char *model = opaque;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-sreg-selection", model);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT?\r"),
                             "\r\n000\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT?\r"),
                             "\r\n050\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT=20\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS?\r"),
                             "\r\n020\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS=25\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7?\r"),
                             "\r\n025\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS100\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS0=256\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT?\r"),
                             "\r\n025\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS0=2\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT?\r"),
                             "\r\n002\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7&F?\r"),
                             "\r\n000\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_selected_sreg_constraints(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-sreg-rockwell", "rockwell-rc288dpi");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATS39=0?\r"),
                             "\r\n003\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS46=136\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT=137\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT?\r"),
                             "\r\n136\r\n");
    modem_frontend_cleanup(&fe, chr);

    chr = modem_new("modem-sreg-paradyne", "att-paradyne-3740");
    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATS76=1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT=2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT?\r"),
                             "\r\n001\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_rockwell_aztech_init(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-aztech-init", "rockwell-rc288dpi");
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\r\n\\V0\r\n");
    /* Aztech AT2000 INF: shared command syntax, not hardware identity. */
    reply = modem_command(&fe, &out, "AT &F E0 V1 &C1 &D2 W2 \\V1\r");
    assert_response_contains(reply, "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "W2 &C1 &D2");
    assert_response_contains(reply, "\r\n\\V1\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\V2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATW3\r"),
                             "\r\nERROR\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "W2 &C1 &D2");
    assert_response_contains(reply, "\r\n\\V1\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\r\n\\V0\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\r\n\\V1\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\V\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\r\n\\V0\r\n");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\r\n\\V1\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATA\r"),
                             "\r\nNO CARRIER\r\n");
    modem_frontend_cleanup(&fe, chr);

    chr = modem_new("modem-aztech-paradyne-isolation", "att-paradyne-3740");
    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT\\V1\r"),
                             "\r\nERROR\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_gvc_dtr_reset(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-gvc-dtr-reset", opaque);
    int lines = CHR_TIOCM_DTR | CHR_TIOCM_RTS;

    modem_frontend_init(&fe, &out, chr);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out,
                                          "AT&D3S7=70&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7=20\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&D4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "&D3 ");
    lines = CHR_TIOCM_RTS;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "ATS7?\r"),
                             "\r\n070\r\n");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &lines), ==, 0);
    g_assert_cmphex(lines & (CHR_TIOCM_DTR | CHR_TIOCM_RTS), ==,
                    CHR_TIOCM_RTS);
    assert_response_contains(modem_command(&fe, &out, "ATS7=30\r"),
                             "\r\nOK\r\n");
    lines = CHR_TIOCM_RTS;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "ATS7?\r"),
                             "\r\n030\r\n");
    lines |= CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "AT&D2\r"),
                             "\r\nOK\r\n");
    lines &= ~CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "ATS7?\r"),
                             "\r\n030\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_repeat_without_cr(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-repeat", opaque);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "A/"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATE0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7=60S7?\r"),
                             "\r\n060\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "A"), ==, "");
    reply = modem_command(&fe, &out, "/");
    g_assert_cmpstr(reply, ==, "\r\n060\r\n\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "a/"), ==,
                    "\r\n060\r\n\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "\r\n"), ==, "");
    g_assert_cmpstr(modem_command(&fe, &out, "A/\r"), ==,
                    "\r\n060\r\n\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT\r"), ==, "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "A/AT\r"), ==,
                    "\r\nOK\r\n\r\nOK\r\n");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "A/"),
                             "\r\nERROR\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_freebsd_basic_connect(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-freebsd-basic", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0X0\r"),
                             "\r\nOK\r\n");
    /* These profiles have a legacy simulated connection without TCP. */
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==,
                    "\r\nCONNECT\r\n");
    assert_response_contains(modem_command(&fe, &out, "+++"),
                             "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATHV0\r"), ==, "\r\n0\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==, "\r\n1\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "+++"), ==, "\r\n0\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATHV1X4\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATD0\r"),
                             "\r\nCONNECT ");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_freebsd_offline(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-freebsd-offline", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0X4\r"),
                             "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==,
                    "\r\nNO DIALTONE\r\n");
    /* FreeBSD Handbook: basic responses, shorter modem wait, save. */
    assert_response_contains(modem_command(&fe, &out, "ATX0&W\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7=45&W\r"),
                             "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==,
                    "\r\nNO CARRIER\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATX4V0\r"),
                             "\r\n0\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==, "\r\n6\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATX0\r"),
                             "\r\n0\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==, "\r\n3\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS7?\r"),
                             "\r\n045\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==,
                    "\r\nNO CARRIER\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_os2_speaker_config(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-os2-speaker", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0L0M0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L0 M0 (speaker configuration only)");
    /* IBM Works modem preference commands from the Warp technical guide. */
    assert_response_contains(modem_command(&fe, &out, "ATV0M1L2\r"),
                             "\r\n0\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATV1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L2 M1 (speaker configuration only)");
    assert_response_contains(modem_command(&fe, &out, "ATL3M2&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATL4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATM4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L3 M2 (speaker configuration only)");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L2 M1 (speaker configuration only)");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L3 M2 (speaker configuration only)");
    assert_response_contains(modem_command(&fe, &out, "ATLM\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L0 M0 (speaker configuration only)");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "L3 M2 (speaker configuration only)");
    modem_frontend_cleanup(&fe, chr);
}

static void test_modem_paradyne_command_characters(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-paradyne-characters", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0S3?S4?S5?\r"),
                             "\r\n013\r\n\r\n010\r\n\r\n008\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATS3=128\r"), ==,
                    "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATS4=128\r"), ==,
                    "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATS5=128\r"), ==,
                    "\r\nERROR\r\n");

    /* Change all three characters using the old terminator. */
    g_assert_cmpstr(modem_command(&fe, &out, "ATS3=33S4=126S5=35\r"), ==,
                    "!~OK!~");
    g_assert_cmpstr(modem_command(&fe, &out, "AT"), ==, "");
    g_assert_cmpstr(modem_command(&fe, &out, "\r"), ==, "");
    g_assert_cmpstr(modem_command(&fe, &out, "!"), ==, "!~OK!~");
    g_assert_cmpstr(modem_command(&fe, &out, "ATS7=99#5!"), ==,
                    "!~OK!~");
    g_assert_cmpstr(modem_command(&fe, &out, "ATS7?!"), ==,
                    "!~095!~!~OK!~");
    g_assert_cmpstr(modem_command(&fe, &out, "AT&W1&Y1!"), ==,
                    "!~OK!~");
    assert_response_contains(modem_command(&fe, &out, "AT&F!"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATE0S3?S4?S5?\r"),
                             "\r\n013\r\n\r\n010\r\n\r\n008\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "!~OK!~");
    g_assert_cmpstr(modem_command(&fe, &out, "ATS3?S4?S5?!"), ==,
                    "!~033!~!~126!~!~035!~!~OK!~");
    qemu_modem_hardware_reset(chr);
    g_assert_cmpstr(modem_command(&fe, &out, "AT!"), ==, "!~OK!~");
    modem_frontend_cleanup(&fe, chr);
}

static void test_generic_data_identity(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-generic-data", "modem-generic");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATI3\r"),
                             "QEMU generic AT-compatible data modem");
    assert_response_contains(modem_command(&fe, &out, "ATI2\r"),
                             "ROM NOT EMULATED");
    assert_response_contains(modem_command(&fe, &out, "ATI4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS=?\r"),
                             "\r\n0\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS=1\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS=8\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS?\r"),
                             "\r\n0\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_data_model_rejects_voice(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-data", "hayes-accura-2400");
    const char *response;

    modem_frontend_init(&fe, &out, chr);

    response = modem_command(&fe, &out, "AT+FCLASS=?\r");
    assert_response_contains(response, "\r\n0,1\r\n");

    response = modem_command(&fe, &out, "AT+FCLASS=8\r");
    assert_response_contains(response, "\r\nERROR\r\n");

    modem_frontend_cleanup(&fe, chr);
}

static void test_voice_class_and_reset(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-voice", "rockwell-voice-14400");
    const char *response;

    modem_frontend_init(&fe, &out, chr);

    response = modem_command(&fe, &out, "AT+FCLASS=?\r");
    assert_response_contains(response, "\r\n0,1,8\r\n");

    response = modem_command(&fe, &out, "AT+FCLASS=8\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+FCLASS?\r");
    assert_response_contains(response, "\r\n8\r\n");

    response = modem_command(&fe, &out, "ATZ\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+FCLASS?\r");
    assert_response_contains(response, "\r\n0\r\n");

    response = modem_command(&fe, &out, "AT#CLS=8\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT#CLS?\r");
    assert_response_contains(response, "\r\n8\r\n");

    modem_frontend_cleanup(&fe, chr);
}

static void test_voice_configuration(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-voice-config", "rockwell-voice-14400");
    const char *response;

    modem_frontend_init(&fe, &out, chr);

    response = modem_command(&fe, &out, "AT+FCLASS=8\r");
    assert_response_contains(response, "\r\nOK\r\n");

    response = modem_command(&fe, &out, "AT+VSM=?\r");
    assert_response_contains(response,
                             "+VSM: 128,\"8-BIT LINEAR\",8,0,(8000),(0),(0)");
    response = modem_command(&fe, &out, "AT+VSM=128,8000\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+VSM?\r");
    assert_response_contains(response, "\r\n+VSM: 128,8000\r\n");

    response = modem_command(&fe, &out, "AT+VLS=1\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+VLS?\r");
    assert_response_contains(response, "\r\n+VLS: 1\r\n");

    response = modem_command(&fe, &out, "AT+VGR=96\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+VGR?\r");
    assert_response_contains(response, "\r\n+VGR: 96\r\n");

    response = modem_command(&fe, &out, "AT+VGT=160\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+VGT?\r");
    assert_response_contains(response, "\r\n+VGT: 160\r\n");

    response = modem_command(&fe, &out, "AT+VIP\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT+VLS?\r");
    assert_response_contains(response, "\r\n+VLS: 0\r\n");
    response = modem_command(&fe, &out, "AT+VGR?\r");
    assert_response_contains(response, "\r\n+VGR: 128\r\n");
    response = modem_command(&fe, &out, "AT+VGT?\r");
    assert_response_contains(response, "\r\n+VGT: 128\r\n");

    modem_frontend_cleanup(&fe, chr);
}

static void test_voice_transport_is_not_advertised(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-voice-transport",
                             "rockwell-voice-14400");
    const char *response;

    modem_frontend_init(&fe, &out, chr);
    modem_command(&fe, &out, "AT+FCLASS=8\r");

    response = modem_command(&fe, &out, "AT+VTX\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT+VRX\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT+VTR\r");
    assert_response_contains(response, "\r\nERROR\r\n");

    modem_frontend_cleanup(&fe, chr);
}

static void test_hardware_reset(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-hardware-reset", "rockwell-voice-14400");
    const char *response;

    modem_frontend_init(&fe, &out, chr);
    response = modem_command(&fe, &out, "AT+FCLASS=8\r");
    assert_response_contains(response, "\r\nOK\r\n");

    qemu_modem_hardware_reset(chr);

    response = modem_command(&fe, &out, "AT+FCLASS?\r");
    assert_response_contains(response, "\r\n0\r\n");
    modem_frontend_cleanup(&fe, chr);
}

/* Paradyne settings are command-plane state, not real fax/line negotiation. */
static void test_paradyne_3711_profile(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-paradyne-3711",
                             "att-paradyne-dataport-3711");
    const char *response;

    modem_frontend_init(&fe, &out, chr);
    response = modem_command(&fe, &out, "ATI3\r");
    assert_response_contains(response, "DataPort Express 3711 (QEMU emulation)");
    response = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(response, "\\N6 \\Q3 DCE:14400");

    response = modem_command(&fe, &out, "ATE1V1&F\\N7\\Q3%C1S7=60\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(response, "\\N7 \\Q3 DCE:14400");
    assert_response_contains(response, "S07:060");

    response = modem_command(&fe, &out, "AT%B12000\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(response, "\\N7 \\Q3 DCE:12000");
    response = modem_command(&fe, &out, "AT%B28800\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\Q5\r");
    assert_response_contains(response, "\r\nERROR\r\n");

    response = modem_command(&fe, &out, "ATZ\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(response, "\\N6 \\Q3 DCE:14400");
    response = modem_command(&fe, &out, "AT+FCLASS=8\r");
    assert_response_contains(response, "\r\nERROR\r\n");

    modem_frontend_cleanup(&fe, chr);
}

static void test_paradyne_3740_profile(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-paradyne-3740",
                             "att-paradyne-3740");
    const char *response;

    modem_frontend_init(&fe, &out, chr);
    response = modem_command(&fe, &out, "ATI3\r");
    assert_response_contains(response,
                             "DataPort Express 3740 V.34 V.FC (QEMU emulation)");
    response = modem_command(&fe, &out, "AT\\N6\\Q3%B28800\r");
    assert_response_contains(response, "\r\nOK\r\n");
    /* Initialization used by the archived DataPort Express V.34 driver. */
    response = modem_command(&fe, &out, "ATE1V1&F\\N7\\Q3%C1S7=60\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(response, "\\N7 \\Q3 DCE:28800");
    assert_response_contains(response, "S07:060");
    response = modem_command(&fe, &out, "AT\\N8\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%B16800\\Q4\r");
    assert_response_contains(response, "\r\nOK\r\n");
    response = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(response, "\\N7 \\Q4 DCE:16800");
    response = modem_command(&fe, &out, "AT%B999999999999999999999\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%B28800\r");
    assert_response_contains(response, "\r\nOK\r\n");

    modem_frontend_cleanup(&fe, chr);
}

/*
 * Archived Hayes reference strings, not recovered AOL database entries.
 * Both select the same 3740 factory policy; acceptance is not negotiation.
 */
static void test_dataport_hayes_profiles(void)
{
    static const char *const setup[] = {
        "AT&FE1Q0V1&D2X4&C1\r",
        "AT&F&C1&D2&K3&Q5E1V1Q0X4\r",
    };
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-hayes-profiles", "att-paradyne-3740");
    const char *reply;
    g_autofree char *baseline = NULL;

    modem_frontend_init(&fe, &out, chr);
    for (unsigned i = 0; i < G_N_ELEMENTS(setup); i++) {
        assert_response_contains(modem_command(&fe, &out,
                                 "ATE0&Q0&K0%C0\r"), "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, setup[i]),
                                 "\r\nOK\r\n");
        reply = modem_command(&fe, &out, "AT&V\r");
        assert_response_contains(reply, "E1 Q0 V1 X4");
        assert_response_contains(reply, "&C1 &D2 %C1");
        assert_response_contains(reply, "\\N6 \\Q3 DCE:28800");
        assert_response_contains(reply, "&Q5");
        assert_response_contains(reply,
                                 "REQUESTED LINK: V.42/MNP");
        assert_response_contains(reply, "LINE ERROR CONTROL: NOT NEGOTIATED");
        if (!baseline) {
            baseline = g_strdup(reply);
        } else {
            g_assert_cmpstr(reply, ==, baseline);
        }
    }

    /* Explicit mode changes must not be confused with the dialer labels. */
    assert_response_contains(modem_command(&fe, &out, "ATE0&Q0\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\N1 \\Q3");
    assert_response_contains(reply, "REQUESTED LINK: DIRECT");
    assert_response_contains(modem_command(&fe, &out, "AT&Q6\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\N0 \\Q3");
    assert_response_contains(reply, "REQUESTED LINK: NORMAL BUFFERED");
    assert_response_contains(modem_command(&fe, &out, "AT&Q5\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\N6 \\Q3");
    assert_response_contains(reply, "REQUESTED LINK: V.42/MNP");
    assert_response_contains(reply, "LINE ERROR CONTROL: NOT NEGOTIATED");
    assert_response_contains(modem_command(&fe, &out, "ATD0\r"),
                             "\r\nNO DIALTONE\r\n");
    modem_frontend_cleanup(&fe, chr);
}

/*
 * Generic AT&T V.34 reference setup (Dew Associates), not a recovered
 * AOL record. Keep the DataPort identity and its original rate ceiling.
 */
static void test_dataport_generic_att_v34(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-att-v34-reference", "att-paradyne-3740");
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    /* Deliberately start with nondefault settings. */
    assert_response_contains(modem_command(&fe, &out,
                             "ATE0&D2&K0\\N1%C0S0=2%M2%B14400\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F0&D0S0=0\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "E1 Q0 V1 X4");
    assert_response_contains(reply, "&C1 &D0 %C1");
    assert_response_contains(reply, "S00:000");
    assert_response_contains(reply, "\\N6 \\Q3 DCE:28800");
    assert_response_contains(reply, "%M0 %B28800");
    assert_response_contains(reply, "LINE ERROR CONTROL: NOT NEGOTIATED");

    /* AT&T V.34 data initialization variants from USRobotics FAQ 3008. */
    assert_response_contains(modem_command(&fe, &out, "AT&F\\N1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED LINK: DIRECT");
    assert_response_contains(modem_command(&fe, &out, "AT&F\\N\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED LINK: NORMAL BUFFERED");
    assert_response_contains(modem_command(&fe, &out, "AT&F%C\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "%C0");
    assert_response_contains(reply, "\\N6 \\Q3 DCE:28800");

    /* V.34+ rates are not implied by the generic AT&T label. */
    assert_response_contains(modem_command(&fe, &out, "AT%B31200\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT%B33600\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT%M1%B28800\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "%M1 %B28800");
    assert_response_contains(modem_command(&fe, &out, "ATI3\r"),
                             "DataPort Express 3740 V.34 V.FC");
    modem_frontend_cleanup(&fe, chr);
}

static void test_lucent_v34plus(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-lucent-v34plus", "att-lucent-v34plus");
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0\r"), "OK");
    assert_response_contains(modem_command(&fe, &out, "ATI3\r"),
                             "AT&T/Lucent V.34+");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "N1 S28:001 S37:000 S38:000");
    assert_response_contains(reply, "\\N3 \\Q3 MAX DCE:33600");

    for (unsigned i = 0; i <= 20; i++) {
        g_autofree char *cmd = g_strdup_printf("ATS37=%u\r", i);
        g_autofree char *expected = g_strdup_printf("\r\n%03u\r\n", i);
        bool valid = i != 1 && i != 4 && i <= 19;

        assert_response_contains(modem_command(&fe, &out, cmd),
                                 valid ? "OK" : "ERROR");
        if (valid) {
            assert_response_contains(modem_command(&fe, &out, "ATS37?\r"),
                                     expected);
        }
    }
    assert_response_contains(modem_command(&fe, &out, "ATS37?\r"),
                             "\r\n019\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS38=1\r"), "ERROR");
    assert_response_contains(modem_command(&fe, &out, "ATN0&Q0&K4\r"), "OK");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "N0 S28:001 S37:019 S38:000");
    assert_response_contains(reply, "\\N0 \\Q1 MAX DCE:33600");
    assert_response_contains(modem_command(&fe, &out, "AT\\N1\r"), "OK");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\N1 \\Q1");
    assert_response_contains(modem_command(&fe, &out, "AT&Q5\\Q3\r"), "OK");
    assert_response_contains(modem_command(&fe, &out, "AT\\N7\r"), "OK");
    assert_response_contains(modem_command(&fe, &out, "AT\\N6\r"), "ERROR");
    assert_response_contains(modem_command(&fe, &out, "AT\\Q2\r"), "ERROR");
    assert_response_contains(modem_command(&fe, &out, "ATN2\r"), "ERROR");
    assert_response_contains(modem_command(&fe, &out, "AT&W0\r"), "OK");
    assert_response_contains(modem_command(&fe, &out, "AT&FE0\r"), "OK");
    assert_response_contains(modem_command(&fe, &out, "ATS37?\r"), "\r\n000\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ0\r"), "OK");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "N0 S28:001 S37:019 S38:000");
    assert_response_contains(reply, "\\N3 \\Q3 MAX DCE:33600");
    assert_response_contains(reply, "LINE ERROR CONTROL: NOT NEGOTIATED");
    assert_response_contains(modem_command(&fe, &out, "ATX3D0\r"), "NO CARRIER");
    assert_response_contains(modem_command(&fe, &out, "ATX4D0\r"), "NO DIALTONE");
    modem_frontend_cleanup(&fe, chr);
}

/* Reference-based probe replies, not a verified historical CRC. */
static void test_paradyne_3740_unimodem_probe(void)
{
    static const char *const expected[11] = {
        [0] = "28800",
        [3] = "AT&T DataPort Express 3740 V.34 V.FC (QEMU emulation)",
    };
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-paradyne-3740-probe",
                             "att-paradyne-3740");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0Q0V1\r"),
                             "\r\nOK\r\n");
    for (unsigned i = 0; i < G_N_ELEMENTS(expected); i++) {
        g_autofree char *command = g_strdup_printf("ATI%u\r", i);
        g_autofree char *reply = expected[i] ?
            g_strdup_printf("\r\n%s\r\n\r\nOK\r\n", expected[i]) :
            g_strdup("\r\nERROR\r\n");

        g_assert_cmpstr(modem_command(&fe, &out, command), ==, reply);
    }
    g_assert_cmpstr(modem_command(&fe, &out, "AT%V\r"), ==,
                    "\r\nQEMU DataPort Express 3740 profile\r\n\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATI\r"), ==,
                    "\r\n28800\r\n\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATI19\r"), ==,
                    "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATV0I8\r"), ==, "\r\n4\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATV1\r"), ==, "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATQ1I8\r"), ==, "");
    g_assert_cmpstr(modem_command(&fe, &out, "ATQ0I0\r"), ==,
                    "\r\n28800\r\n\r\nOK\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_paradyne_3740_legacy_name(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-paradyne-3740-legacy",
                             "att-paradyne-dataport-3740");

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATI3\r"),
                             "DataPort Express 3740 V.34 V.FC (QEMU emulation)");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_family_controls(gconstpointer opaque)
{
    const char *model = opaque;
    bool v34 = !strcmp(model, "att-paradyne-3740");
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-dataport-family", model);
    int lines = 0;

    modem_frontend_init(&fe, &out, chr);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &lines), ==, 0);
    g_assert_false(lines & CHR_TIOCM_CTS);
    lines = CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &lines), ==, 0);
    g_assert_true(lines & CHR_TIOCM_CTS);
    lines = 0;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "AT\\D0\\A1\r"),
                             "\r\nOK\r\n");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &lines), ==, 0);
    g_assert_true(lines & CHR_TIOCM_CTS);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\D0 \\A1");
    assert_response_contains(modem_command(&fe, &out, "AT\\A4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT%M2\r"),
                             v34 ? "\r\nOK\r\n" : "\r\nERROR\r\n");
    if (!v34) {
        assert_response_contains(modem_command(&fe, &out, "AT%BL2400\r"),
                                 "\r\nERROR\r\n");
    }
    if (v34) {
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "%M2");
        assert_response_contains(modem_command(&fe, &out, "AT%M3\r"),
                                 "\r\nERROR\r\n");
    }
    assert_response_contains(modem_command(&fe, &out, "AT%V\r"),
                             v34 ? "DataPort Express 3740" :
                                   "DataPort Express 3711");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\D1 \\A3");
    if (v34) {
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "%M0");
    }
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &lines), ==, 0);
    g_assert_false(lines & CHR_TIOCM_CTS);
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_operating_mode(gconstpointer opaque)
{
    const char *model = opaque;
    bool external = !strcmp(model, "att-paradyne-3740");
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-operating-mode", model);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATEQV1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "&Q5\r\n");

    assert_response_contains(modem_command(&fe, &out, "AT&M0\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Q0\r\n");
    assert_response_contains(reply, "\\N1 ");
    assert_response_contains(modem_command(&fe, &out, "AT\\N\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Q6\r\n");
    assert_response_contains(reply, "\\N0 ");
    assert_response_contains(modem_command(&fe, &out, "AT&Q5\\N2\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Q5\r\n");
    assert_response_contains(reply, "\\N2 ");
    assert_response_contains(modem_command(&fe, &out, "AT&Q5\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\N2 ");

    for (unsigned i = 1; i <= 3; i++) {
        g_autofree char *m = g_strdup_printf("AT&M%u\r", i);
        g_autofree char *q = g_strdup_printf("AT&Q%u\r", i);
        g_autofree char *setting = g_strdup_printf("&Q%u\r\n", i);

        g_assert_cmpstr(modem_command(&fe, &out, m), ==,
                        external ? "\r\nOK\r\n" : "\r\nERROR\r\n");
        g_assert_cmpstr(modem_command(&fe, &out, q), ==,
                        external ? "\r\nOK\r\n" : "\r\nERROR\r\n");
        reply = modem_command(&fe, &out, "AT&V\r");
        if (external) {
            assert_response_contains(reply, setting);
            assert_response_contains(reply, "REQUESTED DTE MODE: SYNCHRONOUS");
            g_assert_null(strstr(reply, "MNP5 ELIGIBLE"));
            g_assert_cmpstr(modem_command(&fe, &out, "ATD0\r"), ==,
                            "\r\nNO CARRIER\r\n");
        } else {
            assert_response_contains(reply, "&Q5\r\n");
        }
    }
    assert_response_contains(modem_command(&fe, &out, "AT&Q4\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&M5\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&Q7\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\N8\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             external ? "&Q3\r\n" : "&Q5\r\n");

    assert_response_contains(modem_command(&fe, &out, "AT&Q0&W0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&Q6&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "&Q5\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "&Q0\r\n");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "&Q6\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\N7\\Q3\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Q5\r\n");
    assert_response_contains(reply, "\\N7 \\Q3");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_help(gconstpointer opaque)
{
    const char *model = opaque;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-dataport-help", model);
    g_autofree char *help = NULL;
    g_autofree char *profile = NULL;

    modem_frontend_init(&fe, &out, chr);
    g_assert_cmpstr(modem_command(&fe, &out, "ATEQV1\r"), ==, "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATH\r"), ==, "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT H\r"), ==, "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "ATH0\r"), ==, "\r\nOK\r\n");
    profile = g_strdup(modem_command(&fe, &out, "AT&V\r"));
    help = g_strdup(modem_command(&fe, &out, "AT%H\r"));
    assert_response_contains(help, model);
    assert_response_contains(help, "QEMU command help");
    assert_response_contains(help, "\\A0-3");
    assert_response_contains(help, "&K0/3/4");
    g_assert_true(g_str_has_suffix(help, "\r\nOK\r\n"));
    g_assert_cmpstr(modem_command(&fe, &out, "AT %H\r"), ==, help);
    g_assert_cmpstr(modem_command(&fe, &out, "at %h\r"), ==, help);
    g_assert_cmpstr(modem_command(&fe, &out, "AT%H0\r"), ==,
                    "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT&V\r"), ==, profile);
    if (!strcmp(model, "att-paradyne-3740")) {
        assert_response_contains(help, "%M/%BL");
    } else {
        g_assert_null(strstr(help, "%M/%BL"));
    }
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_lapm_frame_config(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-lapm-frame", opaque);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATEQV1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\A3 ");

    for (unsigned i = 0; i <= 3; i++) {
        g_autofree char *command = g_strdup_printf("AT\\A%u\r", i);
        g_autofree char *setting = g_strdup_printf("\\A%u ", i);

        g_assert_cmpstr(modem_command(&fe, &out, command), ==, "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                                 setting);
    }
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\A4\r"), ==, "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\A999999999999999999999\r"),
                    ==, "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\A3 ");

    /* The hardware table combines frame selection with compression. */
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\A0%C1&W0\r"), ==,
                    "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\A2%C0&W1&Y1\r"), ==,
                    "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\A2 ");
    assert_response_contains(reply, "%C0");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\A3 ");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\A0 ");
    assert_response_contains(reply, "%C1");
    qemu_modem_hardware_reset(chr);
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\A2 ");
    assert_response_contains(reply, "%C0");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_aol_flow_control(gconstpointer opaque)
{
    static const char *const probe[] = {
        "AT\r", "AT\r", "ATH\r", "AT\r", "ATEQV1\r",
    };
    static const char *const rejected[] = {
        "ATK3\r", "AT&K1\r", "AT&K2\r", "AT&K5\r",
        "AT&K6\r", "AT&K999999999999999999999\r",
    };
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-aol-flow-control", opaque);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    for (unsigned i = 0; i < ARRAY_SIZE(probe); i++) {
        assert_response_contains(modem_command(&fe, &out, probe[i]),
                                 "\r\nOK\r\n");
    }
    g_assert_cmpstr(modem_command(&fe, &out, "AT\r"), ==, "\r\nOK\r\n");

    /* Start from a different setting to detect an accepted no-op. */
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\Q0\\K2\r"), ==,
                    "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT&K3\r"), ==, "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\Q3 ");
    assert_response_contains(reply, "\\K2");

    for (unsigned i = 0; i < ARRAY_SIZE(rejected); i++) {
        g_assert_cmpstr(modem_command(&fe, &out, rejected[i]), ==,
                        "\r\nERROR\r\n");
        reply = modem_command(&fe, &out, "AT&V\r");
        assert_response_contains(reply, "\\Q3 ");
        assert_response_contains(reply, "\\K2");
    }
    assert_response_contains(modem_command(&fe, &out, "AT&K3&W0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\X1&K4&W1&Y1\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\Q1 ");
    assert_response_contains(reply, "\\X0");
    assert_response_contains(modem_command(&fe, &out, "AT&K\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\Q0 ");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\Q3 ");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\Q1 ");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_packard_bell_init(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-packard-bell-init", opaque);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    /* Cross-OEM command compatibility, not Packard Bell identification. */
    assert_response_contains(modem_command(&fe, &out, "AT\\Q0\\N0\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&F&C1&D2 \\N3 \\Q3\r");
    assert_response_contains(reply, "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\N3 \\Q3 ");
    assert_response_contains(reply, "&C1 &D2");
    assert_response_contains(reply, "&Q5\r\n");

    /* GVC-listed Packard Bell setup uses a different reliability policy. */
    reply = modem_command(&fe, &out, "AT&FX3&K0\\N6%C0S0=1E0V0&W\r");
    assert_response_contains(reply, "\r\n0\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATV1\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\N6 \\Q0 ");
    assert_response_contains(reply, "%C0\r\n");
    assert_response_contains(reply, "S00:001");
    assert_response_contains(modem_command(&fe, &out, "AT&K3%C1S0=0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ0\r"),
                             "\r\n0\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATV1\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\N6 \\Q0 ");
    assert_response_contains(reply, "%C0\r\n");
    assert_response_contains(reply, "S00:001");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_ibm_init(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-ibm-init", opaque);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\G0 \\T0");
    /* IBM Aptiva 14.4 initialization, not an IBM firmware identity. */
    assert_response_contains(modem_command(&fe, &out,
        "AT&D2&C1X4V1Q0S7=70\\G0\\N3\\Q3\\J0\r"),
        "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out,
                                          "AT\\G1\\T255S30=7\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\G2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\T256\r"),
                             "\r\nERROR\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\G1 \\T255");
    assert_response_contains(reply, "\\Q3 ");
    assert_response_contains(reply, "S30:007");
    assert_response_contains(modem_command(&fe, &out, "AT&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\G0 \\T0");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\G1 \\T255");
    assert_response_contains(modem_command(&fe, &out, "AT\\G\\T\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "\\G0 \\T0");
    assert_response_contains(reply, "\\Q3 ");
    assert_response_contains(reply, "S30:007");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\G1 \\T255");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_rate_policy(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-dataport-rate-policy", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\J0 S76:000 S78:000");
    assert_response_contains(modem_command(&fe, &out,
                                          "AT\\J1S76=1S78=1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\J2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS76=2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS78=255\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\J1 S76:001 S78:001");
    assert_response_contains(modem_command(&fe, &out, "AT&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\J0 S76:000 S78:000");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\J1 S76:001 S78:001");
    assert_response_contains(modem_command(&fe, &out, "AT\\J\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\J0 S76:001 S78:001");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\J1 S76:001 S78:001");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_reliability_config(gconstpointer opaque)
{
    const char *model = opaque;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-reliability-config", model);

    modem_frontend_init(&fe, &out, chr);

    /* Initial AOL 4.0 probe reported by the user. */
    static const char *const probe[] = {
        "AT\r", "AT\r", "ATH\r", "AT\r", "ATEQV1\r",
    };
    for (unsigned i = 0; i < ARRAY_SIZE(probe); i++) {
        assert_response_contains(modem_command(&fe, &out, probe[i]),
                                 "\r\nOK\r\n");
    }
    g_assert_cmpstr(modem_command(&fe, &out, "AT\r"), ==, "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C0 %A19");
    assert_response_contains(out.buf,
                             "FALLBACK CHARACTER: CONFIGURED");
    for (unsigned i = 0; i <= 127; i++) {
        g_autofree char *command = g_strdup_printf("AT%%A%u\r", i);
        g_autofree char *setting = g_strdup_printf("%%A%u\r\n", i);

        g_assert_cmpstr(modem_command(&fe, &out, command), ==, "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"), setting);
        assert_response_contains(out.buf, i ?
                                 "FALLBACK CHARACTER: CONFIGURED" :
                                 "FALLBACK CHARACTER: DISABLED");
    }
    g_assert_cmpstr(modem_command(&fe, &out, "AT%A999999999999999999999\r"),
                    ==, "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "%A127\r\n");

    for (unsigned i = 0; i <= 7; i++) {
        g_autofree char *command = g_strdup_printf("AT\\N%u\r", i);
        g_autofree char *setting = g_strdup_printf("\\N%u ", i);

        g_assert_cmpstr(modem_command(&fe, &out, command), ==,
                        "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                                 setting);
    }
    for (unsigned i = 0; i <= 2; i++) {
        g_autofree char *command = g_strdup_printf("AT\\C%u\r", i);
        g_autofree char *setting = g_strdup_printf("\\C%u ", i);

        g_assert_cmpstr(modem_command(&fe, &out, command), ==,
                        "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                                 setting);
    }
    g_assert_cmpstr(modem_command(&fe, &out, "AT%A127\r"), ==,
                    "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\C3\r"), ==,
                    "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT%A128\r"), ==,
                    "\r\nERROR\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT\\N8\r"), ==,
                    "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C2 %A127");
    assert_response_contains(modem_command(&fe, &out, "AT\\C%A\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C0 %A0");

    assert_response_contains(modem_command(&fe, &out, "AT\\C1%A20&W0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\C2%A0&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C0 %A19");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C1 %A20");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C2 %A0");
    modem_frontend_cleanup(&fe, chr);
}

static void test_mnp5_rank_codes(void)
{
    static const struct {
        unsigned rank;
        uint16_t code;
        unsigned bits;
    } vectors[] = {
        { 0, 0x0, 4 }, { 3, 0x3, 4 }, { 4, 0x8, 5 },
        { 7, 0xb, 5 }, { 8, 0x18, 6 }, { 22, 0x46, 7 },
        { 55, 0xb7, 8 }, { 65, 0x181, 9 }, { 127, 0x1bf, 9 },
        { 128, 0x380, 10 }, { 254, 0x3fe, 10 },
        { 255, 0x7fe, 11 }, { MODEM_MNP5_FLUSH, 0x7ff, 11 },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(vectors); i++) {
        uint16_t code = 0;
        unsigned rank = UINT_MAX;

        g_assert_cmpuint(modem_mnp5_rank_encode(vectors[i].rank, &code),
                         ==, vectors[i].bits);
        g_assert_cmpuint(code, ==, vectors[i].code);
        g_assert_true(modem_mnp5_rank_decode(code, vectors[i].bits, &rank));
        g_assert_cmpuint(rank, ==, vectors[i].rank);
    }

    for (unsigned i = 0; i <= MODEM_MNP5_FLUSH; i++) {
        uint16_t code = 0;
        unsigned rank = UINT_MAX;
        unsigned length = modem_mnp5_rank_encode(i, &code);

        g_assert_true(modem_mnp5_rank_decode(code, length, &rank));
        g_assert_cmpuint(rank, ==, i);
        for (unsigned j = 0; j < length; j++) {
            g_assert_false(modem_mnp5_rank_decode(code >> (length - j),
                                                 j, &rank));
            g_assert_cmpuint(rank, ==, i);
        }
    }
    uint16_t code = 123;
    unsigned rank = 999;

    g_assert_cmpuint(modem_mnp5_rank_encode(257, &code), ==, 0);
    g_assert_cmpuint(code, ==, 123);
    g_assert_false(modem_mnp5_rank_decode(0x3ff, 10, &rank));
    g_assert_false(modem_mnp5_rank_decode(0x7fd, 11, &rank));
    g_assert_false(modem_mnp5_rank_decode(0x10, 4, &rank));
    g_assert_cmpuint(rank, ==, 999);
}

static void test_dataport_mnp5_config(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-mnp5-config", opaque);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out,
                             "ATE0Q0V1\\N2%C1&W0\r"), "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "REQUESTED LINK: MNP ONLY");
    assert_response_contains(reply, "MNP5 ELIGIBLE");
    assert_response_contains(modem_command(&fe, &out,
                             "AT\\N3%C0&W1&Y1\r"), "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "MNP WITH NORMAL FALLBACK");
    assert_response_contains(reply, "REQUESTED COMPRESSION: DISABLED");
    assert_response_contains(modem_command(&fe, &out, "AT%C3\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED COMPRESSION: DISABLED");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "MNP5 ELIGIBLE");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED COMPRESSION: DISABLED");
    assert_response_contains(modem_command(&fe, &out, "AT\\N4%C1\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    g_assert_null(strstr(reply, "MNP5 ELIGIBLE"));
    assert_response_contains(reply, "REQUESTED LINK: V.42 ONLY");
    assert_response_contains(reply, "V.42bis ELIGIBLE");
    assert_response_contains(modem_command(&fe, &out, "AT\\N5%C0\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "V.42 WITH NORMAL FALLBACK");
    assert_response_contains(reply, "REQUESTED COMPRESSION: DISABLED");
    g_assert_null(strstr(reply, "V.42bis ELIGIBLE"));
    assert_response_contains(modem_command(&fe, &out, "AT\\N0%C1\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    g_assert_null(strstr(reply, "V.42bis ELIGIBLE"));
    modem_frontend_cleanup(&fe, chr);
}

static void test_v21_signals(void)
{
    const unsigned frequencies[2][2] = { { 1180, 980 }, { 1850, 1650 } };
    const bool bits[] = { 1, 0, 1, 1, 0, 0, 1 };
    int16_t samples[MODEM_V21_SAMPLES_PER_BIT];

    for (unsigned ch = 0; ch < 2; ch++) {
        ModemV21Tx tx;
        double phase = 0;

        modem_v21_tx_init(&tx, ch);
        for (unsigned b = 0; b < ARRAY_SIZE(bits); b++) {
            double step = 2 * M_PI * frequencies[ch][bits[b]] / 9600;

            modem_v21_tx_bit(&tx, bits[b], samples);
            for (unsigned i = 0; i < ARRAY_SIZE(samples); i++) {
                /* Independent reference waveform including phase continuity. */
                int expected = lrint(12000 * sin(phase));

                g_assert_cmpint(abs(samples[i] - expected), <=, 1);
                phase += step;
            }
            g_assert_cmpint(modem_v21_rx_bit(ch, samples), ==, bits[b]);
        }
        for (unsigned bit = 0; bit < 2; bit++) {
            for (unsigned shift = 0; shift < 8; shift++) {
                for (unsigned i = 0; i < ARRAY_SIZE(samples); i++) {
                    samples[i] = lrint(8000 * sin(shift * M_PI / 4 +
                        2 * M_PI * frequencies[ch][bit] * i / 9600));
                }
                g_assert_cmpint(modem_v21_rx_bit(ch, samples), ==, bit);
            }
        }
        memset(samples, 0, sizeof(samples));
        g_assert_cmpint(modem_v21_rx_bit(ch, samples), ==, -1);
    }
}

static void test_dataport_v21_selection(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-v21-selection", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATB0%B300&W0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED MODULATION: V.21");
    assert_response_contains(modem_command(&fe, &out, "ATB2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED MODULATION: V.21");
    assert_response_contains(modem_command(&fe, &out, "ATB1&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED MODULATION: BELL 103");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED MODULATION: V.21");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "REQUESTED MODULATION: BELL 103");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_break_config(gconstpointer opaque)
{
    const char *model = opaque;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-break-config", model);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0Q0V1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K5");

    for (unsigned i = 0; i <= 5; i++) {
        g_autofree char *command = g_strdup_printf("AT\\K%u\r", i);
        g_autofree char *setting = g_strdup_printf("\\K%u", i);

        g_assert_cmpstr(modem_command(&fe, &out, command), ==,
                        "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                                 setting);
    }
    assert_response_contains(modem_command(&fe, &out, "AT\\K6\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out,
                             "AT\\K999999999999999999999\r"), "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K5");

    /* Bare \K selects zero, while &K remains a distinct command. */
    assert_response_contains(modem_command(&fe, &out, "AT\\K\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&K3\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K0");

    assert_response_contains(modem_command(&fe, &out, "AT\\K2&W0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\K4&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K5");
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K2");
    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K4");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K4");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_3740_break_send(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-break-send", "att-paradyne-3740");
    const char *const valid[] = {
        "AT\\B\r", "AT\\B1\r", "AT\\B3\r", "AT\\B25\r",
    };
    const char *const invalid[] = {
        "AT\\B0\r", "AT\\B26\r", "AT\\B999999999999999999999\r",
    };

    modem_frontend_init(&fe, &out, chr);
    modem_command(&fe, &out, "ATE0Q0V1\r");
    for (unsigned i = 0; i < ARRAY_SIZE(valid); i++) {
        g_assert_cmpstr(modem_command(&fe, &out, valid[i]), ==,
                        "\r\nNO CARRIER\r\n");
    }
    for (unsigned i = 0; i < ARRAY_SIZE(invalid); i++) {
        g_assert_cmpstr(modem_command(&fe, &out, invalid[i]), ==,
                        "\r\nERROR\r\n");
    }
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\K5");
    g_assert_cmpstr(modem_command(&fe, &out, "AT\r"), ==, "\r\nOK\r\n");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_stored_profiles(gconstpointer opaque)
{
    const char *model = opaque;
    bool v34 = !strcmp(model, "att-paradyne-3740");
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-stored-profiles", model);
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out,
                             "AT&FX3\\Q0\\N7%C0S0=1E0V0&W\r"),
                             "\r\n0\r\n");
    assert_response_contains(modem_command(&fe, &out,
                             "ATV1&C0&D0\\D0\\A1\\X1S7=60&W1\r"),
                             "\r\nOK\r\n");
    if (v34) {
        assert_response_contains(modem_command(&fe, &out,
                                 "AT%M2%BL14400S76=1S78=1&W1\r"),
                                 "\r\nOK\r\n");
    }
    assert_response_contains(modem_command(&fe, &out, "AT&Y1&F\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Y1");
    assert_response_contains(reply, "&C1 &D2 %C1");
    assert_response_contains(reply, "S00:000 S07:050");

    /* Z without an argument recalls 0, not the power-up selection. */
    assert_response_contains(modem_command(&fe, &out, "ATZ\r"), "\r\n0\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "E0 Q0 V0 X3");
    assert_response_contains(reply, "\\N7 \\Q0");
    assert_response_contains(reply, "S00:001 S07:050");
    assert_response_contains(reply, "&Y1");

    assert_response_contains(modem_command(&fe, &out, "ATZ1\r"), "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&C0 &D0 %C0");
    assert_response_contains(reply, "\\D0 \\A1 \\X1");
    assert_response_contains(reply, "S00:001 S07:060");
    if (v34) {
        assert_response_contains(reply, "%M2 %BL14400 S76:001 S78:001");
    }
    assert_response_contains(modem_command(&fe, &out, "AT&W2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&Y2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATZ2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    qemu_modem_hardware_reset(chr);
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Y1");
    assert_response_contains(reply, "&C0 &D0 %C0");
    assert_response_contains(reply, "S00:001 S07:060");

    assert_response_contains(modem_command(&fe, &out, "AT&Y\r"),
                             "\r\nOK\r\n");
    qemu_modem_hardware_reset(chr);
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&Y0");
    assert_response_contains(reply, "E0 Q0 V0 X3");
    assert_response_contains(reply, "S00:001 S07:050");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_3740_modulation(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-dataport-modulation", "att-paradyne-3740");
    const char *reply;

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "%M0 %B28800 S76:000 S78:000");
    assert_response_contains(modem_command(&fe, &out, "AT%M2%B14400\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "VFC CONFIGURED RATE:ELIGIBLE");
    assert_response_contains(modem_command(&fe, &out, "AT%BL14400\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "%M2 %BL14400");
    assert_response_contains(reply, "VFC CONFIGURED RATE:NOT ELIGIBLE");
    assert_response_contains(modem_command(&fe, &out, "AT%BL16800\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "%M2 %BL14400");
    assert_response_contains(modem_command(&fe, &out, "AT%B12000\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "VFC CONFIGURED RATE:NOT ELIGIBLE");
    assert_response_contains(modem_command(&fe, &out, "AT%M1%B28800\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "VFC CONFIGURED RATE:NOT ELIGIBLE");
    assert_response_contains(modem_command(&fe, &out, "ATS76=1S78=1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS78=2\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "S76:001 S78:001");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "%M0 %B28800 S76:000 S78:000");
    assert_response_contains(reply, "VFC CONFIGURED RATE:ELIGIBLE");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_3740_fax_discovery(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-dataport-fax", "att-paradyne-3740");
    int lines = 0;

    modem_frontend_init(&fe, &out, chr);
    modem_command(&fe, &out, "ATE0\r");
    g_assert_cmpstr(modem_command(&fe, &out, "AT+FCLASS=?\r"), ==,
                    "\r\n0,1,2\r\n\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS=1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FTM=?\r"),
                             "24,48,72,73,74,96,97,98,121,122,145,146");
    assert_response_contains(modem_command(&fe, &out, "AT+FRH=?\r"),
                             "3,24,48,72,73,74,96,97,98,121,122,145,146");
    assert_response_contains(modem_command(&fe, &out, "AT+FTM=146\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS=2.0\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS?\r"),
                             "\r\n1\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS=2\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FMFR?\r"),
                             "AT&T Paradyne");
    assert_response_contains(modem_command(&fe, &out, "AT+FMDL?\r"),
                             "DataPort Express 3740");
    assert_response_contains(modem_command(&fe, &out, "AT+FDCC=?\r"),
                             "(0-5)");
    assert_response_contains(modem_command(&fe, &out, "AT+FDCC?\r"),
                             "0,5,0,2,0,0,0,0");
    assert_response_contains(modem_command(&fe, &out, "AT+FDCC=0,3\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FDCC=1,6\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FDCC?\r"),
                             "0,3,0,2,0,0,0,0");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "DCE:28800");
    assert_response_contains(modem_command(&fe, &out, "ATD0\r"),
                             "NO DIALTONE");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &lines), ==, 0);
    g_assert_false(lines & CHR_TIOCM_CAR);
    assert_response_contains(modem_command(&fe, &out, "AT+FDT\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT+FCLASS?\r"),
                             "\r\n0\r\n");
    modem_command(&fe, &out, "AT+FCLASS=2\r");
    assert_response_contains(modem_command(&fe, &out, "AT+FDCC?\r"),
                             "0,5,0,2,0,0,0,0");
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_xon_xoff_config(gconstpointer opaque)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-xon-config", opaque);

    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\X0");
    assert_response_contains(modem_command(&fe, &out, "AT\\Q1\\X1X4\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\X1");
    assert_response_contains(modem_command(&fe, &out, "AT\\X7\r"),
                             "\r\nERROR\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\X1");
    assert_response_contains(modem_command(&fe, &out, "AT\\X0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\X0");
    modem_command(&fe, &out, "AT\\X1\r");
    modem_command(&fe, &out, "AT&F\r");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"), "\\X0");
    modem_frontend_cleanup(&fe, chr);
}

static void modem_test_wait_output(ModemOutput *out, const char *expected)
{
    int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

    while (!strstr(out->buf, expected) &&
           g_get_monotonic_time() < deadline) {
        main_loop_wait(true);
        g_usleep(1000);
    }
    assert_response_contains(out->buf, expected);
}

static void modem_test_expect_peer(QIOChannel *peer, const char *expected)
{
    uint8_t buf[8];
    size_t len = strlen(expected);
    size_t received = 0;
    int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

    g_assert_cmpuint(len, <=, sizeof(buf));
    while (received < len && g_get_monotonic_time() < deadline) {
        ssize_t ret = qio_channel_read(peer, buf + received,
                                       len - received, &error_abort);
        if (ret == QIO_CHANNEL_ERR_BLOCK) {
            main_loop_wait(true);
            g_usleep(1000);
        } else {
            g_assert_cmpint(ret, >, 0);
            received += ret;
        }
    }
    g_assert_cmpuint(received, ==, len);
    g_assert_cmpmem(buf, received, expected, len);
}

/*
 * NT RAS disables the escape character in its sample MODEM.INF.
 * A TCP peer checks the actual data bytes, not just the S2 readback.
 */
static void test_dataport_nt_escape(gconstpointer opaque)
{
    char host[] = "127.0.0.1";
    char port[] = "0";
    SocketAddress address = {
        .type = SOCKET_ADDRESS_TYPE_INET,
        .u.inet = { .host = host, .port = port },
    };
    QIOChannelSocket *listener = qio_channel_socket_new();
    QIOChannel *peer;
    SocketAddress *bound;
    Error *err = NULL;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr;
    int lines = CHR_TIOCM_DTR | CHR_TIOCM_RTS;

    if (qio_channel_socket_listen_sync(listener, &address, 1, &err) < 0) {
        g_test_skip(error_get_pretty(err));
        error_free(err);
        object_unref(OBJECT(listener));
        return;
    }
    bound = qio_channel_socket_get_local_address(listener, &error_abort);
    chr = modem_new_with_port("modem-nt-escape", opaque,
                              bound->u.inet.port);
    qapi_free_SocketAddress(bound);
    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATS2?\r"),
                             "\r\n043\r\n");
    assert_response_contains(modem_command(&fe, &out,
        "AT&F&C1&D2 V1 S0=0 S2=128 S7=55 W0 S95=44\r"),
        "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATE0&W1&Y1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS2=43\r"),
                             "\r\nOK\r\n");
    qemu_modem_hardware_reset(chr);
    assert_response_contains(modem_command(&fe, &out, "ATS2?\r"),
                             "\r\n128\r\n");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    modem_command(&fe, &out, "ATD0\r");
    modem_test_wait_output(&out, "CONNECT");
    peer = QIO_CHANNEL(qio_channel_socket_accept(listener, &error_abort));
    g_assert_true(qio_channel_set_blocking(peer, false, &error_abort));
    g_assert_cmpstr(modem_command(&fe, &out, "+++AT"), ==, "");
    modem_test_expect_peer(peer, "+++AT");

    /* With escape disabled, DTR still disconnects the call. */
    lines = CHR_TIOCM_RTS;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    object_unref(OBJECT(peer));
    assert_response_contains(modem_command(&fe, &out, "ATS2=42\r"),
                             "\r\nOK\r\n");
    lines |= CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    modem_command(&fe, &out, "ATD0\r");
    modem_test_wait_output(&out, "CONNECT");
    peer = QIO_CHANNEL(qio_channel_socket_accept(listener, &error_abort));
    g_assert_true(qio_channel_set_blocking(peer, false, &error_abort));
    g_assert_cmpstr(modem_command(&fe, &out, "+++"), ==, "");
    modem_test_expect_peer(peer, "+++");
    g_assert_cmpstr(modem_command(&fe, &out, "**"), ==, "");
    g_assert_cmpstr(modem_command(&fe, &out, "x"), ==, "");
    modem_test_expect_peer(peer, "**x");
    g_assert_cmpstr(modem_command(&fe, &out, "*"), ==, "");
    assert_response_contains(modem_command(&fe, &out, "**"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATH&F\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATS2?\r"),
                             "\r\n043\r\n");
    modem_frontend_cleanup(&fe, chr);
    object_unref(OBJECT(peer));
    object_unref(OBJECT(listener));
}

/*
 * Apple's MacPPP documentation gives this initialization string for
 * the related 14.4 kbit/s DataPort. Exercise it on both Express profiles.
 */
static void test_dataport_macppp_init(gconstpointer opaque)
{
    const char *model = opaque;
    char host[] = "127.0.0.1";
    char port[] = "0";
    SocketAddress address = {
        .type = SOCKET_ADDRESS_TYPE_INET,
        .u.inet = { .host = host, .port = port },
    };
    QIOChannelSocket *listener = qio_channel_socket_new();
    QIOChannel *peer;
    SocketAddress *bound;
    Error *err = NULL;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr;
    const char *reply;
    int lines = CHR_TIOCM_DTR | CHR_TIOCM_RTS;
    int status;

    if (qio_channel_socket_listen_sync(listener, &address, 1, &err) < 0) {
        g_test_skip(error_get_pretty(err));
        error_free(err);
        object_unref(OBJECT(listener));
        return;
    }
    bound = qio_channel_socket_get_local_address(listener, &error_abort);
    chr = modem_new_with_port("modem-macppp", model, bound->u.inet.port);
    qapi_free_SocketAddress(bound);
    modem_frontend_init(&fe, &out, chr);

    /* Start with contrasting settings so initialization must change them. */
    assert_response_contains(modem_command(&fe, &out, "AT\\N0%C0&C0&D2\\Q0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT\\N7%C1&C1&D0\\Q3\r"),
                             "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "&C1 &D0 %C1");
    assert_response_contains(reply, "\\N7 \\Q3");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &status), ==, 0);
    g_assert_false(status & CHR_TIOCM_CAR);

    modem_command(&fe, &out, "ATD0\r");
    modem_test_wait_output(&out, "CONNECT");
    peer = QIO_CHANNEL(qio_channel_socket_accept(listener, &error_abort));
    g_assert_true(qio_channel_set_blocking(peer, false, &error_abort));
    object_unref(OBJECT(listener));

    /* DTR may change independently of RTS on the computer interface. */
    lines &= ~CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &status), ==, 0);
    g_assert_true(status & CHR_TIOCM_CAR);
    out.len = 0;
    out.buf[0] = '\0';
    g_assert_cmpint(qio_channel_write(peer, "mac", 3, &error_abort), ==, 3);
    modem_test_wait_output(&out, "mac");

    /* Restore DTR before sending commands: CTS may follow DTR. */
    lines |= CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "+++"), "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATH\r"), "\r\nOK\r\n");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &status), ==, 0);
    g_assert_false(status & CHR_TIOCM_CAR);
    modem_frontend_cleanup(&fe, chr);
    object_unref(OBJECT(peer));
}

/*
 * User-observed AOL 4.0 setup, not the older PCX/RPI initialization.
 * TCP is only a data transport: fallback bytes must not be consumed.
 */
static void test_dataport_aol_setup(gconstpointer opaque)
{
    const char *dial = opaque;
    char host[] = "127.0.0.1";
    char port[] = "0";
    SocketAddress address = {
        .type = SOCKET_ADDRESS_TYPE_INET,
        .u.inet = { .host = host, .port = port },
    };
    QIOChannelSocket *listener = qio_channel_socket_new();
    QIOChannel *peer;
    SocketAddress *bound;
    Error *err = NULL;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr;
    const char *reply;
    int lines = CHR_TIOCM_DTR | CHR_TIOCM_RTS;
    int status;
    static const char payload[] = "\x13\x14\x7f" "end";

    if (qio_channel_socket_listen_sync(listener, &address, 1, &err) < 0) {
        g_test_skip(error_get_pretty(err));
        error_free(err);
        object_unref(OBJECT(listener));
        return;
    }
    bound = qio_channel_socket_get_local_address(listener, &error_abort);
    chr = modem_new_with_port("modem-aol-setup", "att-paradyne-3740",
                              bound->u.inet.port);
    qapi_free_SocketAddress(bound);
    modem_frontend_init(&fe, &out, chr);
    assert_response_contains(modem_command(&fe, &out, "ATE0Q0V1\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&D2X0\\C2%A20\r"),
                             "\r\nOK\r\n");
    g_assert_cmpstr(modem_command(&fe, &out, "AT&F&D0X4\r"), ==,
                    "\r\nOK\r\n");
    reply = modem_command(&fe, &out, "AT&V\r");
    assert_response_contains(reply, "E1 Q0 V1 X4");
    assert_response_contains(reply, "&C1 &D0 %C1");
    assert_response_contains(reply, "\\C0 %A19");
    assert_response_contains(reply, "\\D1");
    assert_response_contains(modem_command(&fe, &out, "ATE0\\C2%A19\r"),
                             "\r\nOK\r\n");
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    /* Dial text selects the configured loopback transport, not a PSTN call. */
    modem_command(&fe, &out, dial);
    modem_test_wait_output(&out, "CONNECT");
    peer = QIO_CHANNEL(qio_channel_socket_accept(listener, &error_abort));
    object_unref(OBJECT(listener));

    lines &= ~CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &status), ==, 0);
    g_assert_true(status & CHR_TIOCM_CAR);
    g_assert_false(status & CHR_TIOCM_CTS);

    /* In established data mode none of these ASCII values is a fallback. */
    out.len = 0;
    out.buf[0] = '\0';
    g_assert_cmpint(qio_channel_write(peer, payload, sizeof(payload) - 1,
                                      &error_abort), ==, sizeof(payload) - 1);
    modem_test_wait_output(&out, "end");
    g_assert_cmpmem(out.buf, out.len, payload, sizeof(payload) - 1);

    lines |= CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "+++"), "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "\\C2 %A19");
    assert_response_contains(modem_command(&fe, &out, "AT%A0\r"),
                             "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                             "FALLBACK CHARACTER: DISABLED");
    assert_response_contains(modem_command(&fe, &out, "ATO\r"), "CONNECT");
    out.len = 0;
    out.buf[0] = '\0';
    g_assert_cmpint(qio_channel_write(peer, payload, sizeof(payload) - 1,
                                      &error_abort), ==, sizeof(payload) - 1);
    modem_test_wait_output(&out, "end");
    g_assert_cmpmem(out.buf, out.len, payload, sizeof(payload) - 1);
    assert_response_contains(modem_command(&fe, &out, "+++"), "\r\nOK\r\n");
    assert_response_contains(modem_command(&fe, &out, "ATH\r"), "\r\nOK\r\n");
    modem_frontend_cleanup(&fe, chr);
    object_unref(OBJECT(peer));
}

/*
 * WorldNet-era Windows DUN used PPP. A local TCP peer checks transparent
 * serial transport of an RFC 1662 LCP frame, not ISP authentication.
 */
static void test_dataport_worldnet_ppp(void)
{
    char host[] = "127.0.0.1";
    char port[] = "0";
    SocketAddress address = {
        .type = SOCKET_ADDRESS_TYPE_INET,
        .u.inet = { .host = host, .port = port },
    };
    QIOChannelSocket *listener = qio_channel_socket_new();
    QIOChannel *peer;
    SocketAddress *bound;
    Error *err = NULL;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr;
    int lines = CHR_TIOCM_DTR | CHR_TIOCM_RTS;
    int status;
    int64_t deadline;
    /* LCP Configure-Request, identifier 1, no options, escaped FCS frame. */
    static const uint8_t frame[] = {
        0x7e, 0xff, 0x7d, 0x23, 0xc0, 0x21, 0x7d, 0x21, 0x7d,
        0x21, 0x7d, 0x20, 0x7d, 0x24, 0xd1, 0xb5, 0x7e,
    };
    uint8_t received[sizeof(frame)];
    size_t count = 0;

    if (qio_channel_socket_listen_sync(listener, &address, 1, &err) < 0) {
        g_test_skip(error_get_pretty(err));
        error_free(err);
        object_unref(OBJECT(listener));
        return;
    }
    bound = qio_channel_socket_get_local_address(listener, &error_abort);
    chr = modem_new_with_port("modem-worldnet-ppp", "att-paradyne-3740",
                              bound->u.inet.port);
    qapi_free_SocketAddress(bound);
    modem_frontend_init(&fe, &out, chr);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, "ATE0&C1&D2\\Q3\r"),
                             "\r\nOK\r\n");
    modem_command(&fe, &out, "ATD0\r");
    modem_test_wait_output(&out, "CONNECT");
    peer = QIO_CHANNEL(qio_channel_socket_accept(listener, &error_abort));
    g_assert_true(qio_channel_set_blocking(peer, false, &error_abort));
    object_unref(OBJECT(listener));

    out.len = 0;
    out.buf[0] = '\0';
    g_assert_cmpint(qemu_chr_fe_write(&fe, frame, sizeof(frame)), ==,
                    sizeof(frame));
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (count < sizeof(received) && g_get_monotonic_time() < deadline) {
        ssize_t ret = qio_channel_read(peer, received + count,
                                       sizeof(received) - count, &error_abort);
        if (ret == QIO_CHANNEL_ERR_BLOCK) {
            main_loop_wait(true);
            g_usleep(1000);
        } else {
            g_assert_cmpint(ret, >, 0);
            count += ret;
        }
    }
    g_assert_cmpmem(received, count, frame, sizeof(frame));

    g_assert_cmpint(qio_channel_write(peer, (const char *)frame,
                                     sizeof(frame), &error_abort), ==,
                    sizeof(frame));
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (out.len < sizeof(frame) && g_get_monotonic_time() < deadline) {
        main_loop_wait(true);
        g_usleep(1000);
    }
    g_assert_cmpmem(out.buf, out.len, frame, sizeof(frame));

    lines &= ~CHR_TIOCM_DTR;
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_GET_TIOCM,
                                     &status), ==, 0);
    g_assert_false(status & CHR_TIOCM_CAR);
    modem_frontend_cleanup(&fe, chr);
    object_unref(OBJECT(peer));
}

static void test_dataport_xon_xoff_transport(gconstpointer opaque)
{
    int mode = GPOINTER_TO_INT(opaque);
    bool software = mode < 2;
    bool forward = mode != 0;
    bool rts_test = mode == 3;
    char host[] = "127.0.0.1";
    char port[] = "0";
    SocketAddress address = {
        .type = SOCKET_ADDRESS_TYPE_INET,
        .u.inet = { .host = host, .port = port },
    };
    QIOChannelSocket *listener = qio_channel_socket_new();
    QIOChannel *peer;
    SocketAddress *bound;
    Error *err = NULL;
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr;
    int lines = CHR_TIOCM_DTR | CHR_TIOCM_RTS;
    int64_t deadline;

    if (qio_channel_socket_listen_sync(listener, &address, 1, &err) < 0) {
        g_test_skip(error_get_pretty(err));
        error_free(err);
        object_unref(OBJECT(listener));
        return;
    }
    bound = qio_channel_socket_get_local_address(listener, &error_abort);
    chr = modem_new_with_port("modem-xon-transport", "att-paradyne-3740",
                              bound->u.inet.port);
    qapi_free_SocketAddress(bound);
    modem_frontend_init(&fe, &out, chr);
    if (rts_test) {
        qemu_modem_command_log_set_enabled(true);
        lines &= ~CHR_TIOCM_RTS;
    }
    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    assert_response_contains(modem_command(&fe, &out, software ?
                             (forward ? "AT\\Q1\\X1\r" : "AT&K4\r") :
                             (rts_test ? "AT\\Q0&K3\\X0\r" :
                                         "AT\\Q3\\X0\r")), "\r\nOK\r\n");
    modem_command(&fe, &out, "ATD0\r");
    modem_test_wait_output(&out, "CONNECT");
    peer = QIO_CHANNEL(qio_channel_socket_accept(listener, &error_abort));
    g_assert_true(qio_channel_set_blocking(peer, false, &error_abort));
    object_unref(OBJECT(listener));

    modem_command(&fe, &out, "\x13" "A");
    modem_test_expect_peer(peer, forward ? "\x13" "A" : "A");
    g_assert_cmpint(qio_channel_write(peer, "held", 4, &error_abort), ==, 4);
    if (software || rts_test) {
        /* Give the local read watch a chance to queue the paused bytes. */
        deadline = g_get_monotonic_time() + 50 * G_TIME_SPAN_MILLISECOND;
        while (g_get_monotonic_time() < deadline) {
            main_loop_wait(true);
            g_assert_cmpuint(out.len, ==, 0);
            g_usleep(1000);
        }
    } else {
        modem_test_wait_output(&out, "held");
    }

    if (rts_test) {
        /* AT replies must be delivered even with RTS low. */
        assert_response_contains(modem_command(&fe, &out, "+++"),
                                 "\r\nOK\r\n");
        g_assert_null(strstr(out.buf, "held"));
        assert_response_contains(modem_command(&fe, &out, "AT\r"),
                                 "\r\nOK\r\n");
        assert_response_contains(modem_command(&fe, &out, "AT %H\r"),
                                 "QEMU command help");
        g_assert_null(strstr(out.buf, "held"));
        assert_response_contains(modem_command(&fe, &out, "ATO\r"),
                                 "CONNECT");
        g_assert_null(strstr(out.buf, "held"));
        lines |= CHR_TIOCM_RTS;
        g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                         &lines), ==, 0);
        modem_test_wait_output(&out, "held");
    }
    modem_command(&fe, &out, "\x11" "B");
    modem_test_expect_peer(peer, forward ? "\x11" "B" : "B");
    if (software) {
        modem_test_wait_output(&out, "held");
    }

    modem_command(&fe, &out, "+++");
    assert_response_contains(modem_command(&fe, &out, "ATH\r"),
                             "\r\nOK\r\n");
    if (rts_test) {
        GPtrArray *snapshots = qemu_modem_indicator_snapshot();
        const ModemIndicatorSnapshot *snapshot =
            g_ptr_array_index(snapshots, 0);

        assert_response_contains(snapshot->command_log, "GUEST> ATD0\n");
        assert_response_contains(snapshot->command_log, "GUEST> +++\n");
        g_assert_null(strstr(snapshot->command_log, "held"));
        g_ptr_array_unref(snapshots);
        qemu_modem_command_log_set_enabled(false);
    }
    modem_frontend_cleanup(&fe, chr);
    object_unref(OBJECT(peer));
}

static void test_dataport_command_log(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-command-log", "att-paradyne-3740");
    GPtrArray *snapshots;
    ModemIndicatorSnapshot *snapshot;

    modem_frontend_init(&fe, &out, chr);
    qemu_modem_command_log_set_enabled(false);
    modem_command(&fe, &out, "ATI0\r");
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_null(snapshot->command_log);
    g_ptr_array_unref(snapshots);

    qemu_modem_command_log_set_enabled(true);
    modem_command(&fe, &out, "ATE0\r");
    modem_command(&fe, &out, "ATI0\r");
    modem_command(&fe, &out, "ATI8\r");
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    assert_response_contains(snapshot->command_log,
                             "GUEST> ATI0\nMODEM> 28800\nMODEM> OK\n");
    assert_response_contains(snapshot->command_log,
                             "GUEST> ATI8\nMODEM> ERROR\n");
    g_ptr_array_unref(snapshots);

    for (unsigned i = 0; i < 1000; i++) {
        modem_command(&fe, &out, "ATI0\r");
    }
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_cmpuint(strlen(snapshot->command_log), <=, 16 * 1024);
    g_assert_true(g_str_has_suffix(snapshot->command_log, "MODEM> OK\n"));
    g_ptr_array_unref(snapshots);

    qemu_modem_command_log_clear();
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_null(snapshot->command_log);
    g_ptr_array_unref(snapshots);
    modem_command(&fe, &out, "ATI0\r");
    qemu_modem_command_log_set_enabled(false);
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_null(snapshot->command_log);
    g_ptr_array_unref(snapshots);
    modem_frontend_cleanup(&fe, chr);
}

static void test_dataport_indicators(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-indicators", "att-paradyne-3740");
    Chardev *other = modem_new("modem-indicators-other", "hayes-accura-2400");
    GPtrArray *snapshots;
    ModemIndicatorSnapshot *snapshot;
    int lines = CHR_TIOCM_DTR;

    modem_frontend_init(&fe, &out, chr);
    snapshots = qemu_modem_indicator_snapshot();
    g_assert_cmpuint(snapshots->len, ==, 1);
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_cmpstr(snapshot->id, ==, "modem-indicators");
    g_assert_cmpuint(snapshot->active, ==, MODEM_LED_MR);
    g_assert_cmpuint(snapshot->supported &
                     (MODEM_LED_TST | MODEM_LED_HS | MODEM_LED_EC), ==, 0);
    g_ptr_array_unref(snapshots);

    g_assert_cmpint(qemu_chr_fe_ioctl(&fe, CHR_IOCTL_SERIAL_SET_TIOCM,
                                     &lines), ==, 0);
    modem_command(&fe, &out, "AT&C0\r");
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_cmpuint(snapshot->active, ==, MODEM_LED_MR | MODEM_LED_TR);
    g_assert_cmpuint(snapshot->rx_events, >, 0);
    g_assert_cmpuint(snapshot->tx_events, >, 0);
    g_ptr_array_unref(snapshots);

    qemu_modem_hardware_reset(chr);
    snapshots = qemu_modem_indicator_snapshot();
    snapshot = g_ptr_array_index(snapshots, 0);
    g_assert_cmpuint(snapshot->active, ==, MODEM_LED_MR);
    g_ptr_array_unref(snapshots);
    modem_frontend_cleanup(&fe, chr);
    object_unparent(OBJECT(other));
    snapshots = qemu_modem_indicator_snapshot();
    g_assert_cmpuint(snapshots->len, ==, 0);
    g_ptr_array_unref(snapshots);
}

static void test_modem_identity_isolation(void)
{
    static const struct {
        const char *model;
        const char *version;
        bool paradyne;
    } cases[] = {
        { "hayes-accura-2400", "QEMU Hayes modem V1.0", false },
        { "rockwell-voice-14400", "QEMU Rockwell-compatible voice modem",
          false },
        { "att-paradyne-dataport-3711", "QEMU DataPort Express 3711 profile",
          true },
        { "att-paradyne-3740", "QEMU DataPort Express 3740 profile", true },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
        ModemOutput out = { 0 };
        CharFrontend fe = { 0 };
        Chardev *chr = modem_new("modem-identity-isolation", cases[i].model);
        g_autofree char *expected = g_strdup_printf("\r\n%s\r\n\r\nOK\r\n",
                                                    cases[i].version);

        modem_frontend_init(&fe, &out, chr);
        assert_response_contains(modem_command(&fe, &out, "ATE0Q0V1\r"),
                                 "\r\nOK\r\n");
        g_assert_cmpstr(modem_command(&fe, &out, "AT%V\r"), ==, expected);
        if (i != 0) {
            for (unsigned j = 0; j <= 11; j++) {
                g_autofree char *command = g_strdup_printf("ATI%u\r", j);

                g_assert_null(strstr(modem_command(&fe, &out, command),
                                     "Hayes"));
            }
        }
        if (cases[i].paradyne) {
            assert_response_contains(modem_command(&fe, &out, "AT%C0\r"),
                                     "\r\nOK\r\n");
            assert_response_contains(modem_command(&fe, &out, "AT%C2\r"),
                                     "\r\nERROR\r\n");
            assert_response_contains(modem_command(&fe, &out, "AT&V\r"),
                                     "%C0");
            assert_response_contains(modem_command(&fe, &out, "AT%C1\r"),
                                     "\r\nOK\r\n");
        }
        modem_frontend_cleanup(&fe, chr);
    }
}

static void test_generic_modem_rejects_paradyne_controls(void)
{
    ModemOutput out = { 0 };
    CharFrontend fe = { 0 };
    Chardev *chr = modem_new("modem-generic-controls",
                             "hayes-accura-2400");
    const char *response;

    modem_frontend_init(&fe, &out, chr);
    response = modem_command(&fe, &out, "AT+FCLASS=2\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\X1\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\Q3\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\D1\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\A3\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%H\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\K5\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\B3\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT\\C1\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%A19\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%M0\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%B14400\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT%BL2400\r");
    assert_response_contains(response, "\r\nERROR\r\n");
    response = modem_command(&fe, &out, "AT&V\r");
    g_assert_null(strstr(response, "DCE:"));
    modem_frontend_cleanup(&fe, chr);
}

int main(int argc, char **argv)
{
    qemu_init_main_loop(&error_abort);
    socket_init();
    g_test_init(&argc, &argv, NULL);
    module_call_init(MODULE_INIT_QOM);
    qemu_add_opts(&qemu_chardev_opts);

    g_test_add_func("/modem/voice/data-model-rejects-voice",
                    test_data_model_rejects_voice);
    g_test_add_func("/modem/voice/class-and-reset",
                    test_voice_class_and_reset);
    g_test_add_func("/modem/voice/configuration",
                    test_voice_configuration);
    g_test_add_func("/modem/voice/transport-not-advertised",
                    test_voice_transport_is_not_advertised);
    g_test_add_func("/modem/hardware-reset", test_hardware_reset);
    g_test_add_func("/modem/paradyne/3711", test_paradyne_3711_profile);
    g_test_add_func("/modem/paradyne/3740", test_paradyne_3740_profile);
    g_test_add_func("/modem/paradyne/hayes-profiles", test_dataport_hayes_profiles);
    g_test_add_func("/modem/paradyne/generic-att-v34",
                    test_dataport_generic_att_v34);
    g_test_add_func("/modem/lucent/v34plus", test_lucent_v34plus);
    g_test_add_func("/modem/paradyne/3740-command-log",
                    test_dataport_command_log);
    g_test_add_func("/modem/paradyne/3740-indicators",
                    test_dataport_indicators);
    g_test_add_data_func("/modem/paradyne/xon-config-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_xon_xoff_config);
    g_test_add_data_func("/modem/paradyne/xon-config-3740",
                         "att-paradyne-3740",
                         test_dataport_xon_xoff_config);
    g_test_add_data_func("/modem/paradyne/xon-local", GINT_TO_POINTER(0),
                         test_dataport_xon_xoff_transport);
    g_test_add_data_func("/modem/paradyne/xon-forward", GINT_TO_POINTER(1),
                         test_dataport_xon_xoff_transport);
    g_test_add_data_func("/modem/paradyne/xon-hardware-mode", GINT_TO_POINTER(2),
                         test_dataport_xon_xoff_transport);
    g_test_add_data_func("/modem/paradyne/3740-rts-pacing", GINT_TO_POINTER(3),
                         test_dataport_xon_xoff_transport);
    g_test_add_func("/modem/paradyne/3740-fax-discovery",
                    test_dataport_3740_fax_discovery);
    g_test_add_func("/modem/paradyne/3740-modulation",
                    test_dataport_3740_modulation);
    g_test_add_data_func("/modem/paradyne/family-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_family_controls);
    g_test_add_data_func("/modem/paradyne/family-3740",
                         "att-paradyne-3740", test_dataport_family_controls);
    g_test_add_data_func("/modem/nt/escape-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_nt_escape);
    g_test_add_data_func("/modem/nt/escape-3740",
                         "att-paradyne-3740", test_dataport_nt_escape);
    g_test_add_data_func("/modem/paradyne/macppp-3711",
                         "att-paradyne-dataport-3711", test_dataport_macppp_init);
    g_test_add_data_func("/modem/paradyne/macppp-3740",
                         "att-paradyne-3740", test_dataport_macppp_init);
    g_test_add_data_func("/modem/paradyne/operating-mode-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_operating_mode);
    g_test_add_data_func("/modem/paradyne/operating-mode-3740",
                         "att-paradyne-3740", test_dataport_operating_mode);
    g_test_add_data_func("/modem/paradyne/help-3711",
                         "att-paradyne-dataport-3711", test_dataport_help);
    g_test_add_data_func("/modem/paradyne/help-3740",
                         "att-paradyne-3740", test_dataport_help);
    g_test_add_data_func("/modem/paradyne/lapm-frame-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_lapm_frame_config);
    g_test_add_data_func("/modem/paradyne/lapm-frame-3740",
                         "att-paradyne-3740", test_dataport_lapm_frame_config);
    g_test_add_data_func("/modem/paradyne/aol-setup-3740",
                         "ATD0\r", test_dataport_aol_setup);
    g_test_add_data_func("/modem/paradyne/aol-canada-3740",
                         "ATDT1-416-555-0100\r", test_dataport_aol_setup);
    g_test_add_data_func("/modem/paradyne/aol-uk-3740",
                         "ATDT01632-960000\r", test_dataport_aol_setup);
    g_test_add_func("/modem/paradyne/worldnet-ppp-3740",
                    test_dataport_worldnet_ppp);
    g_test_add_data_func("/modem/paradyne/aol-flow-control-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_aol_flow_control);
    g_test_add_data_func("/modem/paradyne/aol-flow-control-3740",
                         "att-paradyne-3740", test_dataport_aol_flow_control);
    g_test_add_data_func("/modem/paradyne/packard-bell-init-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_packard_bell_init);
    g_test_add_data_func("/modem/paradyne/packard-bell-init-3740",
                         "att-paradyne-3740",
                         test_dataport_packard_bell_init);
    g_test_add_data_func("/modem/paradyne/ibm-init-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_ibm_init);
    g_test_add_data_func("/modem/paradyne/ibm-init-3740",
                         "att-paradyne-3740", test_dataport_ibm_init);
    g_test_add_data_func("/modem/paradyne/rate-policy-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_rate_policy);
    g_test_add_data_func("/modem/paradyne/rate-policy-3740",
                         "att-paradyne-3740", test_dataport_rate_policy);
    g_test_add_data_func("/modem/paradyne/reliability-config-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_reliability_config);
    g_test_add_data_func("/modem/paradyne/reliability-config-3740",
                         "att-paradyne-3740",
                         test_dataport_reliability_config);
    g_test_add_func("/modem/mnp5/rank-codes", test_mnp5_rank_codes);
    g_test_add_data_func("/modem/paradyne/mnp5-config-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_mnp5_config);
    g_test_add_data_func("/modem/paradyne/mnp5-config-3740",
                         "att-paradyne-3740", test_dataport_mnp5_config);
    g_test_add_func("/modem/v21/signals", test_v21_signals);
    g_test_add_data_func("/modem/paradyne/v21-selection-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_v21_selection);
    g_test_add_data_func("/modem/paradyne/v21-selection-3740",
                         "att-paradyne-3740", test_dataport_v21_selection);
    g_test_add_data_func("/modem/paradyne/break-config-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_break_config);
    g_test_add_data_func("/modem/paradyne/break-config-3740",
                         "att-paradyne-3740", test_dataport_break_config);
    g_test_add_data_func("/modem/paradyne/stored-profiles-3711",
                         "att-paradyne-dataport-3711",
                         test_dataport_stored_profiles);
    g_test_add_data_func("/modem/paradyne/stored-profiles-3740",
                         "att-paradyne-3740", test_dataport_stored_profiles);
    g_test_add_func("/modem/paradyne/3740-break-send",
                    test_dataport_3740_break_send);
    g_test_add_func("/modem/paradyne/3740-unimodem-probe",
                    test_paradyne_3740_unimodem_probe);
    g_test_add_func("/modem/paradyne/3740-legacy-name",
                    test_paradyne_3740_legacy_name);
    g_test_add_func("/modem/msn/rockwell-init", test_msn_rockwell_init);
    g_test_add_func("/modem/rockwell/rc288dpi-flow",
                    test_rockwell_rc288dpi_flow);
    g_test_add_func("/modem/rockwell/rc288dpi-s40",
                    test_rockwell_rc288dpi_s40);
    g_test_add_func("/modem/rockwell/zoom-init", test_rockwell_zoom_init);
    g_test_add_data_func("/modem/gvc/dtr-reset-rockwell",
                         "rockwell-rc288dpi", test_modem_gvc_dtr_reset);
    g_test_add_data_func("/modem/gvc/dtr-reset-3711",
                         "att-paradyne-dataport-3711",
                         test_modem_gvc_dtr_reset);
    g_test_add_data_func("/modem/gvc/dtr-reset-3740",
                         "att-paradyne-3740", test_modem_gvc_dtr_reset);
    g_test_add_func("/modem/rockwell/aztech-init", test_rockwell_aztech_init);
    g_test_add_data_func("/modem/sreg/rockwell", "rockwell-rc288dpi",
                         test_modem_selected_sreg);
    g_test_add_data_func("/modem/sreg/paradyne", "att-paradyne-3740",
                         test_modem_selected_sreg);
    g_test_add_data_func("/modem/sreg/generic", "modem-generic",
                         test_modem_selected_sreg);
    g_test_add_func("/modem/sreg/constraints",
                    test_modem_selected_sreg_constraints);
    g_test_add_data_func("/modem/repeat/generic", "modem-generic",
                         test_modem_repeat_without_cr);
    g_test_add_data_func("/modem/repeat/rockwell", "rockwell-rc288dpi",
                         test_modem_repeat_without_cr);
    g_test_add_data_func("/modem/repeat/3711", "att-paradyne-dataport-3711",
                         test_modem_repeat_without_cr);
    g_test_add_data_func("/modem/repeat/3740", "att-paradyne-3740",
                         test_modem_repeat_without_cr);
    g_test_add_data_func("/modem/freebsd/basic-generic", "modem-generic",
                         test_modem_freebsd_basic_connect);
    g_test_add_data_func("/modem/freebsd/basic-3711",
                         "att-paradyne-dataport-3711",
                         test_modem_freebsd_basic_connect);
    g_test_add_data_func("/modem/freebsd/offline-3740", "att-paradyne-3740",
                         test_modem_freebsd_offline);
    g_test_add_data_func("/modem/freebsd/offline-rockwell", "rockwell-rc288dpi",
                         test_modem_freebsd_offline);
    g_test_add_data_func("/modem/os2/speaker-3711",
                         "att-paradyne-dataport-3711",
                         test_modem_os2_speaker_config);
    g_test_add_data_func("/modem/os2/speaker-3740",
                         "att-paradyne-3740", test_modem_os2_speaker_config);
    g_test_add_data_func("/modem/os2/speaker-rockwell",
                         "rockwell-rc288dpi", test_modem_os2_speaker_config);
    g_test_add_data_func("/modem/paradyne/characters-3711",
                         "att-paradyne-dataport-3711",
                         test_modem_paradyne_command_characters);
    g_test_add_data_func("/modem/paradyne/characters-3740",
                         "att-paradyne-3740",
                         test_modem_paradyne_command_characters);
    g_test_add_data_func("/modem/rockwell/characters",
                         "rockwell-rc288dpi",
                         test_modem_paradyne_command_characters);
    g_test_add_func("/modem/generic/data-identity", test_generic_data_identity);
    g_test_add_func("/modem/identity-isolation",
                    test_modem_identity_isolation);
    g_test_add_func("/modem/paradyne/generic-isolation",
                    test_generic_modem_rejects_paradyne_controls);

    return g_test_run();
}
