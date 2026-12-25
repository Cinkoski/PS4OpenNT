/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * bridge.c - MN86471A / MN864729 DP->HDMI bridges, programmed
 * through the I2C command queues of the EMC (icc_i2c.c).
 *
 * The register programs are tables; emit() turns one table into one queue.
 */
#include "bridge.h"
#include "dint.h"
#include "icc.h"
#include "icc_i2c.h"

#define QUEUE_CODE      4

#define TSYSCTRL        0x7005
#define VMUTECNT        0x705f
#define VMUTE_ACTIVE    0x83    /* CC mute, video mute */
#define DP_STATUS       0x76e1

#define VIDEO_TRIES     3
#define VIDEO_RETRY_MS  120

int bridge_cq_err;
unsigned char bridge_cq_st[2];
int bridge_audio_err;
void (*bridge_retrain_hook)(void);

static struct {
    int chip;                   /* BRIDGE_*, 0 = none */
    int have_mode;
    int enabled;
    u8 vic;
} br;

static struct icc_i2c_q queue;

/* ---- register programs ---- */

enum { K_WRITE, K_BITS, K_PAUSE, K_SET, K_CLEAR };

/* Conditions of a step; 0 = always. */
#define IF_UHD      0x01
#define IF_NOT_UHD  0x02
#define IF_HR       0x04        /* high-rate mode: scrambling */
#define IF_NOT_HR   0x08

/* Values known only at run time, an index into program_args.val[]. */
enum {
    ARG_NONE,
    ARG_VIC,
    ARG_VIC_80,                 /* VIC with bit 7 set */
    ARG_DP0, ARG_DP1, ARG_DP2,  /* MN86471A: rearranged DP status */
    ARG_AVIC,                   /* MN864729: VIC, 0 for UHD */
    ARG_AVIC_80,
    ARG_UHD_INDEX,
    ARG_UHD_INFENA,
    ARG_10C5,
    ARG_COUNT
};

struct step {
    u16 reg;                    /* milliseconds for K_PAUSE */
    u8 kind, val, mask, arg, cond;
};

struct program_args {
    u8 cond;
    u8 val[ARG_COUNT];
};

#define WR(r, v)            { .kind = K_WRITE, .reg = (r), .val = (v) }
#define WR_IF(c, r, v)      { .kind = K_WRITE, .reg = (r), .val = (v), .cond = (c) }
#define WR_ARG(r, a)        { .kind = K_WRITE, .reg = (r), .arg = (a) }
#define WR_ARG_IF(c, r, a)  { .kind = K_WRITE, .reg = (r), .arg = (a), .cond = (c) }
#define BITS(r, v, m)       { .kind = K_BITS, .reg = (r), .val = (v), .mask = (m) }
#define BITS_ARG_IF(c, r, a, m) \
    { .kind = K_BITS, .reg = (r), .arg = (a), .mask = (m), .cond = (c) }
#define PAUSE(ms)           { .kind = K_PAUSE, .reg = (ms) }
#define PAUSE_IF(c, ms)     { .kind = K_PAUSE, .reg = (ms), .cond = (c) }
#define UNTIL_SET(r, m)     { .kind = K_SET, .reg = (r), .mask = (m) }
#define UNTIL_CLR(r, m)     { .kind = K_CLEAR, .reg = (r), .mask = (m) }
#define UNTIL_CLR_IF(c, r, m) { .kind = K_CLEAR, .reg = (r), .mask = (m), .cond = (c) }

/* Before DP training: InfoFrames off, encoder + HDCP reset, HDCP off, then
 * wait until the key exchange is idle. */
static const struct step prog_pre[] = {
    WR(0x7203, 0x00), WR(0x7006, 0x12), WR(0x7a8b, 0x05), WR(0x7a88, 0xff),
    UNTIL_CLR(0x7a84, 0x01),
};

static const struct step prog_unmute[] = {
    WR(VMUTECNT, 0x10),
};

static const struct step prog_off[] = {
    WR(VMUTECNT, 0x12), WR(0x7203, 0x00),
};

static const struct step prog_reset[] = {
    WR(0x7006, 0xdf),
};

static const struct step prog_force[] = {
    WR(VMUTECNT, 0x12), WR(0x7203, 0x00),
    WR(0x7006, 0xdf), PAUSE(10),
    WR(0x7006, 0x00), PAUSE(10),
};

/* ---- MN86471A ---- */

