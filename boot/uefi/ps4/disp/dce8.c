/*
 * SPDX-License-Identifier: MIT
 *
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
 * dce8.c - direct DCE8 register programming (dce_v8_0.c) and the PPLL
 * divider search (amdgpu_pll.c).
 */
#include "dpriv.h"

static const u32 crtc_offs[6] = { 0x0, 0x300, 0x2600, 0x2900, 0x2c00, 0x2f00 };
#define CR(reg) ((reg) + crtc_offs[dsp.crtc])

#define mmVGA_RENDER_CONTROL        0xc0
#define mmVGA_HDP_CONTROL           0xca
#define mmD1VGA_CONTROL             0xcc
#define mmD2VGA_CONTROL             0xce
#define mmD3VGA_CONTROL             0xf8
#define mmGRPH_ENABLE               0x1a00
#define mmGRPH_CONTROL              0x1a01
#define mmGRPH_LUT_10BIT_BYPASS     0x1a02
#define mmGRPH_SWAP_CNTL            0x1a03
#define mmGRPH_PRIMARY_SURFACE_ADDRESS 0x1a04
#define mmGRPH_SECONDARY_SURFACE_ADDRESS 0x1a05
#define mmGRPH_PITCH                0x1a06
#define mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH 0x1a07
#define mmGRPH_SECONDARY_SURFACE_ADDRESS_HIGH 0x1a08
#define mmGRPH_SURFACE_OFFSET_X     0x1a09
#define mmGRPH_SURFACE_OFFSET_Y     0x1a0a
#define mmGRPH_X_START              0x1a0b
#define mmGRPH_Y_START              0x1a0c
#define mmGRPH_X_END                0x1a0d
#define mmGRPH_Y_END                0x1a0e
#define mmINPUT_GAMMA_CONTROL       0x1a10
#define mmGRPH_UPDATE               0x1a11
#define mmGRPH_FLIP_CONTROL         0x1a12
#define mmGRPH_SURFACE_ADDRESS_INUSE 0x1a13
#define mmGRPH_SURFACE_ADDRESS_HIGH_INUSE 0x1a18
#define mmOVL_ENABLE                0x1a1c
#define mmOVL_CONTROL1              0x1a1d
#define mmOVL_SURFACE_ADDRESS       0x1a20
#define mmOVL_PITCH                 0x1a21
#define mmOVL_SURFACE_ADDRESS_HIGH  0x1a22
#define mmOVL_START                 0x1a25
#define mmOVL_END                   0x1a26
#define mmOVL_UPDATE                0x1a27
#define mmKEY_CONTROL               0x1a53
#define mmCUR_SURFACE_ADDRESS       0x1a67
#define mmCUR_SIZE                  0x1a68
#define mmCUR_SURFACE_ADDRESS_HIGH  0x1a69
#define mmCUR_POSITION              0x1a6a
#define mmPRESCALE_GRPH_CONTROL     0x1a2d
#define mmPRESCALE_OVL_CONTROL      0x1a31
#define mmINPUT_CSC_CONTROL         0x1a35
#define mmOUTPUT_CSC_CONTROL        0x1a3c
#define mmDEGAMMA_CONTROL           0x1a58
#define mmGAMUT_REMAP_CONTROL       0x1a59
#define mmCUR_CONTROL               0x1a66
#define mmCUR2_CONTROL              0x1a6f
#define mmDC_LUT_RW_MODE            0x1a78
#define mmDC_LUT_RW_INDEX           0x1a79
#define mmDC_LUT_30_COLOR           0x1a7c
#define mmDC_LUT_WRITE_EN_MASK      0x1a7e
#define mmDC_LUT_CONTROL            0x1a80
#define mmDC_LUT_BLACK_OFFSET_BLUE  0x1a81
#define mmDC_LUT_WHITE_OFFSET_BLUE  0x1a84
#define mmREGAMMA_CONTROL           0x1aa0
#define mmALPHA_CONTROL             0x1abc
#define mmLB_DATA_FORMAT            0x1ac0
#define mmLB_DESKTOP_HEIGHT         0x1ac3
#define mmSCL_MODE                  0x1b42
#define mmVIEWPORT_START            0x1b5c
#define mmVIEWPORT_SIZE             0x1b5d
#define mmBLND_CONTROL              0x1b6d
#define mmBLND_SM_CONTROL2          0x1b6e
#define mmBLND_V_UPDATE_LOCK        0x1b73
#define mmCRTC_H_TOTAL              0x1b80
#define mmCRTC_V_TOTAL              0x1b87
#define mmCRTC_CONTROL              0x1b9c
#define mmCRTC_BLANK_CONTROL        0x1b9d
#define mmCRTC_STATUS               0x1ba3
#define mmCRTC_STATUS_POSITION      0x1ba4
#define mmCRTC_STATUS_FRAME_COUNT   0x1ba6
#define mmCRTC_STEREO_CONTROL       0x1bae
#define mmMASTER_UPDATE_MODE        0x1bbe

