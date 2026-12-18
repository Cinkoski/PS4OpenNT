/*
 * bridge.c - PS4 DP->HDMI bridge (Panasonic MN86471A / MN864729) over the
 * EMC I2C command queue. Register sequences, delays and status waits are
 * those of linux drivers/gpu/drm/amd/amdgpu/ps4_bridge.c (pre_enable,
 * enable incl. audio, disable + post_disable); waits run inside the EMC,
 * each queue is bounded by the ICC reply timeout. See bridge.h.
 */
#include "icc.h"
#include "icc_i2c.h"
#include "bridge.h"

#define BIT(n) (1u << (n))

#define TSYSCTRL 0x7005
#define TSYSCTRL_HDMI BIT(7)

#define TSRST 0x7006
#define TSRST_AVCSRST BIT(0)
#define TSRST_ENCSRST BIT(1)
#define TSRST_FIFOSRST BIT(2)
#define TSRST_CCSRST BIT(3)
#define TSRST_HDCPSRST BIT(4)
#define TSRST_AUDSRST BIT(6)
#define TSRST_VIFSRST BIT(7)

#define TDPCMODE 0x7009

#define UPDCTRL 0x7011
#define UPDCTRL_ALLUPD BIT(7)
#define UPDCTRL_AVIIUPD BIT(6)
#define UPDCTRL_CLKUPD BIT(4)
#define UPDCTRL_VIFUPD BIT(2)
#define UPDCTRL_CSCUPD BIT(0)

#define VINCNT 0x7040
#define VINCNT_VIF_FILEN BIT(6)

#define VMUTECNT 0x705f
#define VMUTECNT_LINEWIDTH_90 (1 << 4)
#define VMUTECNT_VMUTE_MUTE_NORMAL 2
#define VMUTECNT_VMUTE_MASK 0x03
#define VMUTECNT_CCVMUTE BIT(7)

#define CSCMOD 0x70c0
#define C420SET 0x70c2
#define OUTWSET 0x70c3
#define PKTENA 0x7202
#define INFENA 0x7203
#define INFENA_AVIEN BIT(6)
#define AKESTA 0x7a84
#define AKESTA_BUSY BIT(0)
#define AKESRST 0x7a88
#define EDIDCTRL0 0x7a80
#define EDIDCTRL1 0x7a81
#define EDIDCTRL2 0x7a82
#define EDIDCTRL3 0x7a83
#define EDIDFIFO0 0x7c00
#define HDCPEN 0x7a8b
#define HDCPEN_ENC_DIS 0x05

#define PS4_BRIDGE_MAX_CLOCK 297000
#define PS4_BRIDGE_4K_MAX_CLOCK 594000

#define DEV_CUH_11XX 0x9920
#define DEV_CUH_12XX 0x9922
#define DEV_CUH_2XXX 0x9923
#define DEV_CUH_7XXX 0x9924

#define BELIZE_ENABLE_ATTEMPTS 3
#define BELIZE_RETRY_DELAY_MS 120

#define TMO ICC_I2C_TIMEOUT_MS

int bridge_cq_err;
unsigned char bridge_cq_st[2];
int bridge_audio_err;
void (*bridge_retrain_hook)(void);

static struct icc_i2c_q cq;
static int variant;             /* BRIDGE_* once detected */
static int mode, has_mode, enabled;

static int cq_result(int r)
{
    bridge_cq_err = r < 0 ? r : 0;
    bridge_cq_st[0] = cq.st[0];
    bridge_cq_st[1] = cq.st[1];
    return r;
}

static int exec(void)
{
    return cq_result(cq_exec(&cq, TMO));
}

static const u8 bridge_4k_7203[10] = {
    0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x60, 0x60, 0x60, 0x60
};

static int bridge_4k_index(u8 vic)
{
    switch (vic) {
    case 95: return 0;
    case 94: return 1;
    case 93: return 2;
    case 98: return 3;
    case 97: return 6;
    case 96: return 7;
    case 102: return 8;
    case 101: return 9;
    default: return -1;
    }
}