static const struct step prog_a_video[] = {
    /* DP receiver locked */
    UNTIL_SET(0x761e, 0x77), UNTIL_SET(0x761f, 0x77), UNTIL_SET(0x7669, 0x01),
    WR_ARG(0x76d9, ARG_DP0), WR_ARG(0x76da, ARG_DP1), WR_ARG(0x76db, ARG_DP2),
    WR(0x76e4, 0x01),
    /* HDMI output, video format */
    WR(TSYSCTRL, 0x80), WR(0x7040, 0x40), WR(0x7071, 0x00),
    WR_ARG(0x7062, ARG_VIC), WR(0x765a, 0x00), WR_ARG(0x7062, ARG_VIC_80),
    WR(0x7215, 0x28), WR_ARG(0x7217, ARG_VIC), WR(0x7218, 0x00),
    WR(0x70c0, 0xdc), WR(0x70c2, 0xaa), WR(0x7009, 0x4a), WR(0x70c3, 0x00),
    WR(0x70c4, 0x08), WR(0x70c5, 0x08),
    WR(0x7096, 0xff), WR(0x7027, 0x00), WR(0x7020, 0x20), WR(0x700b, 0x01),
    /* AVI InfoFrame on, latch the settings */
    WR(0x7202, 0x20), WR(0x7096, 0xff), WR(0x7203, 0x40), WR(0x7011, 0xd5),
    UNTIL_SET(0x7096, 0x80),
    BITS(0x7216, 0x00, 0x80), WR(0x7218, 0x00), WR(0x7096, 0xff),
    /* muted while the encoder restarts */
    WR(VMUTECNT, 0x12), WR(0x7016, 0x04), WR(0x7a88, 0xff), WR(0x7a83, 0x88),
    WR(0x7204, 0x40), UNTIL_SET(0x7096, 0x80),
    WR(0x7006, 0x02), WR(0x7020, 0x21), WR(0x7a8b, 0x00), WR(0x7020, 0x21),
    WR(VMUTECNT, 0x10),
};

static const struct step prog_a_audio0[] = {
    WR(0x70b3, 0x00), WR(0x70b7, 0x0b), WR(0x70a8, 0x24),
    BITS(0x70b9, 0x06, 0x06), BITS(0x70b6, 0x02, 0x0f), BITS(0x70ba, 0x40, 0x70),
    BITS(0x70b2, 0x20, 0xe0), BITS(0x7257, 0x00, 0xff), BITS(0x70b0, 0x01, 0x21),
    BITS(0x70ba, 0x00, 0x88), BITS(0x70b9, 0x01, 0x01),
};

static const struct step prog_a_audio1[] = {
    WR(0x7ed8, 0x01),
    BITS(0x70b4, 0x00, 0x3e), BITS(0x70b5, 0x79, 0xff), BITS(0x70ab, 0x00, 0xff),
    BITS(0x70b6, 0x02, 0x3f), BITS(0x70b7, 0x0b, 0x0f), BITS(0x70ac, 0x00, 0xff),
    BITS(0x70bd, 0x00, 0xff),
    WR(0x7204, 0x10), WR(0x7011, 0xa2), UNTIL_SET(0x7096, 0x80), WR(0x7096, 0xff),
    BITS(0x7203, 0x10, 0x10), WR(0x70b1, 0xc0),
};

/* ---- MN864729 ---- */

