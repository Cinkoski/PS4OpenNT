/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * disp.c - disp_init(): one DP output of the Liverpool DCE8 through the
 * DP->HDMI bridge, sequenced like amdgpu's dce_v8_0 modeset
 * (crtc prepare/mode_set/commit, encoder prepare/mode_set/commit).
 */
#include "dpriv.h"
#include "bridge.h"

const struct disp_mode disp_mode_1080p60 = {
    .clock = 148500,
    .hdisplay = 1920, .hsync_start = 2008, .hsync_end = 2052, .htotal = 2200,
    .vdisplay = 1080, .vsync_start = 1084, .vsync_end = 1089, .vtotal = 1125,
    .flags = 0, .vic = 16, .refresh = 60,
};

const struct disp_mode disp_mode_720p60 = {
    .clock = 74250,
    .hdisplay = 1280, .hsync_start = 1390, .hsync_end = 1430, .htotal = 1650,
    .vdisplay = 720, .vsync_start = 725, .vsync_end = 730, .vtotal = 750,
    .flags = 0, .vic = 4, .refresh = 60,
};

unsigned int disp_devid;
void (*disp_stage_hook)(int stage, int err);
unsigned char *disp_boot_params;

/* Default scanout offset is chosen in gpu_fb_default_offset() (+256 MiB on >=512 MiB VRAM). */

static void stage(int s, int err)
{
    if (err || disp_verbose)
        dprintf("disp: stage %d %s (%d)\n", s, err ? "FAILED" : "ok", err);
    if (disp_stage_hook)
        disp_stage_hook(s, err);
}

/* PS4 Slim: the DPCD link status read through the bridge stays 00 even when
 * the TV shows the picture, so with the bridge a failed training or link
 * check is only a warning (option "strictlink" makes it an error again). */
int disp_link_unverified;
static int soft_link;

static void link_warn(const char *what, int err)
{
    disp_link_unverified = 1;
    dprintf("disp: WARN: %s (err %d) - ignored, the DPCD status of the bridge is not reliable; "
            "picture not verified by software\n", what, err);
}

static void retrain(void)
{
    dlog("disp: retraining DP link (bridge request)\n");
    int r = dp_link_train();
    if (r && soft_link)
        link_warn("DP retraining failed", r);
    else if (r)
        stage(DS_LINK, r);
}

static void encoder_disable(void)
{
    atom_dig_encoder(ATOM_ENCODER_CMD_DP_VIDEO_OFF, 0);
    if (dsp.dpcd_ok)
        dp_set_rx_power(0);
    atom_dig_transmitter(ATOM_TRANSMITTER_ACTION_DISABLE, 0, 0);
}

static void encoder_enable(void)
{
    u64 ms;
    atom_dig_encoder(ATOM_ENCODER_CMD_SETUP, 0);
    atom_dig_encoder(ATOM_ENCODER_CMD_SETUP_PANEL_MODE, 0);
    atom_dig_transmitter(ATOM_TRANSMITTER_ACTION_ENABLE, 0, 0);
    if (!d_opt_num("txdelay", &ms))
        ms = d_opt("phyreset", NULL) ? 50 : 0;
    if (ms) {
        dprintf("disp: %lu ms after transmitter ENABLE\n", ms);
        d_mdelay((u32)(ms > 5000 ? 5000 : ms));
    }
}

/* GPU DIG/DP/UNIPHY and bridge register snapshot. */
static void state_dump(const char *tag)
{
    if (disp_verbose) {
        dce8_dig_dump(tag);
        bridge_dump(tag);
    }
}

static void tp1_dump(void)
{
    state_dump("TP1");
}

/* orbisoff: stop every CRTC and the DP stream that Orbis left running. */
static void orbis_off(void)
{
    dlog("disp: orbisoff: blank + disable CRTC 0..5, DP VIDEO_OFF, transmitter DISABLE\n");
    for (int i = 0; i < 6; i++) {
        atom_crtc_blank(i, 1);
        atom_crtc_enable(i, 0);
    }
    atom_dig_encoder(ATOM_ENCODER_CMD_DP_VIDEO_OFF, 0);
    atom_dig_transmitter(ATOM_TRANSMITTER_ACTION_DISABLE, 0, 0);
    d_mdelay(20);
}

/* Colour bars (white, yellow, cyan, green, magenta, red, blue, black) so a
 * working link is obvious on the TV. */