static int vic_supported(u8 vic)
{
    return (vic >= 1 && vic <= 6) || (vic >= 16 && vic <= 21) ||
           (vic >= 31 && vic <= 34) || (vic >= 46 && vic <= 49) ||
           vic == 63 || vic == 64 || vic == 96 || vic == 97 ||
           vic == 101 || vic == 102;
}

/* ps4_bridge_mode_valid() without the EDID-based TMDS/SCDC checks. */
static int mode_ok(const struct disp_mode *m)
{
    if (!m || (m->flags & DISP_MODE_F_INTERLACE))
        return 0;
    if (bridge_4k_index(m->vic) >= 0)
        return disp_devid == DEV_CUH_7XXX && m->clock <= PS4_BRIDGE_4K_MAX_CLOCK;
    return m->clock <= PS4_BRIDGE_MAX_CLOCK && vic_supported(m->vic);
}

static u32 devid_guess(void)
{
    u32 id = d_pci_rd(0, 1, 0, 0), sb = d_pci_rd(0, 0x14, 4, 0);

    if ((id & 0xFFFF) == 0x1002 && (id >> 16 & 0xFFF8) == 0x9920)
        return id >> 16;
    if ((sb & 0xFFFF) != 0x104D)
        return 0;
    switch (sb >> 16) {
    case 0x90A1: return DEV_CUH_11XX;   /* Aeolia */
    case 0x90CC: return DEV_CUH_12XX;   /* Belize */
    case 0x90DB: return DEV_CUH_2XXX;   /* Baikal (a Pro is 0x9924: set disp_devid) */
    default: return 0;
    }
}

int bridge_detect(void)
{
    u8 v;
    int r, r2;

    variant = 0;
    if (!disp_devid)
        disp_devid = devid_guess();
    switch (disp_devid) {
    case DEV_CUH_11XX:
        r = BRIDGE_MN86471A;
        break;
    case DEV_CUH_12XX:
    case DEV_CUH_2XXX:
    case DEV_CUH_7XXX:
        r = BRIDGE_MN864729;
        break;
    default:
        dprintf("bridge: unknown GPU device %#x\n", disp_devid);
        return BRIDGE_E_DEVID;
    }
    dprintf("bridge: GPU %#x -> %s\n", disp_devid, r == BRIDGE_MN86471A ? "MN86471A" : "MN864729");
    if (!icc.ok)
        return BRIDGE_E_NO_ICC;
    r2 = cq_result(icc_i2c_read(&cq, TSYSCTRL, &v, 1, TMO));
    if (r2 < 0)
        return BRIDGE_E_PROBE;
    dprintf("bridge: TSYSCTRL=%#x\n", v);
    variant = r;
    return r;
}

static void set_mode(const struct disp_mode *m)
{
    mode = m->vic;
    has_mode = 1;
    dprintf("bridge: mode %ux%u@%u clock %u vic %d\n", m->hdisplay, m->vdisplay,
            m->refresh, m->clock, mode);
}

int bridge_pre_enable(const struct disp_mode *m)
{
    if (!variant)
        return BRIDGE_E_NOT_DETECTED;
    if (!icc.ok)
        return BRIDGE_E_NO_ICC;
    if (m) {
        if (!mode_ok(m))
            return BRIDGE_E_MODE;
        set_mode(m);
    }
    if (enabled) {
        dlog("bridge: pre_enable (already enabled, skip)\n");
        return 0;
    }
    cq_init(&cq, 4);
    /* Disable InfoFrames */
    cq_writereg(&cq, INFENA, 0x00);
    /* Reset HDCP */
    cq_writereg(&cq, TSRST, TSRST_ENCSRST | TSRST_HDCPSRST);
    /* Disable HDCP flag */
    cq_writereg(&cq, HDCPEN, HDCPEN_ENC_DIS);
    /* HDCP AKE reset */
    cq_writereg(&cq, AKESRST, 0xff);
    /* Wait AKE busy */
    cq_wait_clear(&cq, AKESTA, AKESTA_BUSY);
    if (exec() < 0) {
        dlog("bridge: pre-enable sequence failed\n");
        return BRIDGE_E_PRE;
    }
    return 0;
}