static const struct step prog_b_video[] = {
    /* DP receiver */
    BITS(0x6005, 0x01, 0x01), PAUSE(2), WR(0x6a03, 0x47), PAUSE(10),
    UNTIL_SET(0x60f8, 0xff), UNTIL_SET(0x60f9, 0x01),
    WR(0x6a01, 0x4d), UNTIL_SET(0x60f9, 0x1a),
    BITS(0x1e00, 0x00, 0x21), BITS(0x1e02, 0x00, 0x70), PAUSE(300),
    WR(0x6020, 0x00), PAUSE(50), WR(0x7402, 0x1c), WR(0x6020, 0x04),
    /* HDMI output, video format */
    WR(TSYSCTRL, 0x80), WR(0x10c7, 0x30), WR(0x1e02, 0x88), WR(0x1e00, 0x66),
    WR(0x100c, 0x01), WR(TSYSCTRL, 0x80), WR(0x7009, 0x00), WR(0x7040, 0x42),
    WR(0x7225, 0x28), WR_ARG(0x7227, ARG_AVIC), WR(0x7228, 0x00),
    WR_ARG(0x7070, ARG_AVIC), WR_ARG(0x7071, ARG_AVIC_80),
    WR(0x7072, 0x00), WR(0x7073, 0x00), WR(0x7074, 0x00), WR(0x7075, 0x00),
    WR(0x70c0, 0xdc), WR(0x70c4, 0x08), WR(0x70c5, 0x08), WR(0x70c2, 0x00),
    WR(0x70fe, 0x12), WR(0x70c3, 0x00), WR_ARG(0x10c5, ARG_10C5),
    /* InfoFrames, latch the settings */
    WR(0x10f6, 0xff), WR(0x7202, 0x20),
    WR_IF(IF_UHD, 0x7072, 0x01), WR_ARG_IF(IF_UHD, 0x7074, ARG_UHD_INDEX),
    WR_IF(IF_UHD, 0x7206, 0x80), WR_ARG_IF(IF_UHD, 0x7203, ARG_UHD_INFENA),
    WR_IF(IF_HR, 0x7070, 0x00), WR_IF(IF_HR, 0x7071, 0x00),
    WR_IF(IF_UHD, 0x7011, 0xff),
    WR_IF(IF_NOT_UHD, 0x7203, 0x70), WR_IF(IF_NOT_UHD, 0x7011, 0xd5),
    UNTIL_SET(0x10f6, 0x80),
    BITS_ARG_IF(IF_HR, 0x7227, ARG_VIC, 0xff),
    BITS(0x7226, 0x00, 0x80), BITS(0x7228, 0x00, 0xff),
    WR(0x7204, 0x40), UNTIL_CLR(0x7204, 0x40), PAUSE(10),
    WR_IF(IF_HR, 0x10c7, 0x31), WR(0x7a8b, 0x05),
    /* high-rate mode set-up, HDCP engine idle */
    WR_IF(IF_HR, 0x7c00, 0x03), WR_IF(IF_HR, 0x7a80, 0xa8), WR_IF(IF_HR, 0x7a81, 0x20),
    WR_IF(IF_HR, 0x7a82, 0x00), WR_IF(IF_HR, 0x7a83, 0x80),
    UNTIL_CLR_IF(IF_HR, 0x7a84, 0x01),
    /* output on */
    BITS(0x1e02, 0x70, 0x70), BITS(0x1034, 0x02, 0x02), BITS(0x1e00, 0x01, 0x01),
    WR(VMUTECNT, 0x10), PAUSE_IF(IF_HR, 700), PAUSE_IF(IF_NOT_HR, 500),
    WR(0x7a8b, 0x00),
};

static const struct step prog_b_audio0[] = {
    WR(0x70aa, 0x00), WR(0x70af, 0x07), WR(0x70a9, 0x5a),
    BITS(0x70af, 0x06, 0x06), BITS(0x70af, 0x02, 0x0f), BITS(0x70b3, 0x02, 0x0f),
    BITS(0x70ae, 0x80, 0xe0), BITS(0x70ae, 0x01, 0x07), BITS(0x70ac, 0x01, 0x21),
    BITS(0x70ab, 0x80, 0x88), BITS(0x70a9, 0x01, 0x01),
};

/* channel status */
static const struct step prog_b_audio1a[] = {
    WR(0x70b0, 0x01),
    BITS(0x70b0, 0x00, 0xff), BITS(0x70b1, 0x79, 0xff), BITS(0x70b2, 0x00, 0xff),
    BITS(0x70b3, 0x02, 0xff), BITS(0x70b4, 0x0b, 0x0f), BITS(0x70b5, 0x00, 0xff),
    BITS(0x70b6, 0x00, 0xff),
    WR(0x10f6, 0xff), WR(0x7011, 0xa2), UNTIL_SET(0x10f6, 0xa2),
};

/* audio InfoFrame */
static const struct step prog_b_audio1b[] = {
    BITS(0x7267, 0x00, 0xff), WR(0x7204, 0x10), UNTIL_CLR(0x7204, 0x10),
};

/* audio InfoFrame on, audio unmuted */
static const struct step prog_b_audio1c[] = {
    WR(0x10f6, 0xff), BITS(0x7203, 0x10, 0x10), WR(0x70a8, 0xc0),
};

/* ---- transactions ---- */

/* Publish the outcome of a transaction; returns 0 or ICC_I2C_E_*. */
static int track(int res)
{
    bridge_cq_err = res < 0 ? res : 0;
    bridge_cq_st[0] = queue.st[0];
    bridge_cq_st[1] = queue.st[1];
    return bridge_cq_err;
}