/* BLND_CONTROL bitfields (DCE8): BLND_MODE 0=current pipe, 1=other, 2=blend. */
#define BLND_MODE_MASK              0x300U
#define BLND_ALPHA_MODE_MASK        0x30000U
#define BLND_ALPHA_MODE_CURRENT     0x20000U
#define BLND_MULTIPLIED_MODE        0x100000U
#define mmFMT_BIT_DEPTH_CONTROL     0x1bf2
#define mmDC_HPD1_INT_STATUS        0x1807
#define mmDC_HPD1_CONTROL           0x1809

/* ---------------- PLL dividers (amdgpu_pll_compute) ---------------- */

static u32 gcd(u32 a, u32 b)
{
    while (b) {
        u32 t = a % b;
        a = b;
        b = t;
    }
    return a ? a : 1;
}

#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define DIV_ROUND_CLOSEST(n, d) (((n) + (d) / 2) / (d))

static void reduce_ratio(u32 *nom, u32 *den, u32 nom_min, u32 den_min)
{
    u32 t = gcd(*nom, *den);
    *nom /= t;
    *den /= t;
    if (*nom < nom_min) {
        t = DIV_ROUND_UP(nom_min, *nom);
        *nom *= t;
        *den *= t;
    }
    if (*den < den_min) {
        t = DIV_ROUND_UP(den_min, *den);
        *nom *= t;
        *den *= t;
    }
}

static void get_fb_ref_div(u32 nom, u32 den, u32 post_div, u32 fb_div_max,
                           u32 ref_div_max, u32 *fb_div, u32 *ref_div)
{
    if (128 / post_div < ref_div_max)
        ref_div_max = 128 / post_div;
    u32 r = DIV_ROUND_CLOSEST(den, post_div);
    if (r < 1)
        r = 1;
    if (r > ref_div_max)
        r = ref_div_max;
    *ref_div = r;
    *fb_div = (u32)DIV_ROUND_CLOSEST((u64)nom * r * post_div, den);
    if (*fb_div > fb_div_max) {
        *ref_div = DIV_ROUND_CLOSEST(*ref_div * fb_div_max, *fb_div);
        *fb_div = fb_div_max;
    }
}