static int enable_mn86471a(void)
{
    u8 dp[3];

    cq_init(&cq, 4);
    /* Read DisplayPort status (?) */
    cq_read(&cq, 0x76e1, 3);
    if (exec() < 11) {
        if (!bridge_cq_err)
            bridge_cq_err = ICC_I2C_E_SHORT;
        dlog("bridge: could not read DP status\n");
        return BRIDGE_E_DPSTAT;
    }
    d_memcpy(dp, &cq.reply[ICC_I2C_READ_DATA], 3);
    dprintf("bridge: DP status %02x %02x %02x\n", dp[0], dp[1], dp[2]);

    cq_init(&cq, 4);
    /* Wait for DP lane status */
    cq_wait_set(&cq, 0x761e, 0x77);
    cq_wait_set(&cq, 0x761f, 0x77);
    /* Wait for ?? */
    cq_wait_set(&cq, 0x7669, 0x01);
    cq_writereg(&cq, 0x76d9, (u8)((dp[0] & 0x1f) | (dp[0] << 5)));
    cq_writereg(&cq, 0x76da, (u8)((dp[1] & 0x7c) | ((dp[0] >> 3) & 3) | ((dp[1] << 5) & 0x80)));
    cq_writereg(&cq, 0x76db, (u8)(0x80 | ((dp[1] >> 3) & 0xf)));
    cq_writereg(&cq, 0x76e4, 0x01);
    cq_writereg(&cq, TSYSCTRL, TSYSCTRL_HDMI);
    cq_writereg(&cq, VINCNT, VINCNT_VIF_FILEN);
    cq_writereg(&cq, 0x7071, 0);
    cq_writereg(&cq, 0x7062, (u8)mode);
    cq_writereg(&cq, 0x765a, 0);
    cq_writereg(&cq, 0x7062, (u8)(mode | 0x80));
    cq_writereg(&cq, 0x7215, 0x28); /* aspect */
    cq_writereg(&cq, 0x7217, (u8)mode);
    cq_writereg(&cq, 0x7218, 0);
    cq_writereg(&cq, CSCMOD, 0xdc);
    cq_writereg(&cq, C420SET, 0xaa);
    cq_writereg(&cq, TDPCMODE, 0x4a);
    cq_writereg(&cq, OUTWSET, 0x00);
    cq_writereg(&cq, 0x70c4, 0x08);
    cq_writereg(&cq, 0x70c5, 0x08);
    cq_writereg(&cq, 0x7096, 0xff);
    cq_writereg(&cq, 0x7027, 0x00);
    cq_writereg(&cq, 0x7020, 0x20);
    cq_writereg(&cq, 0x700b, 0x01);
    cq_writereg(&cq, PKTENA, 0x20);
    cq_writereg(&cq, 0x7096, 0xff);
    cq_writereg(&cq, INFENA, INFENA_AVIEN);
    cq_writereg(&cq, UPDCTRL, UPDCTRL_ALLUPD | UPDCTRL_AVIIUPD |
                              UPDCTRL_CLKUPD | UPDCTRL_VIFUPD | UPDCTRL_CSCUPD);
    cq_wait_set(&cq, 0x7096, 0x80);

    cq_mask(&cq, 0x7216, 0x00, 0x80);
    cq_writereg(&cq, 0x7218, 0x00);

    cq_writereg(&cq, 0x7096, 0xff);
    cq_writereg(&cq, VMUTECNT, VMUTECNT_LINEWIDTH_90 | VMUTECNT_VMUTE_MUTE_NORMAL);
    cq_writereg(&cq, 0x7016, 0x04);
    cq_writereg(&cq, 0x7a88, 0xff);
    cq_writereg(&cq, 0x7a83, 0x88);
    cq_writereg(&cq, 0x7204, 0x40);

    cq_wait_set(&cq, 0x7096, 0x80);

    cq_writereg(&cq, 0x7006, 0x02);
    cq_writereg(&cq, 0x7020, 0x21);
    cq_writereg(&cq, 0x7a8b, 0x00);
    cq_writereg(&cq, 0x7020, 0x21);

    cq_writereg(&cq, VMUTECNT, VMUTECNT_LINEWIDTH_90);
    if (exec() < 0) {
        dlog("bridge: failed to configure MN86471A mode\n");
        return BRIDGE_E_VIDEO_A;
    }
    if (d_opt("bridge_noaudio", 0))
        return 0;

    /* audio preinit */
    cq_init(&cq, 4);
    cq_writereg(&cq, 0x70b3, 0x00);
    cq_writereg(&cq, 0x70b7, 0x0b);
    cq_writereg(&cq, 0x70a8, 0x24);
    cq_mask(&cq, 0x70b9, 0x06, 0x06);
    cq_mask(&cq, 0x70b6, 0x02, 0x0f);
    cq_mask(&cq, 0x70ba, 0x40, 0x70);
    cq_mask(&cq, 0x70b2, 0x20, 0xe0);
    cq_mask(&cq, 0x7257, 0x00, 0xff);
    cq_mask(&cq, 0x70b0, 0x01, 0x21);
    cq_mask(&cq, 0x70ba, 0x00, 0x88);
    cq_mask(&cq, 0x70b9, 0x01, 0x01);
    if (exec() < 0) {
        bridge_audio_err = bridge_cq_err;
        dlog("bridge: MN86471A audio seq. 0 failed\n");
    }

    cq_init(&cq, 4);
    cq_writereg(&cq, 0x7ed8, 0x01);
    cq_mask(&cq, 0x70b4, 0x00, 0x3e);
    cq_mask(&cq, 0x70b5, 0x79, 0xff);
    cq_mask(&cq, 0x70ab, 0x00, 0xff);
    cq_mask(&cq, 0x70b6, 0x02, 0x3f);
    cq_mask(&cq, 0x70b7, 0x0b, 0x0f);
    cq_mask(&cq, 0x70ac, 0x00, 0xff);
    cq_mask(&cq, 0x70bd, 0x00, 0xff);
    cq_writereg(&cq, 0x7204, 0x10);
    cq_writereg(&cq, 0x7011, 0xa2);
    cq_wait_set(&cq, 0x7096, 0x80);
    cq_writereg(&cq, 0x7096, 0xff);
    cq_mask(&cq, 0x7203, 0x10, 0x10);
    cq_writereg(&cq, 0x70b1, 0xc0);
    if (exec() < 0) {
        bridge_audio_err = bridge_cq_err;
        dlog("bridge: MN86471A audio seq. 1 failed\n");
    }
    return 0;
}