static void emit(const struct step *s, const struct program_args *args)
{
    u8 val = s->arg ? args->val[s->arg] : s->val;

    switch (s->kind) {
    case K_WRITE: cq_writereg(&queue, s->reg, val); break;
    case K_BITS:  cq_writebits(&queue, s->reg, val, s->mask); break;
    case K_PAUSE: cq_pause(&queue, s->reg); break;
    case K_SET:   cq_until_set(&queue, s->reg, s->mask); break;
    case K_CLEAR: cq_until_clear(&queue, s->reg, s->mask); break;
    }
}

/* args may be 0 for a program without conditions and run-time values. */
static int run_steps(const struct step *s, u64 count, const struct program_args *args)
{
    cq_init(&queue, QUEUE_CODE);
    for (; count; count--, s++)
        if (!s->cond || (args->cond & s->cond))
            emit(s, args);
    return track(cq_exec(&queue, ICC_I2C_TIMEOUT_MS));
}

#define RUN(prog, args) run_steps(prog, ARRAY_SIZE(prog), args)

static int read_regs(u16 reg, u8 *buf, u8 n)
{
    return icc_i2c_read(&queue, reg, buf, n, ICC_I2C_TIMEOUT_MS);
}

static int usable(void)
{
    return br.chip && icc.ok;
}

static int opt_noaudio(void)
{
    const char *val;

    return d_opt("bridge_noaudio", &val);
}

/* ---- modes ---- */

struct uhd_vic {
    u8 vic, index, infena, high_rate;
};

static const struct uhd_vic uhd_vics[] = {
    {  95, 0x01, 0x64, 0 },
    {  94, 0x02, 0x64, 0 },
    {  93, 0x03, 0x64, 0 },
    {  98, 0x04, 0x64, 0 },
    {  97, 0x07, 0x60, 1 },
    {  96, 0x08, 0x60, 1 },
    { 102, 0x09, 0x60, 1 },
    { 101, 0x0a, 0x60, 1 },
};

static const struct uhd_vic *find_uhd(u8 vic)
{
    u32 i;

    for (i = 0; i < ARRAY_SIZE(uhd_vics); i++)
        if (uhd_vics[i].vic == vic)
            return &uhd_vics[i];
    return 0;
}

static int hd_vic_ok(u8 vic)
{
    return (vic >= 1 && vic <= 6) || (vic >= 16 && vic <= 21) || (vic >= 31 && vic <= 34) ||
           (vic >= 46 && vic <= 49) || vic == 63 || vic == 64;
}

static int mode_ok(const struct disp_mode *m)
{
    if (m->flags & DISP_MODE_F_INTERLACE)
        return 0;
    if (find_uhd(m->vic))
        return disp_devid == 0x9924 && m->clock <= 594000;
    return m->clock <= 297000 && hd_vic_ok(m->vic);
}

/* Common entry checks of pre-enable and enable; stores the mode, if given. */
static int prepare(const struct disp_mode *m)
{
    int ok;

    if (!br.chip)
        return BRIDGE_E_NOT_DETECTED;
    if (!icc.ok)
        return BRIDGE_E_NO_ICC;
    if (!m)
        return 0;

    ok = mode_ok(m);
    dprintf("bridge: %s %ux%u@%u, %u kHz, VIC %u\n", ok ? "mode" : "rejected",
            m->hdisplay, m->vdisplay, m->refresh, m->clock, m->vic);
    if (!ok)
        return BRIDGE_E_MODE;
    br.vic = m->vic;
    br.have_mode = 1;
    return 0;
}

/* ---- detection ---- */

static u32 devid_from_pci(void)
{
    u32 id = d_pci_rd(0, 1, 0, 0);
    u32 dev = id >> 16;

    if ((id & 0xffff) == 0x1002 && dev >= 0x9920 && dev <= 0x9927)
        return dev;

    /* GPU hidden: the southbridge tells the generation, though not a Pro. */
    switch (d_pci_rd(0, 0x14, 4, 0)) {
    case 0x90a1104d: return 0x9920;
    case 0x90cc104d: return 0x9922;
    case 0x90db104d: return 0x9923;
    }
    return 0;
}