void pll_compute(u32 freq, u32 *dot_clock, u32 *fb_div_p, u32 *frac_fb_div_p,
                 u32 *ref_div_p, u32 *post_div_p)
{
    const u32 min_post = 2, max_post = 0x7f, min_ref = 2, max_ref = 0x3ff;
    const u32 min_fb = 4, max_fb = 0xfff;
    int frac = dsp.pll_flags & PLL_USE_FRAC_FB_DIV;
    u32 target = frac ? freq : freq / 10;
    u32 fb_div_min = min_fb, fb_div_max = max_fb;
    u32 post_div_min, post_div_max, post_div, ref_div_min, ref_div_max;
    u32 fb_div = 0, ref_div = 1, post_div_best, diff_best;
    u32 nom, den;

    if (frac) {
        fb_div_min *= 10;
        fb_div_max *= 10;
    }
    ref_div_min = dsp.pll_flags & PLL_USE_REF_DIV ? dsp.pll_ref_div : min_ref;
    ref_div_max = frac && (dsp.pll_flags & PLL_USE_REF_DIV) ? dsp.pll_ref_div : max_ref;
    if (dsp.pll_flags & PLL_USE_POST_DIV) {
        post_div_min = post_div_max = dsp.pll_post_div;
    } else {
        u32 vco_min = dsp.pll_out_min, vco_max = dsp.pll_out_max;
        if (frac) {
            vco_min *= 10;
            vco_max *= 10;
        }
        post_div_min = vco_min / target;
        if (target * post_div_min < vco_min)
            ++post_div_min;
        if (post_div_min < min_post)
            post_div_min = min_post;
        post_div_max = vco_max / target;
        if (target * post_div_max > vco_max)
            --post_div_max;
        if (post_div_max > max_post)
            post_div_max = max_post;
    }
    nom = target;
    den = dsp.ref_freq;
    reduce_ratio(&nom, &den, fb_div_min, post_div_min);
    post_div_best = post_div_max;
    diff_best = ~0U;
    for (post_div = post_div_min; post_div <= post_div_max; ++post_div) {
        get_fb_ref_div(nom, den, post_div, fb_div_max, ref_div_max, &fb_div, &ref_div);
        s64 d = (s64)target - (s64)((u64)dsp.ref_freq * fb_div / (ref_div * post_div));
        u32 diff = d < 0 ? -d : d;
        if (diff <= diff_best) {
            post_div_best = post_div;
            diff_best = diff;
        }
    }
    post_div = post_div_best;
    get_fb_ref_div(nom, den, post_div, fb_div_max, ref_div_max, &fb_div, &ref_div);
    reduce_ratio(&fb_div, &ref_div, fb_div_min, ref_div_min);
    if (frac && (fb_div % 10)) {
        u32 m = (9 - (fb_div % 10)) * 20 + 60;
        if (m > fb_div_min)
            fb_div_min = m;
        if (fb_div < fb_div_min) {
            u32 t = DIV_ROUND_UP(fb_div_min, fb_div);
            fb_div *= t;
            ref_div *= t;
        }
    }
    if (frac) {
        *fb_div_p = fb_div / 10;
        *frac_fb_div_p = fb_div % 10;
    } else {
        *fb_div_p = fb_div;
        *frac_fb_div_p = 0;
    }
    *dot_clock = (dsp.ref_freq * *fb_div_p * 10 + dsp.ref_freq * *frac_fb_div_p) /
                 (ref_div * post_div * 10);
    *ref_div_p = ref_div;
    *post_div_p = post_div;
    dprintf("disp: pll %u kHz -> %u0 kHz: fb %u.%u ref %u post %u\n", freq, *dot_clock,
            *fb_div_p, *frac_fb_div_p, ref_div, post_div);
}

/* ---------------- display engine ---------------- */

void dce8_vga_off(void)
{
    static const u32 vga[] = { mmD1VGA_CONTROL, mmD2VGA_CONTROL, mmD3VGA_CONTROL,
                               mmD3VGA_CONTROL + 1, mmD3VGA_CONTROL + 2, mmD3VGA_CONTROL + 3 };
    for (u32 i = 0; i < ARRAY_SIZE(vga); i++)
        dreg_wr(vga[i], dreg_rd(vga[i]) & ~1U);
    dreg_wr(mmVGA_HDP_CONTROL, dreg_rd(mmVGA_HDP_CONTROL) | 0x10);
    dreg_wr(mmVGA_RENDER_CONTROL, dreg_rd(mmVGA_RENDER_CONTROL) & ~0x30000U);
}

