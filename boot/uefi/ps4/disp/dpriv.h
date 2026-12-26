/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright 2007-8 Advanced Micro Devices, Inc.
 * Copyright 2008 Red Hat Inc.
 * Copyright 2014 Advanced Micro Devices, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */
/*
 * dpriv.h - internal state of the Liverpool/DCE8 display path (ps4/disp).
 * Ported from Linux amdgpu (atombios_crtc.c, atombios_encoders.c,
 * atombios_dp.c, amdgpu_pll.c, dce_v8_0.c) for one fixed DP output.
 */
#ifndef DISP_DPRIV_H
#define DISP_DPRIV_H

#include "atom_compat.h"
#include "atom.h"
#include "disp.h"

struct dstate {
    /* gpu.c */
    u64 mmio;                   /* register BAR, physical */
    u32 devid;
    int pci_b, pci_d, pci_f;    /* -1 when not visible */
    int pci_ecam;
    u8 *bios;
    u32 bios_size;
    const char *bios_src;
    u32 fb_loc, fb_off;         /* MC_VM_FB_LOCATION / MC_VM_FB_OFFSET */
    u64 vram_phys;              /* FB_OFFSET << 22 */
    u64 mc_base;                /* (FB_LOCATION & 0xffff) << 24 */

    /* atomdisp.c */
    struct card_info card;
    struct atom_context *ctx;
    u32 ref_freq, pll_out_min, pll_out_max, pll_in_min, pll_in_max;   /* 10 kHz */
    u32 dispclk, dp_extclk;                                             /* 10 kHz */
    u16 conn_obj, enc_obj;      /* full object ids */
    u8 conn_id, encoder_id;     /* object ids (OBJECT_ID_MASK) */
    u8 linkb, dig, aux_id, hpd; /* hpd: 0..5, 0xff none */
    u16 dev_tag;

    /* modeset */
    int crtc;
    u8 pll_id;
    u32 pll_flags, pll_ref_div, pll_post_div;
    u32 adjusted_clock;
    const struct disp_mode *mode;

    /* dp.c */
    u8 dpcd[16];
    int dpcd_ok;
    u32 lanes, dp_clock;        /* kHz */
    u8 train_set[4];
    u8 link_status[6];
    int train_ok;

    /* scanout */
    u64 fb_phys, fb_mc;
    u32 pitch_px;
};
extern struct dstate dsp;

/* gpu.c */
u32 dreg_rd(u32 reg);
void dreg_wr(u32 reg, u32 v);
int gpu_find(void);
int vbios_find(void);
u64 gpu_fb_default_offset(u32 fb_loc, u64 fb_bytes);
void gpu_quiesce(void);
void gpu_engines_dump(const char *tag);

/* atomdisp.c */
int atom_setup(void);
int atom_exec(int idx, void *args, int size);
int atom_cmd_rev(int idx, u8 *frev, u8 *crev);
void atom_scratch_lock(int lock);
void atom_powergate(int crtc, int on);
void atom_crtc_lock(int crtc, int lock);
void atom_crtc_enable(int crtc, int en);
void atom_crtc_blank(int crtc, int blank);
void atom_crtc_dtd(int crtc, const struct disp_mode *m);
void atom_crtc_overscan(int crtc);
void atom_crtc_scaler(int crtc);
void atom_crtc_source(void);
u32 atom_adjust_pll(u32 clock);
void atom_program_pll(u32 clock, u32 ref_div, u32 fb_div, u32 frac_fb_div, u32 post_div);
void atom_ss_disable(void);
void atom_disp_eng_pll(u32 dispclk);
void atom_dig_encoder(int action, int panel_mode);
void atom_dig_transmitter(int action, u8 lane_num, u8 lane_set);
int atom_aux(const u8 *send, int send_bytes, u8 *recv, int recv_size, u8 *ack);

/* dce8.c */
#define PLL_USE_REF_DIV   (1 << 1)
#define PLL_USE_POST_DIV  (1 << 3)
#define PLL_USE_FRAC_FB_DIV (1 << 10)
void pll_compute(u32 freq, u32 *dot_clock, u32 *fb_div, u32 *frac_fb_div,
                 u32 *ref_div, u32 *post_div);
void dce8_vga_off(void);
void dce8_hpd_init(void);
void dce8_set_base(void);
void dce8_load_lut(void);
void dce8_program_fmt(void);
void dce8_cursor_off(void);
void dce8_planes_off(void);
void dce8_pipe_dump(const char *tag, int pipe);
void dce8_pipes_dump(const char *tag);
void dce8_dump(const char *tag);
void dce8_dig_dump(const char *tag);
u32 dce8_dig_off(void);
void dce8_lb_format(void);
int dce8_crtc_running(void);
int dce8_hpd_sense(void);

/* dp.c */
int dp_aux_read(u32 addr, u8 *buf, int len);
int dp_aux_write(u32 addr, const u8 *buf, int len);
int dp_get_dpcd(void);
void dp_link_config(void);
int dp_link_train(void);
int dp_set_rx_power(int d0);
int dp_verify(const char *tag);
/* disp.c: set when a DP training/DPCD check failure was only a warning */
extern int disp_link_unverified;
extern void (*dp_tp1_hook)(void);

#endif