static int enable_mn864729_video(void)
{
    int idx = bridge_4k_index((u8)mode);
    u8 avi_vic = idx >= 0 ? 0 : (u8)mode;
    int scramble = idx >= 6;

    cq_init(&cq, 4);
    cq_mask(&cq, 0x6005, 0x01, 0x01);
    cq_delay(&cq, 2);
    cq_writereg(&cq, 0x6a03, 0x47);
    cq_delay(&cq, 10);

    cq_wait_set(&cq, 0x60f8, 0xff);
    cq_wait_set(&cq, 0x60f9, 0x01);
    cq_writereg(&cq, 0x6a01, 0x4d);
    cq_wait_set(&cq, 0x60f9, 0x1a);

    cq_mask(&cq, 0x1e00, 0x00, 0x21);
    cq_mask(&cq, 0x1e02, 0x00, 0x70);
    cq_delay(&cq, 300);
    cq_writereg(&cq, 0x6020, 0x00);
    cq_delay(&cq, 50);

    cq_writereg(&cq, 0x7402, 0x1c);
    cq_writereg(&cq, 0x6020, 0x04);
    cq_writereg(&cq, TSYSCTRL, TSYSCTRL_HDMI);
    cq_writereg(&cq, 0x10c7, 0x30);
    cq_writereg(&cq, 0x1e02, 0x88);
    cq_writereg(&cq, 0x1e00, 0x66);
    cq_writereg(&cq, 0x100c, 0x01);
    cq_writereg(&cq, TSYSCTRL, TSYSCTRL_HDMI);

    cq_writereg(&cq, 0x7009, 0x00);
    cq_writereg(&cq, 0x7040, 0x42);
    cq_writereg(&cq, 0x7225, 0x28);
    cq_writereg(&cq, 0x7227, avi_vic);
    cq_writereg(&cq, 0x7228, 0x00);
    cq_writereg(&cq, 0x7070, avi_vic);
    cq_writereg(&cq, 0x7071, avi_vic | 0x80);
    cq_writereg(&cq, 0x7072, 0x00);
    cq_writereg(&cq, 0x7073, 0x00);
    cq_writereg(&cq, 0x7074, 0x00);
    cq_writereg(&cq, 0x7075, 0x00);
    cq_writereg(&cq, CSCMOD, 0xdc);
    cq_writereg(&cq, 0x70c4, 0x08);
    cq_writereg(&cq, 0x70c5, 0x08);
    cq_writereg(&cq, 0x70c2, 0x00);
    cq_writereg(&cq, 0x70fe, 0x12);
    cq_writereg(&cq, 0x70c3, 0x00);

    if (disp_devid == DEV_CUH_12XX)
        cq_writereg(&cq, 0x10c5, 0x03);
    else
        cq_writereg(&cq, 0x10c5, 0x00);

    cq_writereg(&cq, 0x10f6, 0xff);
    cq_writereg(&cq, 0x7202, 0x20);
    if (idx >= 0) {
        cq_writereg(&cq, 0x7072, 0x01);
        cq_writereg(&cq, 0x7074, (u8)(idx + 1));
        cq_writereg(&cq, 0x7206, 0x80);
        cq_writereg(&cq, 0x7203, bridge_4k_7203[idx]);
        if (idx >= 6) {
            cq_writereg(&cq, 0x7070, 0x00);
            cq_writereg(&cq, 0x7071, 0x00);
        }
        cq_writereg(&cq, 0x7011, 0xff);
    } else {
        cq_writereg(&cq, 0x7203, 0x70);
        cq_writereg(&cq, 0x7011, 0xd5);
    }

    cq_wait_set(&cq, 0x10f6, 0x80);
    if (idx >= 6)
        cq_mask(&cq, 0x7227, (u8)mode, 0xff);
    cq_mask(&cq, 0x7226, 0x00, 0x80);
    cq_mask(&cq, 0x7228, 0x00, 0xFF);
    cq_writereg(&cq, 0x7204, 0x40);
    cq_wait_clear(&cq, 0x7204, 0x40);
    cq_delay(&cq, 10);
    if (scramble)
        cq_writereg(&cq, 0x10c7, 0x31);
    cq_writereg(&cq, 0x7a8b, 0x05);
    if (scramble) {
        cq_writereg(&cq, EDIDFIFO0, 0x03);
        cq_writereg(&cq, EDIDCTRL0, 0xa8);
        cq_writereg(&cq, EDIDCTRL1, 0x20);
        cq_writereg(&cq, EDIDCTRL2, 0x00);
        cq_writereg(&cq, EDIDCTRL3, 0x80);
        cq_wait_clear(&cq, AKESTA, AKESTA_BUSY);
    }
    cq_mask(&cq, 0x1e02, 0x70, 0x70);
    cq_mask(&cq, 0x1034, 0x02, 0x02);
    cq_mask(&cq, 0x1e00, 0x01, 0x01);
    cq_writereg(&cq, VMUTECNT, VMUTECNT_LINEWIDTH_90);
    cq_delay(&cq, scramble ? 700 : 500);
    cq_writereg(&cq, HDCPEN, 0x00);
    if (exec() < 0) {
        dlog("bridge: failed to configure MN864729 mode\n");
        return -1;
    }
    return 0;
}

