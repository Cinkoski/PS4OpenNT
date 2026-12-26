/* SPDX-License-Identifier: GPL-3.0-or-later */
/* disprun.c - disp_init() with one STAGE line per stage, see checks.h */
#include "checks.h"
#include "../disp/dpriv.h"
#include "../disp/bridge.h"
#include "../disp/idt.h"

int dr_first_stage, dr_first_err, dr_bridge_ok, dr_last_stage, dr_unverified;
unsigned long dr_stage_ms;
void (*dr_stage_cb)(int stage, int err);

const char *dr_stage_name(int s)
{
    static const char *const n[] = { "-", "GPU", "VBIOS", "ATOM", "HWINIT", "DPCD", "CRTC",
                                     "LINK", "BRIDGE", "DONE" };
    return s >= 0 && s <= DS_DONE ? n[s] : "?";
}

static void detail(int s, char *b, u32 n)
{
    switch (s) {
    case DS_GPU:
        d_snprintf(b, n, "regs %#lx devid %#x pci %d:%d.%d%s FB_LOCATION=%08x FB_OFFSET=%08x",
                   dsp.mmio, dsp.devid, dsp.pci_b, dsp.pci_d, dsp.pci_f, dsp.pci_ecam ? " ecam" : "",
                   dsp.fb_loc, dsp.fb_off);
        break;
    case DS_VBIOS:
        d_snprintf(b, n, "source %s, %u bytes", dsp.bios_src ? dsp.bios_src : "none", dsp.bios_size);
        break;
    case DS_ATOM:
    case DS_HWINIT:
        d_snprintf(b, n, "dispclk %u0 kHz dp_extclk %u0 kHz conn %#x enc %#x dig %u linkb %u aux %u hpd %u",
                   dsp.dispclk, dsp.dp_extclk, dsp.conn_id, dsp.encoder_id, dsp.dig, dsp.linkb, dsp.aux_id,
                   dsp.hpd);
        break;
    case DS_DPCD:
        d_snprintf(b, n, "DPCD rev %02x max rate %02x max lanes %02x (ok %d)", dsp.dpcd[0], dsp.dpcd[1],
                   dsp.dpcd[2], dsp.dpcd_ok);
        break;
    case DS_CRTC:
        d_snprintf(b, n, "crtc %d pll %u clock %u kHz ref_div %u post_div %u mode %ux%u", dsp.crtc,
                   dsp.pll_id, dsp.adjusted_clock * 10, dsp.pll_ref_div, dsp.pll_post_div,
                   dsp.mode ? dsp.mode->hdisplay : 0, dsp.mode ? dsp.mode->vdisplay : 0);
        break;
    case DS_LINK:
        d_snprintf(b, n, "%u lanes @ %u kHz, trained %d, status %02x %02x %02x %02x %02x %02x, set %02x %02x",
                   dsp.lanes, dsp.dp_clock, dsp.train_ok, dsp.link_status[0], dsp.link_status[1],
                   dsp.link_status[2], dsp.link_status[3], dsp.link_status[4], dsp.link_status[5],
                   dsp.train_set[0], dsp.train_set[1]);
        break;
    case DS_BRIDGE:
        d_snprintf(b, n, "devid %#x i2c err %d st %02x %02x audio %d", disp_devid, bridge_cq_err,
                   bridge_cq_st[0], bridge_cq_st[1], bridge_audio_err);
        break;
    default:
        d_snprintf(b, n, "fb %#lx mc %#lx pitch %u px", dsp.fb_phys, dsp.fb_mc, dsp.pitch_px);
        break;
    }
}

static void hook(int s, int err)
{
    char b[160];

    if (dr_stage_ms)
        wd_arm(dr_stage_ms);
    detail(s, b, sizeof(b));
    dprintf("STAGE %d %s: %s (err %d; %s)\n", s, dr_stage_name(s),
            err ? "FAIL" : s == DS_LINK && disp_link_unverified ? "WARN (not verified, ignored)" : "OK", err, b);
    if (err && !dr_first_stage && s != DS_DONE) {
        dr_first_stage = s;
        dr_first_err = err;
    }
    if (s == DS_BRIDGE)
        dr_bridge_ok = !err;
    if (dr_stage_cb)
        dr_stage_cb(s, err);
}

int disp_run(const char *opts, struct disp_fb *fb)
{
    int r;

    dr_first_stage = dr_first_err = dr_bridge_ok = dr_last_stage = dr_unverified = 0;
    disp_cmdline = opts;
    disp_stage_hook = hook;
    dprintf("disp_init options [%s]%s\n", opts ? opts : "",
            dr_stage_ms ? ", watchdog per stage" : "");
    if (dr_stage_ms)
        wd_arm(dr_stage_ms);
    r = disp_init(fb);
    wd_disarm();
    disp_stage_hook = 0;
    dr_unverified = !r && disp_link_unverified;
    if (dr_unverified)
        dlog("DISPLAY: WARN: bridge up but DP link not confirmed (DPCD) - picture NOT verified by software, check the TV\n");
    if (r && !dr_first_stage) {
        dr_first_stage = -r;
        dr_first_err = r;
    }
    return r;
}