void dce8_hpd_init(void)
{
    for (int i = 0; i < 6; i++) {
        u32 r = mmDC_HPD1_CONTROL + 3 * i;
        dreg_wr(r, dreg_rd(r) | 0x10000000);
    }
}

int dce8_hpd_sense(void)
{
    if (dsp.hpd == 0xff)
        return -1;
    return !!(dreg_rd(mmDC_HPD1_INT_STATUS + 3 * dsp.hpd) & 2);
}

void dce8_program_fmt(void)
{
    dreg_wr(CR(mmFMT_BIT_DEPTH_CONTROL), 0x11);     /* truncate to 8 bpc */
}

static void dce8_blnd_single(u32 o)
{
    u32 blnd = dreg_rd(mmBLND_CONTROL + o);

    if (blnd & (BLND_MODE_MASK | BLND_MULTIPLIED_MODE))
        dreg_wr(mmBLND_CONTROL + o,
                (blnd & ~(BLND_MODE_MASK | BLND_ALPHA_MODE_MASK | BLND_MULTIPLIED_MODE)) |
                BLND_ALPHA_MODE_CURRENT);
    if (dreg_rd(mmBLND_SM_CONTROL2 + o))
        dreg_wr(mmBLND_SM_CONTROL2 + o, 0);
}

void dce8_cursor_off(void)
{
    dreg_wr(CR(mmCUR_CONTROL), 0);
    if (!d_opt("keepplanes", NULL) && dreg_rd(CR(mmCUR2_CONTROL)))
        dreg_wr(CR(mmCUR2_CONTROL), 0);
}

/*
 * Planes and blender of one display pipe as Orbis left them, in short lines:
 * the UART capture on the PS4 cuts lines at about 64 characters.
 * ADDR/INUSE are the programmed and the latched GRPH surface (MC address).
 */
void dce8_pipe_dump(const char *tag, int i)
{
    u32 o = crtc_offs[i], crtc = dreg_rd(mmCRTC_CONTROL + o), grph = dreg_rd(mmGRPH_ENABLE + o);
    u32 ovl = dreg_rd(mmOVL_ENABLE + o), cur = dreg_rd(mmCUR_CONTROL + o);
    u32 cur2 = dreg_rd(mmCUR2_CONTROL + o);

    if (!crtc && !grph && !ovl && !cur && !cur2) {
        dprintf("disp:[%s] p%d off\n", tag, i);
        return;
    }
    dprintf("disp:[%s] p%d CRTC %08x G %x %08x U %08x\n", tag, i, crtc, grph, dreg_rd(mmGRPH_CONTROL + o),
            dreg_rd(mmGRPH_UPDATE + o));
    dprintf("disp:[%s] p%d ADDR %x:%08x INUSE %x:%08x\n", tag, i, dreg_rd(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + o),
            dreg_rd(mmGRPH_PRIMARY_SURFACE_ADDRESS + o), dreg_rd(mmGRPH_SURFACE_ADDRESS_HIGH_INUSE + o),
            dreg_rd(mmGRPH_SURFACE_ADDRESS_INUSE + o));
    dprintf("disp:[%s] p%d PITCH %u OVL %x %08x U %08x\n", tag, i, dreg_rd(mmGRPH_PITCH + o), ovl,
            dreg_rd(mmOVL_CONTROL1 + o), dreg_rd(mmOVL_UPDATE + o));
    if (ovl)
        dprintf("disp:[%s] p%d OVL %x:%08x %08x-%08x\n", tag, i, dreg_rd(mmOVL_SURFACE_ADDRESS_HIGH + o),
                dreg_rd(mmOVL_SURFACE_ADDRESS + o), dreg_rd(mmOVL_START + o), dreg_rd(mmOVL_END + o));
    dprintf("disp:[%s] p%d CUR %08x %x:%08x KEY %08x\n", tag, i, cur, dreg_rd(mmCUR_SURFACE_ADDRESS_HIGH + o),
            dreg_rd(mmCUR_SURFACE_ADDRESS + o), dreg_rd(mmKEY_CONTROL + o));
    dprintf("disp:[%s] p%d BLND %08x SM %08x C2 %08x\n", tag, i, dreg_rd(mmBLND_CONTROL + o),
            dreg_rd(mmBLND_SM_CONTROL2 + o), cur2);
    dprintf("disp:[%s] p%d VP %08x SCL %08x LK %08x\n", tag, i, dreg_rd(mmVIEWPORT_SIZE + o),
            dreg_rd(mmSCL_MODE + o), dreg_rd(mmBLND_V_UPDATE_LOCK + o));
}