static void exec_mn864729_audio(const char *phase)
{
    int r = exec();

    if (r >= 0)
        return;
    if (!bridge_audio_err)
        bridge_audio_err = r;
    dprintf("bridge: MN864729 audio seq. %s failed (%d)\n", phase, r);
}

static void enable_mn864729_audio(void)
{
    cq_init(&cq, 4);
    cq_writereg(&cq, 0x70aa, 0x00);
    cq_writereg(&cq, 0x70af, 0x07);
    cq_writereg(&cq, 0x70a9, 0x5a);
    cq_mask(&cq, 0x70af, 0x06, 0x06);
    cq_mask(&cq, 0x70af, 0x02, 0x0f);
    cq_mask(&cq, 0x70b3, 0x02, 0x0f);
    cq_mask(&cq, 0x70ae, 0x80, 0xe0);
    cq_mask(&cq, 0x70ae, 0x01, 0x07);
    cq_mask(&cq, 0x70ac, 0x01, 0x21);
    cq_mask(&cq, 0x70ab, 0x80, 0x88);
    cq_mask(&cq, 0x70a9, 0x01, 0x01);
    exec_mn864729_audio("0");

    /*
     * Keep the audio queues independent so an error in an earlier queue
     * doesn't prevent the later InfoFrame and unmute writes from being
     * attempted. A failed queue does not identify a specific write or wait.
     */
    cq_init(&cq, 4);
    cq_writereg(&cq, 0x70b0, 0x01);
    cq_mask(&cq, 0x70b0, 0x00, 0xff);
    cq_mask(&cq, 0x70b1, 0x79, 0xff);
    cq_mask(&cq, 0x70b2, 0x00, 0xff);
    cq_mask(&cq, 0x70b3, 0x02, 0xff);
    cq_mask(&cq, 0x70b4, 0x0b, 0x0f);
    cq_mask(&cq, 0x70b5, 0x00, 0xff);
    cq_mask(&cq, 0x70b6, 0x00, 0xff);
    cq_writereg(&cq, 0x10f6, 0xff);
    cq_writereg(&cq, 0x7011, 0xa2);
    cq_wait_set(&cq, 0x10f6, 0xa2);
    exec_mn864729_audio("1a");

    cq_init(&cq, 4);
    cq_mask(&cq, 0x7267, 0x00, 0xff);
    cq_writereg(&cq, 0x7204, 0x10);
    cq_wait_clear(&cq, 0x7204, 0x10);
    exec_mn864729_audio("1b");

    cq_init(&cq, 4);
    cq_writereg(&cq, 0x10f6, 0xff);
    cq_mask(&cq, 0x7203, 0x10, 0x10);
    cq_writereg(&cq, 0x70a8, 0xc0);
    exec_mn864729_audio("1c");
}