int bridge_detect(void)
{
    int chip;
    u8 v = 0;

    br.chip = 0;
    if (!disp_devid)
        disp_devid = devid_from_pci();

    switch (disp_devid) {
    case 0x9920:
        chip = BRIDGE_MN86471A;
        break;
    case 0x9922:
    case 0x9923:
    case 0x9924:
        chip = BRIDGE_MN864729;
        break;
    default:
        dprintf("bridge: no known chip for GPU id %04x\n", disp_devid);
        return BRIDGE_E_DEVID;
    }
    dprintf("bridge: GPU id %04x, chip %s\n", disp_devid,
            chip == BRIDGE_MN86471A ? "MN86471A" : "MN864729");
    if (!icc.ok)
        return BRIDGE_E_NO_ICC;

    if (track(read_regs(TSYSCTRL, &v, 1))) {
        dprintf("bridge: probe failed (%d)\n", bridge_cq_err);
        return BRIDGE_E_PROBE;
    }
    dprintf("bridge: answers, TSYSCTRL %02x\n", v);
    br.chip = chip;
    return chip;
}

/* ---- enable ---- */

int bridge_pre_enable(const struct disp_mode *m)
{
    int err = prepare(m);

    if (err)
        return err;
    if (br.enabled) {
        dlog("bridge: already on, pre-enable skipped\n");
        return 0;
    }
    if (RUN(prog_pre, 0)) {
        dprintf("bridge: pre-enable failed (%d)\n", bridge_cq_err);
        return BRIDGE_E_PRE;
    }
    return 0;
}

static void a_audio(void)
{
    if (RUN(prog_a_audio0, 0)) {
        bridge_audio_err = bridge_cq_err;
        dprintf("bridge: MN86471A audio setup failed (%d)\n", bridge_cq_err);
    }
    if (RUN(prog_a_audio1, 0)) {
        bridge_audio_err = bridge_cq_err;
        dprintf("bridge: MN86471A audio start failed (%d)\n", bridge_cq_err);
    }
}

static int a_enable(void)
{
    struct program_args args = { .cond = 0 };
    u8 d[3];

    if (track(read_regs(DP_STATUS, d, sizeof(d)))) {
        dprintf("bridge: DP status read failed (%d)\n", bridge_cq_err);
        return BRIDGE_E_DPSTAT;
    }
    dprintf("bridge: DP status %02x %02x %02x\n", d[0], d[1], d[2]);

    args.val[ARG_VIC] = br.vic;
    args.val[ARG_VIC_80] = br.vic | 0x80;
    args.val[ARG_DP0] = (u8)((d[0] & 0x04) << 5 | (d[0] & 0x03) << 5 | (d[0] & 0x1f));
    args.val[ARG_DP1] = (u8)((d[1] & 0x04) << 5 | (d[1] & 0x7c) | (d[0] >> 3 & 0x03));
    args.val[ARG_DP2] = (u8)(0x80 | (d[1] >> 5 & 0x03) << 2 | (d[1] >> 3 & 0x03));
    if (RUN(prog_a_video, &args)) {
        dprintf("bridge: MN86471A video setup failed (%d)\n", bridge_cq_err);
        return BRIDGE_E_VIDEO_A;
    }
    if (!opt_noaudio())
        a_audio();
    return 0;
}

/* Note the result of one audio program; the first error is kept. */
static void b_audio_result(const char *id, int err)
{
    if (!err)
        return;
    if (!bridge_audio_err)
        bridge_audio_err = err;
    dprintf("bridge: MN864729 audio seq. %s failed (%d)\n", id, err);
}

static int b_video(void)
{
    const struct uhd_vic *uhd = find_uhd(br.vic);
    struct program_args args = { .cond = 0 };
    u8 avic = uhd ? 0 : br.vic;
    int try;

    args.cond = uhd ? IF_UHD : IF_NOT_UHD;
    args.cond |= uhd && uhd->high_rate ? IF_HR : IF_NOT_HR;
    args.val[ARG_VIC] = br.vic;
    args.val[ARG_AVIC] = avic;
    args.val[ARG_AVIC_80] = avic | 0x80;
    args.val[ARG_10C5] = disp_devid == 0x9922 ? 0x03 : 0x00;
    if (uhd) {
        args.val[ARG_UHD_INDEX] = uhd->index;
        args.val[ARG_UHD_INFENA] = uhd->infena;
    }

    for (try = 1; try <= VIDEO_TRIES; try++) {
        dprintf("bridge: MN864729 video setup, attempt %d\n", try);
        if (!RUN(prog_b_video, &args))
            return 0;
        dprintf("bridge: MN864729 video setup failed (%d)\n", bridge_cq_err);
        if (!icc.ok)
            break;
        if (try < VIDEO_TRIES)
            d_mdelay(VIDEO_RETRY_MS);
    }
    return BRIDGE_E_VIDEO_B;
}