void dce8_pipes_dump(const char *tag)
{
    if (!dsp.mmio)
        return;
    for (int i = 0; i < 6; i++)
        dce8_pipe_dump(tag, i);
}

/*
 * Disable secondary pipes, overlays, cursors and multi-pipe blending left on
 * by Orbis. On the PS4 Slim, Orbis leaves pipe 1 powered with GRPH_ENABLE=1
 * scanning a 320x240 ARGB8888 surface in low RAM while BLND0 composites it
 * onto CRTC0. Skip power-gated pipes (all controls 0) and never touch *_UPDATE
 * lock registers. Opt-out: "keepplanes".
 */
void dce8_planes_off(void)
{
    if (d_opt("keepplanes", NULL)) {
        dlog("disp: keepplanes: secondary pipes and blender left alone\n");
        return;
    }
    /* Disable non-active powered pipes before switching the active blender. */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 6; i++) {
            if ((pass == 0) == (i == dsp.crtc))
                continue;
            u32 o = crtc_offs[i];
            u32 crtc = dreg_rd(mmCRTC_CONTROL + o);
            u32 grph = dreg_rd(mmGRPH_ENABLE + o);
            u32 ovl = dreg_rd(mmOVL_ENABLE + o);
            u32 cur = dreg_rd(mmCUR_CONTROL + o);
            u32 cur2 = dreg_rd(mmCUR2_CONTROL + o);
            u32 blnd0;

            if (!crtc && !grph && !ovl && !cur && !cur2)
                continue;
            blnd0 = dreg_rd(mmBLND_CONTROL + o);
            if (i != dsp.crtc && grph)
                dreg_wr(mmGRPH_ENABLE + o, 0);
            if (ovl)
                dreg_wr(mmOVL_ENABLE + o, 0);
            if (cur)
                dreg_wr(mmCUR_CONTROL + o, 0);
            if (cur2)
                dreg_wr(mmCUR2_CONTROL + o, 0);
            dce8_blnd_single(o);
            dprintf("disp: planes p%d G %x->%x BLND %08x->%08x\n", i, grph,
                    dreg_rd(mmGRPH_ENABLE + o), blnd0, dreg_rd(mmBLND_CONTROL + o));
        }
    }
}