int bridge_enable(const struct disp_mode *m)
{
    int r = 0;

    if (!variant)
        return BRIDGE_E_NOT_DETECTED;
    if (!icc.ok)
        return BRIDGE_E_NO_ICC;
    if (m) {
        if (!mode_ok(m))
            return BRIDGE_E_MODE;
        set_mode(m);
    }
    if (!has_mode) {
        dlog("bridge: mode not available\n");
        return BRIDGE_E_MODE;
    }
    if (enabled && variant == BRIDGE_MN86471A) {
        dlog("bridge: enable (already enabled, skip)\n");
        return 0;
    }
    bridge_audio_err = 0;
    dprintf("bridge: enable (mode: %d)\n", mode);

    if (variant == BRIDGE_MN86471A) {
        r = enable_mn86471a();
    } else {
        for (int attempt = 1; attempt <= BELIZE_ENABLE_ATTEMPTS; attempt++) {
            dprintf("bridge: Belize attempt %d/%d\n", attempt, BELIZE_ENABLE_ATTEMPTS);
            if (!enable_mn864729_video()) {
                r = 1;
                break;
            }
            if (!icc.ok)
                break;
            if (attempt < BELIZE_ENABLE_ATTEMPTS)
                d_mdelay(BELIZE_RETRY_DELAY_MS);
        }
        if (r) {
            r = 0;
            if (bridge_retrain_hook)
                bridge_retrain_hook();
            if (!d_opt("bridge_noaudio", 0))
                enable_mn864729_audio();
        } else {
            r = BRIDGE_E_VIDEO_B;
        }
    }
    if (!r)
        r = bridge_unmute();
    enabled = !r;
    dprintf("bridge: enable %s\n", r ? "failed" : "ok");
    return r;
}