static void fb_fill(u32 w, u32 h, u32 pitch)
{
    static const u32 bars[8] = { 0xffffffff, 0xffffff00, 0xff00ffff, 0xff00ff00,
                                 0xffff00ff, 0xffff0000, 0xff0000ff, 0xff000000 };
    volatile u32 *p = d_phys(dsp.fb_phys);
    if (!disp_verbose)
        return;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++)
            p[(u64)y * (pitch / 4) + x] = bars[x * 8 / w];
}

int disp_init(struct disp_fb *fb)
{
    const struct disp_mode *m = &disp_mode_1080p60;
    u64 v;
    int r, link_err = 0, bridge_err = 0;
    int use_bridge = !d_opt("nobridge", NULL);
    int bridge_first = use_bridge && d_opt("bridgefirst", NULL), bridge_up = 0;

    d_memset(fb, 0, sizeof(*fb));
    d_memset(&dsp, 0, sizeof(dsp));     /* disp_init() may be run again */
    d_heap_reset();
    bridge_reset_state();
    dp_tp1_hook = 0;
    disp_link_unverified = 0;
    soft_link = 0;
    if (d_opt_num("mode", &v) && v == 720)
        m = &disp_mode_720p60;
    dsp.mode = m;

    /* ---- GPU registers ---- */
    if (gpu_find()) {
        stage(DS_GPU, -1);
        return -DS_GPU;
    }
    stage(DS_GPU, 0);

    if (vbios_find()) {
        stage(DS_VBIOS, -1);
        return -DS_VBIOS;
    }
    stage(DS_VBIOS, 0);

    if (atom_setup()) {
        stage(DS_ATOM, -1);
        return -DS_ATOM;
    }
    stage(DS_ATOM, 0);

    /* ---- scanout buffer ---- */
    dsp.pitch_px = (m->hdisplay + 63) & ~63U;
    u64 off = gpu_fb_default_offset(dsp.fb_loc, (u64)dsp.pitch_px * 4 * m->vdisplay);
    if (d_opt_num("fboff", &v))
        off = v & ~0xfffUL;
    dsp.fb_phys = dsp.vram_phys + off;
    dsp.fb_mc = dsp.mc_base + off;
    fb->phys = dsp.fb_phys;
    fb->mc = dsp.fb_mc;
    fb->width = m->hdisplay;
    fb->height = m->vdisplay;
    fb->pitch = dsp.pitch_px * 4;
    fb->bpp = 32;
    dprintf("disp: fb phys %lx mc %lx %ux%u pitch %u\n", fb->phys, fb->mc, fb->width,
            fb->height, fb->pitch);
    if (dsp.fb_phys < disp_map_limit && (u64)fb->pitch * fb->height <= disp_map_limit - dsp.fb_phys)
        fb_fill(fb->width, fb->height, fb->pitch);
    else
        dlog("disp: fb above map limit, not cleared\n");

    /* ---- hw_init ---- */
    dsp.crtc = 0;
    if (d_opt_num("crtc", &v) && v < 6)
        dsp.crtc = (int)v;
    if (d_opt("noextclk", NULL)) {
        dlog("disp: noextclk: DP refclk from PPLL2 instead of the external clock\n");
        dsp.dp_extclk = 0;
    }
    dsp.pll_id = dsp.dp_extclk ? ATOM_PPLL_INVALID : ATOM_PPLL2;
    if (d_opt_num("pll", &v))
        dsp.pll_id = (u8)v;
    dprintf("disp: crtc %d pll %x dispclk %u0 kHz dp_extclk %u0 kHz devid %x\n", dsp.crtc,
            dsp.pll_id, dsp.dispclk, dsp.dp_extclk, disp_devid);
    dce8_vga_off();
    if (disp_verbose)
        dce8_pipes_dump("orbis");
    dce8_planes_off();
    if (disp_verbose)
        gpu_engines_dump("orbis");
    if (d_opt("orbisoff", NULL))
        orbis_off();
    if (d_opt("phyreset", NULL)) {
        dlog("disp: phyreset: transmitter DISABLE before INIT\n");
        atom_dig_transmitter(ATOM_TRANSMITTER_ACTION_DISABLE, 0, 0);
        d_mdelay(50);
    }
    if (disp_verbose)
        dce8_dig_dump("init");
    atom_dig_transmitter(ATOM_TRANSMITTER_ACTION_INIT, 0, 0);
    if (d_opt("phyreset", NULL))
        d_mdelay(50);
    atom_disp_eng_pll(dsp.dispclk);
    dce8_hpd_init();
    d_mdelay(20);
    dprintf("disp: hpd sense %d\n", dce8_hpd_sense());
    stage(DS_HWINIT, 0);

    if (use_bridge) {
        r = bridge_detect();
        dprintf("disp: bridge_detect %d\n", r);
        if (r < 0) {
            stage(DS_BRIDGE, r);
            bridge_err = r;
        }
    }

    /* ---- DP sink ---- */
    r = dp_get_dpcd();
    stage(DS_DPCD, r);
    dp_link_config();

    /* ---- encoder prepare + crtc prepare ---- */
    atom_scratch_lock(1);
    atom_crtc_source();
    dce8_program_fmt();
    atom_powergate(dsp.crtc, 0);
    atom_crtc_lock(dsp.crtc, 1);
    atom_crtc_blank(dsp.crtc, 1);
    atom_crtc_enable(dsp.crtc, 0);

    /* ---- crtc mode_set ---- */
    u32 dot, fbd, frac, refd, postd;
    dsp.adjusted_clock = atom_adjust_pll(m->clock);
    if (!dsp.adjusted_clock)
        dsp.adjusted_clock = m->clock;
    pll_compute(dsp.adjusted_clock, &dot, &fbd, &frac, &refd, &postd);
    atom_ss_disable();
    atom_program_pll(m->clock, refd, fbd, frac, postd);
    atom_crtc_dtd(dsp.crtc, m);
    dce8_set_base();
    atom_crtc_overscan(dsp.crtc);
    atom_crtc_scaler(dsp.crtc);
    dce8_cursor_off();

    /* ---- encoder mode_set ---- */
    encoder_disable();
    dce8_lb_format();

    /* ---- crtc commit ---- */
    atom_crtc_enable(dsp.crtc, 1);
    atom_crtc_blank(dsp.crtc, 0);
    dce8_load_lut();
    atom_crtc_lock(dsp.crtc, 0);
    if (disp_verbose)
        dce8_dump("crtc");
    r = dce8_crtc_running();
    dprintf("disp: crtc frames/50ms %d\n", r);
    stage(DS_CRTC, r ? 0 : -1);

    /* ---- bridge pre-enable, encoder commit, bridge enable ---- */
    if (use_bridge && !bridge_err) {
        if (disp_verbose)
            bridge_dump("before");
        if (d_opt("bridgereset", NULL))
            bridge_force_reset();
        r = bridge_pre_enable(m);
        dprintf("disp: bridge_pre_enable %d\n", r);
        if (r < 0) {
            stage(DS_BRIDGE, r);
            bridge_err = r;
        }
    }
    if (bridge_first && !bridge_err) {
        dlog("disp: bridgefirst: bridge video enable before DP training\n");
        r = bridge_enable(m);
        dprintf("disp: bridge_enable %d (audio %d)\n", r, bridge_audio_err);
        if (r < 0)
            bridge_err = r;
        bridge_up = 1;
    }
    encoder_enable();
    state_dump("pre-train");
    dp_tp1_hook = disp_verbose ? tp1_dump : 0;
    r = dp_link_train();
    dp_tp1_hook = 0;
    state_dump("post-train");
    atom_dig_encoder(ATOM_ENCODER_CMD_DP_VIDEO_ON, 0);
    atom_scratch_lock(0);
    soft_link = use_bridge && !bridge_err && !d_opt("strictlink", NULL);
    if (r && soft_link) {
        link_warn("DP link training failed", r);
        r = 0;
    }
    if (r)
        link_err = r;
    stage(DS_LINK, r);

    if (use_bridge && !bridge_err && !bridge_up) {
        bridge_retrain_hook = retrain;
        r = bridge_enable(m);
        bridge_retrain_hook = 0;
        dprintf("disp: bridge_enable %d (audio %d)\n", r, bridge_audio_err);
        if (r < 0)
            bridge_err = r;
    }
    if (use_bridge && !bridge_err && d_opt("unmute", NULL))
        bridge_unmute();
    if (use_bridge)
        stage(DS_BRIDGE, bridge_err);

    /* Success needs proof from the sink, whatever skipstatus/skiptrain did
     * (only a warning with the bridge, see soft_link). */
    d_mdelay(20);
    r = dp_verify("final");
    if (r && soft_link && !bridge_err) {
        link_warn("DPCD link check after bridge enable failed", r);
    } else if (r && !link_err) {
        link_err = -2;
        stage(DS_LINK, link_err);
    }
    soft_link = 0;
    gpu_quiesce();
    state_dump("final");
    if (disp_verbose) {
        dce8_dump("done");
        dce8_pipe_dump("done", dsp.crtc);
    }
    stage(DS_DONE, link_err || bridge_err ? -1 : 0);
    if (link_err)
        return -DS_LINK;
    if (bridge_err)
        return -DS_BRIDGE;
    return 0;
}