void dce8_set_base(void)
{
    const struct disp_mode *m = dsp.mode;
    u64 mc = dsp.fb_mc;

    dreg_wr(CR(mmGRPH_FLIP_CONTROL), 0);
    dreg_wr(CR(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH), (u32)(mc >> 32));
    dreg_wr(CR(mmGRPH_SECONDARY_SURFACE_ADDRESS_HIGH), (u32)(mc >> 32));
    dreg_wr(CR(mmGRPH_PRIMARY_SURFACE_ADDRESS), (u32)mc & ~0xffU);
    dreg_wr(CR(mmGRPH_SECONDARY_SURFACE_ADDRESS), (u32)mc & ~0xffU);
    dreg_wr(CR(mmGRPH_CONTROL), 2 | (1 << 20));       /* 32bpp ARGB8888, linear aligned */
    dreg_wr(CR(mmGRPH_SWAP_CNTL), 0);
    dreg_wr(CR(mmGRPH_LUT_10BIT_BYPASS), dreg_rd(CR(mmGRPH_LUT_10BIT_BYPASS)) & ~0x100U);
    dreg_wr(CR(mmGRPH_SURFACE_OFFSET_X), 0);
    dreg_wr(CR(mmGRPH_SURFACE_OFFSET_Y), 0);
    dreg_wr(CR(mmGRPH_X_START), 0);
    dreg_wr(CR(mmGRPH_Y_START), 0);
    dreg_wr(CR(mmGRPH_X_END), m->hdisplay);
    dreg_wr(CR(mmGRPH_Y_END), m->vdisplay);
    dreg_wr(CR(mmGRPH_PITCH), dsp.pitch_px);
    dreg_wr(CR(mmGRPH_ENABLE), 1);
    dreg_wr(CR(mmLB_DESKTOP_HEIGHT), m->vdisplay);
    dreg_wr(CR(mmVIEWPORT_START), 0);
    dreg_wr(CR(mmVIEWPORT_SIZE), (u32)m->hdisplay << 16 | ((m->vdisplay + 1) & ~1U));
    dreg_wr(CR(mmMASTER_UPDATE_MODE), 0);
    if (!d_opt("keepplanes", NULL)) {
        dce8_blnd_single(crtc_offs[dsp.crtc]);
        if (dreg_rd(CR(mmOVL_ENABLE)))
            dreg_wr(CR(mmOVL_ENABLE), 0);
        if (dreg_rd(CR(mmCRTC_STEREO_CONTROL)) & 1U)
            dreg_wr(CR(mmCRTC_STEREO_CONTROL), 0);
    }
}

void dce8_load_lut(void)
{
    dreg_wr(CR(mmINPUT_CSC_CONTROL), 0);
    dreg_wr(CR(mmPRESCALE_GRPH_CONTROL), 0x10);
    dreg_wr(CR(mmPRESCALE_OVL_CONTROL), 0x10);
    dreg_wr(CR(mmINPUT_GAMMA_CONTROL), 0);
    dreg_wr(CR(mmDC_LUT_CONTROL), 0);
    for (int i = 0; i < 3; i++) {
        dreg_wr(CR(mmDC_LUT_BLACK_OFFSET_BLUE + i), 0);
        dreg_wr(CR(mmDC_LUT_WHITE_OFFSET_BLUE + i), 0xffff);
    }
    dreg_wr(CR(mmDC_LUT_RW_MODE), 0);
    dreg_wr(CR(mmDC_LUT_WRITE_EN_MASK), 7);
    dreg_wr(CR(mmDC_LUT_RW_INDEX), 0);
    for (u32 i = 0; i < 256; i++) {
        u32 v = (i * 257) >> 6;
        dreg_wr(CR(mmDC_LUT_30_COLOR), v << 20 | v << 10 | v);
    }
    dreg_wr(CR(mmDEGAMMA_CONTROL), 0);
    dreg_wr(CR(mmGAMUT_REMAP_CONTROL), 0);
    dreg_wr(CR(mmREGAMMA_CONTROL), 0);
    dreg_wr(CR(mmOUTPUT_CSC_CONTROL), 0);
    dreg_wr(CR(0x1a50), 0);
    dreg_wr(CR(mmALPHA_CONTROL), 2);
}

void dce8_lb_format(void)
{
    dreg_wr(CR(mmLB_DATA_FORMAT), 0);
}

/* Returns the number of frames the CRTC advanced in ~50 ms (0 = not running). */
int dce8_crtc_running(void)
{
    u32 a = dreg_rd(CR(mmCRTC_STATUS_FRAME_COUNT));
    d_mdelay(50);
    return (int)((dreg_rd(CR(mmCRTC_STATUS_FRAME_COUNT)) - a) & 0xffffff);
}

/* DIGx / DPx register block offset (amdgpu dce_v8_0 dig_offsets). */
u32 dce8_dig_off(void)
{
    static const u32 o[7] = { 0x0, 0x300, 0x2600, 0x2900, 0x2c00, 0x2f00, 0x3200 };
    return o[dsp.dig < 7 ? dsp.dig : 0];
}