/* ps4_bridge_disable + ps4_bridge_post_disable */
void bridge_disable(void)
{
    if (!variant || !icc.ok)
        return;
    if (enabled) {
        enabled = 0;
        cq_init(&cq, 4);
        cq_writereg(&cq, VMUTECNT, VMUTECNT_LINEWIDTH_90 | VMUTECNT_VMUTE_MUTE_NORMAL);
        cq_writereg(&cq, INFENA, 0x00);
        if (exec() < 0)
            dlog("bridge: failed to disable bridge\n");
    }
    if (!has_mode)
        return;
    cq_init(&cq, 4);
    cq_writereg(&cq, TSRST, TSRST_AVCSRST | TSRST_ENCSRST | TSRST_FIFOSRST |
                            TSRST_CCSRST | TSRST_HDCPSRST | TSRST_AUDSRST |
                            TSRST_VIFSRST);
    if (exec() < 0)
        dlog("bridge: failed to reset bridge in post_disable\n");
    mode = 0;
    has_mode = 0;
}

/* Forget the "enabled" state of a previous disp_init() run (sweeps). */
void bridge_reset_state(void)
{
    enabled = 0;
}

/* Unconditional disable + full TSRST, whatever state Orbis or an earlier
 * run left behind (option "bridgereset"). */
int bridge_force_reset(void)
{
    if (!variant || !icc.ok)
        return BRIDGE_E_NOT_DETECTED;
    enabled = 0;
    cq_init(&cq, 4);
    cq_writereg(&cq, VMUTECNT, VMUTECNT_LINEWIDTH_90 | VMUTECNT_VMUTE_MUTE_NORMAL);
    cq_writereg(&cq, INFENA, 0x00);
    cq_writereg(&cq, TSRST, TSRST_AVCSRST | TSRST_ENCSRST | TSRST_FIFOSRST |
                            TSRST_CCSRST | TSRST_HDCPSRST | TSRST_AUDSRST |
                            TSRST_VIFSRST);
    cq_delay(&cq, 10);
    cq_writereg(&cq, TSRST, 0x00);
    cq_delay(&cq, 10);
    if (exec() < 0) {
        dlog("bridge: force reset failed\n");
        return BRIDGE_E_PRE;
    }
    dlog("bridge: force reset done (mute, InfoFrames off, TSRST all -> 0)\n");
    return 0;
}

/* Video unmute / AV-mute off (option "unmute"): VMUTECNT = LINEWIDTH_90,
 * VMUTE off, CCVMUTE (bit 7) clear. */
int bridge_unmute(void)
{
    u8 v = 0xee;
    if (!variant || !icc.ok)
        return BRIDGE_E_NOT_DETECTED;
    cq_init(&cq, 4);
    cq_writereg(&cq, VMUTECNT, VMUTECNT_LINEWIDTH_90);
    if (exec() < 0) {
        dlog("bridge: unmute failed\n");
        return BRIDGE_E_VIDEO_B;
    }
    if (icc_i2c_read(&cq, VMUTECNT, &v, 1, TMO) < 0) {
        dlog("bridge: unmute readback failed\n");
        return BRIDGE_E_VIDEO_B;
    }
    dprintf("bridge: unmute: VMUTECNT=%02x\n", v);
    if (v & (VMUTECNT_VMUTE_MASK | VMUTECNT_CCVMUTE)) {
        dlog("bridge: unmute readback still muted\n");
        return BRIDGE_E_VIDEO_B;
    }
    return 0;
}

/* One line of the bridge registers that tell DP RX / HDMI TX state. */
void bridge_dump(const char *tag)
{
    static const u16 regs[] = { 0x6005, 0x6020, 0x60f8, 0x60f9, 0x6a01, 0x6a03, 0x1e00, 0x1e02,
                                TSYSCTRL, TSRST, VMUTECNT, 0x10f6, INFENA, 0x7204, 0x76e1, 0x76e2,
                                0x76e3 };
    char buf[256];
    int n = 0;

    if (!variant || !icc.ok)
        return;
    for (u32 i = 0; i < ARRAY_SIZE(regs); i++) {
        u8 v = 0;
        int r = icc_i2c_read(&cq, regs[i], &v, 1, TMO);
        if (r < 0)
            n += d_snprintf(buf + n, sizeof(buf) - n, " %04x=??", regs[i]);
        else
            n += d_snprintf(buf + n, sizeof(buf) - n, " %04x=%02x", regs[i], v);
        if (!icc.ok)
            break;
    }
    dprintf("bridge: [%s]%s\n", tag, buf);
}