static int b_enable(void)
{
    int err = b_video();

    if (err)
        return err;
    if (bridge_retrain_hook)
        bridge_retrain_hook();
    if (!opt_noaudio()) {
        b_audio_result("0", RUN(prog_b_audio0, 0));
        b_audio_result("1a", RUN(prog_b_audio1a, 0));
        b_audio_result("1b", RUN(prog_b_audio1b, 0));
        b_audio_result("1c", RUN(prog_b_audio1c, 0));
    }
    return 0;
}

int bridge_enable(const struct disp_mode *m)
{
    int err = prepare(m);

    if (err)
        return err;
    if (!br.have_mode) {
        dlog("bridge: enable without a mode\n");
        return BRIDGE_E_MODE;
    }
    if (br.enabled && br.chip == BRIDGE_MN86471A) {
        dlog("bridge: already on, enable skipped\n");
        return 0;
    }

    bridge_audio_err = 0;
    dprintf("bridge: enabling VIC %u\n", br.vic);
    err = br.chip == BRIDGE_MN86471A ? a_enable() : b_enable();
    if (!err)
        err = bridge_unmute();
    br.enabled = !err;
    if (err)
        dprintf("bridge: enable failed (%d)\n", err);
    else
        dprintf("bridge: HDMI output on, audio result %d\n", bridge_audio_err);
    return err;
}

int bridge_unmute(void)
{
    int err;
    u8 v = 0;

    if (!usable())
        return BRIDGE_E_NOT_DETECTED;
    if (RUN(prog_unmute, 0)) {
        dprintf("bridge: unmute write failed (%d)\n", bridge_cq_err);
        return BRIDGE_E_VIDEO_B;
    }
    err = read_regs(VMUTECNT, &v, 1);
    if (err < 0) {
        dprintf("bridge: unmute readback failed (%d)\n", err);
        return BRIDGE_E_VIDEO_B;
    }
    dprintf("bridge: VMUTECNT %02x%s\n", v, v & VMUTE_ACTIVE ? ", still muted" : "");
    return v & VMUTE_ACTIVE ? BRIDGE_E_VIDEO_B : 0;
}

/* ---- disable, reset ---- */

void bridge_disable(void)
{
    if (!usable())
        return;
    if (br.enabled) {
        br.enabled = 0;
        if (RUN(prog_off, 0))
            dprintf("bridge: output off failed (%d)\n", bridge_cq_err);
    }
    if (br.have_mode) {
        br.have_mode = 0;
        br.vic = 0;
        if (RUN(prog_reset, 0))
            dprintf("bridge: reset failed (%d)\n", bridge_cq_err);
    }
}

void bridge_reset_state(void)
{
    br.enabled = 0;
}

int bridge_force_reset(void)
{
    if (!usable())
        return BRIDGE_E_NOT_DETECTED;
    br.enabled = 0;
    if (RUN(prog_force, 0)) {
        dprintf("bridge: forced reset failed (%d)\n", bridge_cq_err);
        return BRIDGE_E_PRE;
    }
    dlog("bridge: forced reset done\n");
    return 0;
}

/* ---- diagnostics ---- */

void bridge_dump(const char *tag)
{
    static const u16 regs[] = {
        0x6005, 0x6020, 0x60f8, 0x60f9, 0x6a01, 0x6a03, 0x1e00, 0x1e02, 0x7005,
        0x7006, 0x705f, 0x10f6, 0x7203, 0x7204, 0x76e1, 0x76e2, 0x76e3,
    };
    char line[240];
    u32 i, pos;
    u8 v;

    if (!usable())
        return;
    d_snprintf(line, sizeof(line), "bridge: [%s]", tag);
    pos = (u32)d_strlen(line);
    for (i = 0; i < ARRAY_SIZE(regs) && icc.ok; i++) {
        if (read_regs(regs[i], &v, 1) < 0)
            d_snprintf(line + pos, (u32)sizeof(line) - pos, " %04x=??", regs[i]);
        else
            d_snprintf(line + pos, (u32)sizeof(line) - pos, " %04x=%02x", regs[i], v);
        pos += (u32)d_strlen(line + pos);
    }
    dprintf("%s\n", line);
}