/* DCIO_UNIPHYn block of the transmitter in use (n = PHY A..G). */
static u32 uniphy_base(int *n)
{
    switch (dsp.encoder_id) {
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY1: *n = 2 + dsp.linkb; break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY2: *n = 4 + dsp.linkb; break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY3: *n = 6; return 0x4df0;
    default: *n = dsp.linkb; break;
    }
    return 0x1980 + 0x10 * (u32)*n;
}

/* DIG front/back end, DP block and UNIPHY PHY registers of the output in use. */
void dce8_dig_dump(const char *tag)
{
    u32 o = dce8_dig_off(), u;
    int n;

    if (!dsp.mmio)
        return;
    dprintf("disp: [%s] DIG%u FE_CNTL %08x BE_CNTL %08x BE_EN %08x LANE_EN %08x\n", tag, dsp.dig,
            dreg_rd(0x1c00 + o), dreg_rd(0x1c50 + o), dreg_rd(0x1c51 + o), dreg_rd(0x1c8d + o));
    dprintf("disp: [%s] DP%u LINK_CNTL %08x PIXFMT %08x CONFIG %08x VID_STREAM %08x STEER %08x "
            "MSA_MISC %08x\n", tag, dsp.dig, dreg_rd(0x1cc0 + o), dreg_rd(0x1cc1 + o), dreg_rd(0x1cc2 + o),
            dreg_rd(0x1cc3 + o), dreg_rd(0x1cc4 + o), dreg_rd(0x1cc5 + o));
    dprintf("disp: [%s] DP%u DPHY_CNTL %08x TP_SEL %08x FAST_TRAIN %08x\n", tag, dsp.dig,
            dreg_rd(0x1cd0 + o), dreg_rd(0x1cd1 + o), dreg_rd(0x1cce + o));
    u = uniphy_base(&n);
    dprintf("disp: [%s] UNIPHY%c TX1 %08x TX2 %08x TX3 %08x TX4 %08x PWR %08x\n", tag, 'A' + n,
            dreg_rd(u), dreg_rd(u + 1), dreg_rd(u + 2), dreg_rd(u + 3), dreg_rd(u + 4));
    dprintf("disp: [%s] UNIPHY%c PLL_FBDIV %08x PLL_CTL1 %08x PLL_CTL2 %08x SS %08x %08x SYNC %08x\n", tag,
            'A' + n, dreg_rd(u + 5), dreg_rd(u + 6), dreg_rd(u + 7), dreg_rd(u + 8), dreg_rd(u + 9),
            dreg_rd(u + 10));
}

void dce8_dump(const char *tag)
{
    dprintf("disp: [%s] crtc%d CTRL %08x BLANK %08x STAT %08x POS %08x FRM %x HT %x VT %x\n",
            tag, dsp.crtc, dreg_rd(CR(mmCRTC_CONTROL)), dreg_rd(CR(mmCRTC_BLANK_CONTROL)),
            dreg_rd(CR(mmCRTC_STATUS)), dreg_rd(CR(mmCRTC_STATUS_POSITION)),
            dreg_rd(CR(mmCRTC_STATUS_FRAME_COUNT)), dreg_rd(CR(mmCRTC_H_TOTAL)),
            dreg_rd(CR(mmCRTC_V_TOTAL)));
    dprintf("disp: [%s] GRPH EN %x CTL %08x ADDR %x:%08x PITCH %u X/Y END %u/%u VP %08x\n",
            tag, dreg_rd(CR(mmGRPH_ENABLE)), dreg_rd(CR(mmGRPH_CONTROL)),
            dreg_rd(CR(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH)),
            dreg_rd(CR(mmGRPH_PRIMARY_SURFACE_ADDRESS)), dreg_rd(CR(mmGRPH_PITCH)),
            dreg_rd(CR(mmGRPH_X_END)), dreg_rd(CR(mmGRPH_Y_END)), dreg_rd(CR(mmVIEWPORT_SIZE)));
}
