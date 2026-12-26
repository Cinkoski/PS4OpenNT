/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright 2007-8 Advanced Micro Devices, Inc.
 * Copyright 2008 Red Hat Inc.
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
 * atomdisp.c - ATOM BIOS glue and the display command tables used by the
 * DCE8 DP modeset (ported from amdgpu_atombios.c, atombios_crtc.c,
 * atombios_encoders.c and atombios_dp.c).
 */
#include "dpriv.h"

#define mmBIOS_SCRATCH_0 0x5c9

static u32 card_reg_rd(struct card_info *c, u32 reg) { (void)c; return dreg_rd(reg); }
static void card_reg_wr(struct card_info *c, u32 reg, u32 v) { (void)c; dreg_wr(reg, v); }
static u32 card_bad_rd(struct card_info *c, u32 reg)
{
    (void)c;
    dprintf("disp: atom: unsupported MC/PLL read %x\n", reg);
    return 0;
}
static void card_bad_wr(struct card_info *c, u32 reg, u32 v)
{
    (void)c;
    dprintf("disp: atom: unsupported MC/PLL write %x=%x\n", reg, v);
}

static u32 atom_scratch[20 * 1024 / 4];

int atom_exec(int idx, void *args, int size)
{
    int r = amdgpu_atom_execute_table(dsp.ctx, idx, (u32 *)args, size);
    if (r)
        dprintf("disp: atom table %d failed %d\n", idx, r);
    return r;
}

int atom_cmd_rev(int idx, u8 *frev, u8 *crev)
{
    if (!amdgpu_atom_parse_cmd_header(dsp.ctx, idx, frev, crev)) {
        dprintf("disp: atom table %d missing\n", idx);
        return -1;
    }
    return 0;
}

static const u8 *data_table(int idx, u8 *frev, u8 *crev)
{
    u16 off;
    if (!amdgpu_atom_parse_data_header(dsp.ctx, idx, 0, frev, crev, &off))
        return 0;
    return dsp.bios + off;
}

static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }

static int parse_firmware_info(void)
{
    u8 frev, crev;
    const u8 *t = data_table(GetIndexIntoMasterTable(DATA, FirmwareInfo), &frev, &crev);
    if (!t)
        return -1;
    const ATOM_FIRMWARE_INFO *f1 = (const void *)t;
    const ATOM_FIRMWARE_INFO_V1_2 *f12 = (const void *)t;
    const ATOM_FIRMWARE_INFO_V2_1 *fi = (const void *)t;
    dsp.ref_freq = f1->usReferenceClock;
    dsp.pll_out_min = f12->ulMinPixelClockPLL_Output;
    dsp.pll_out_max = f1->ulMaxPixelClockPLL_Output;
    dsp.pll_in_min = f1->usMinPixelClockPLL_Input;
    dsp.pll_in_max = f1->usMaxPixelClockPLL_Input;
    if (!dsp.pll_out_min)
        dsp.pll_out_min = 64800;
    dsp.dispclk = frev >= 2 ? fi->ulDefaultDispEngineClkFreq : 0;
    if (dsp.dispclk < 53900)
        dsp.dispclk = 60000;
    else if (dsp.dispclk <= 60000)
        dsp.dispclk = 62500;
    dsp.dp_extclk = frev >= 2 ? fi->usUniphyDPModeExtClkFreq : 0;
    dprintf("disp: FirmwareInfo v%u.%u ref %u pll_out %u-%u dispclk %u dp_extclk %u (10kHz)\n",
            frev, crev, dsp.ref_freq, dsp.pll_out_min, dsp.pll_out_max, dsp.dispclk, dsp.dp_extclk);
    if (!dsp.ref_freq || !dsp.pll_out_max)
        return -1;
    return 0;
}

/* HPD pin from GPIO_Pin_LUT (amdgpu_atombios_lookup_gpio + get_hpd_info_from_gpio) */
static u8 hpd_from_gpio(u8 gpio_id)
{
    u8 frev, crev;
    u16 size, off;
    int idx = GetIndexIntoMasterTable(DATA, GPIO_Pin_LUT);
    if (!amdgpu_atom_parse_data_header(dsp.ctx, idx, &size, &frev, &crev, &off))
        return 0xff;
    const u8 *t = dsp.bios + off;
    for (u32 o = 4; o + 4 <= size; o += 4) {
        if (t[o + 3] != gpio_id)
            continue;
        switch (t[o + 2]) {
        case 0: return 0;
        case 8: return 1;
        case 16: return 2;
        case 24: return 3;
        case 26: return 4;
        case 28: return 5;
        }
        return 0xff;
    }
    return 0xff;
}

static void connector_records(u16 conn_obj, const u8 *hdr)
{
    const u8 *tbl = hdr + rd16(hdr + 6);
    for (int i = 0; i < tbl[0]; i++) {
        const u8 *o = tbl + 4 + i * 8;
        if (rd16(o) != conn_obj)
            continue;
        const u8 *r = hdr + rd16(o + 4);
        for (int n = 0; n < 32 && r[0] != 0xff && r[1]; n++, r += r[1]) {
            if (r[0] == ATOM_I2C_RECORD_TYPE)
                dsp.aux_id = r[2];
            else if (r[0] == ATOM_HPD_INT_RECORD_TYPE)
                dsp.hpd = hpd_from_gpio(r[2]);
        }
        return;
    }
}

static int parse_objects(void)
{
    u8 frev, crev;
    const u8 *hdr = data_table(GetIndexIntoMasterTable(DATA, Object_Header), &frev, &crev);
    if (!hdr)
        return -1;
    u16 dev_support = rd16(hdr + 4);
    const u8 *pt = hdr + rd16(hdr + 14);
    const u8 *p = pt + 4;
    int best = -1;
    u64 want = 0;
    int have_want = d_opt_num("path", &want);
    for (int i = 0; i < pt[0] && i < 16; i++) {
        u16 tag = rd16(p), size = rd16(p + 2), conn = rd16(p + 4);
        u16 enc = 0;
        for (int g = 0; g < (size - 8) / 2; g++) {
            u16 id = rd16(p + 8 + 2 * g);
            if (((id & OBJECT_TYPE_MASK) >> OBJECT_TYPE_SHIFT) == GRAPH_OBJECT_TYPE_ENCODER)
                enc = id;
        }
        u8 cid = conn & OBJECT_ID_MASK;
        dprintf("disp: path %d: dev %04x conn %04x enc %04x%s\n", i, tag, conn, enc,
                (dev_support & tag) ? "" : " (unsupported)");
        int score = !enc ? -1 : !(dev_support & tag) ? 0 :
                    cid == CONNECTOR_OBJECT_ID_DISPLAYPORT ? 3 : 2;
        if (have_want)
            score = (u64)i == want && enc ? 9 : -1;
        if (score > best) {
            best = score;
            dsp.dev_tag = tag;
            dsp.conn_obj = conn;
            dsp.enc_obj = enc;
        }
        if (!size)
            break;
        p += size;
    }
    if (best < 0)
        return -1;
    dsp.conn_id = dsp.conn_obj & OBJECT_ID_MASK;
    dsp.encoder_id = dsp.enc_obj & OBJECT_ID_MASK;
    dsp.linkb = ((dsp.enc_obj & ENUM_ID_MASK) >> ENUM_ID_SHIFT) == 2;
    if (d_opt("linkb", NULL))
        dsp.linkb = !dsp.linkb;     /* try the other link of the UNIPHY pair */
    switch (dsp.encoder_id) {
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY: dsp.dig = dsp.linkb ? 1 : 0; break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY1: dsp.dig = dsp.linkb ? 3 : 2; break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY2: dsp.dig = dsp.linkb ? 5 : 4; break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY3: dsp.dig = 6; break;
    default:
        dprintf("disp: unexpected encoder %02x\n", dsp.encoder_id);
        dsp.dig = 0;
    }
    dsp.aux_id = 0;
    dsp.hpd = 0xff;
    connector_records(dsp.conn_obj, hdr);
    u64 v;
    if (d_opt_num("dig", &v))
        dsp.dig = v;
    if (d_opt_num("aux", &v))
        dsp.aux_id = v;
    if (d_opt_num("hpd", &v))
        dsp.hpd = v;
    dprintf("disp: using conn %02x enc %02x link%c dig %u aux %02x hpd %d\n",
            dsp.conn_id, dsp.encoder_id, dsp.linkb ? 'B' : 'A', dsp.dig, dsp.aux_id,
            dsp.hpd == 0xff ? -1 : dsp.hpd);
    return 0;
}

int atom_setup(void)
{
    dsp.card.reg_read = card_reg_rd;
    dsp.card.reg_write = card_reg_wr;
    dsp.card.mc_read = card_bad_rd;
    dsp.card.mc_write = card_bad_wr;
    dsp.card.pll_read = card_bad_rd;
    dsp.card.pll_write = card_bad_wr;
    dsp.ctx = amdgpu_atom_parse(&dsp.card, dsp.bios, dsp.bios_size);
    if (!dsp.ctx)
        return -1;
    dsp.ctx->scratch = atom_scratch;
    dsp.ctx->scratch_size_bytes = sizeof(atom_scratch);

    u32 s2 = dreg_rd(mmBIOS_SCRATCH_0 + 2), s6 = dreg_rd(mmBIOS_SCRATCH_0 + 6);
    s2 &= ~(ATOM_S2_VRI_BRIGHT_ENABLE | ATOM_S2_DEVICE_DPMS_STATE);
    s6 |= ATOM_S6_ACC_BLOCK_DISPLAY_SWITCH;
    dreg_wr(mmBIOS_SCRATCH_0 + 2, s2);
    dreg_wr(mmBIOS_SCRATCH_0 + 6, s6);

    if (d_opt("asicinit", 0)) {
        dprintf("disp: running ASIC_Init (asicinit)\n");
        amdgpu_atom_asic_init(dsp.ctx);
    }
    if (parse_firmware_info() || parse_objects())
        return -1;
    return 0;
}

void atom_scratch_lock(int lock)
{
    u32 s6 = dreg_rd(mmBIOS_SCRATCH_0 + 6);
    if (lock) {
        s6 |= ATOM_S6_CRITICAL_STATE;
        s6 &= ~ATOM_S6_ACC_MODE;
    } else {
        s6 &= ~ATOM_S6_CRITICAL_STATE;
        s6 |= ATOM_S6_ACC_MODE;
    }
    dreg_wr(mmBIOS_SCRATCH_0 + 6, s6);
}

/* ---------------- CRTC ---------------- */

void atom_powergate(int crtc, int on)
{
    ENABLE_DISP_POWER_GATING_PS_ALLOCATION a;
    d_memset(&a, 0, sizeof(a));
    a.ucDispPipeId = crtc;
    a.ucEnable = on ? ATOM_ENABLE : ATOM_DISABLE;
    atom_exec(GetIndexIntoMasterTable(COMMAND, EnableDispPowerGating), &a, sizeof(a));
}

void atom_crtc_lock(int crtc, int lock)
{
    ENABLE_CRTC_PS_ALLOCATION a;
    d_memset(&a, 0, sizeof(a));
    a.ucCRTC = crtc;
    a.ucEnable = lock;
    atom_exec(GetIndexIntoMasterTable(COMMAND, UpdateCRTC_DoubleBufferRegisters), &a, sizeof(a));
}

void atom_crtc_enable(int crtc, int en)
{
    ENABLE_CRTC_PS_ALLOCATION a;
    d_memset(&a, 0, sizeof(a));
    a.ucCRTC = crtc;
    a.ucEnable = en;
    atom_exec(GetIndexIntoMasterTable(COMMAND, EnableCRTC), &a, sizeof(a));
}

void atom_crtc_blank(int crtc, int blank)
{
    BLANK_CRTC_PS_ALLOCATION a;
    d_memset(&a, 0, sizeof(a));
    a.ucCRTC = crtc;
    a.ucBlanking = blank;
    atom_exec(GetIndexIntoMasterTable(COMMAND, BlankCRTC), &a, sizeof(a));
}

void atom_crtc_dtd(int crtc, const struct disp_mode *m)
{
    SET_CRTC_USING_DTD_TIMING_PARAMETERS a;
    u16 misc = 0;
    d_memset(&a, 0, sizeof(a));
    a.usH_Size = m->hdisplay;
    a.usH_Blanking_Time = m->htotal - m->hdisplay;
    a.usV_Size = m->vdisplay;
    a.usV_Blanking_Time = m->vtotal - m->vdisplay;
    a.usH_SyncOffset = m->hsync_start - m->hdisplay;
    a.usH_SyncWidth = m->hsync_end - m->hsync_start;
    a.usV_SyncOffset = m->vsync_start - m->vdisplay;
    a.usV_SyncWidth = m->vsync_end - m->vsync_start;
    if (m->flags & DISP_MODE_F_NVSYNC)
        misc |= ATOM_VSYNC_POLARITY;
    if (m->flags & DISP_MODE_F_NHSYNC)
        misc |= ATOM_HSYNC_POLARITY;
    if (m->flags & DISP_MODE_F_INTERLACE)
        misc |= ATOM_INTERLACE;
    a.susModeMiscInfo.usAccess = misc;
    a.ucCRTC = crtc;
    atom_exec(GetIndexIntoMasterTable(COMMAND, SetCRTC_UsingDTDTiming), &a, sizeof(a));
}

void atom_crtc_overscan(int crtc)
{
    SET_CRTC_OVERSCAN_PS_ALLOCATION a;
    d_memset(&a, 0, sizeof(a));
    a.ucCRTC = crtc;
    atom_exec(GetIndexIntoMasterTable(COMMAND, SetCRTC_OverScan), &a, sizeof(a));
}

void atom_crtc_scaler(int crtc)
{
    ENABLE_SCALER_PS_ALLOCATION a;
    d_memset(&a, 0, sizeof(a));
    a.ucScaler = crtc;
    a.ucEnable = ATOM_SCALER_DISABLE;
    atom_exec(GetIndexIntoMasterTable(COMMAND, EnableScaler), &a, sizeof(a));
}

static const u8 dig_enc_ids[7] = {
    ASIC_INT_DIG1_ENCODER_ID, ASIC_INT_DIG2_ENCODER_ID, ASIC_INT_DIG3_ENCODER_ID,
    ASIC_INT_DIG4_ENCODER_ID, ASIC_INT_DIG5_ENCODER_ID, ASIC_INT_DIG6_ENCODER_ID,
    ASIC_INT_DIG7_ENCODER_ID,
};

void atom_crtc_source(void)
{
    union {
        SELECT_CRTC_SOURCE_PARAMETERS v1;
        SELECT_CRTC_SOURCE_PARAMETERS_V2 v2;
        SELECT_CRTC_SOURCE_PARAMETERS_V3 v3;
    } a;
    u8 frev, crev;
    int idx = GetIndexIntoMasterTable(COMMAND, SelectCRTC_Source);
    if (atom_cmd_rev(idx, &frev, &crev))
        return;
    d_memset(&a, 0, sizeof(a));
    switch (crev) {
    case 2:
        a.v2.ucCRTC = dsp.crtc;
        a.v2.ucEncoderID = dig_enc_ids[dsp.dig % 7];
        a.v2.ucEncodeMode = ATOM_ENCODER_MODE_DP;
        break;
    case 3:
        a.v3.ucCRTC = dsp.crtc;
        a.v3.ucEncoderID = dig_enc_ids[dsp.dig % 7];
        a.v3.ucEncodeMode = ATOM_ENCODER_MODE_DP;
        a.v3.ucDstBpc = PANEL_8BIT_PER_COLOR;
        break;
    default:
        dprintf("disp: SelectCRTC_Source v%u.%u unsupported\n", frev, crev);
        return;
    }
    atom_exec(idx, &a, sizeof(a));
}

/* ---------------- PLL ---------------- */

u32 atom_adjust_pll(u32 clock)
{
    union {
        ADJUST_DISPLAY_PLL_PS_ALLOCATION v1;
        ADJUST_DISPLAY_PLL_PS_ALLOCATION_V3 v3;
    } a;
    u8 frev, crev;
    u32 adjusted = clock;
    int idx = GetIndexIntoMasterTable(COMMAND, AdjustDisplayPll);
    dsp.pll_flags = PLL_USE_FRAC_FB_DIV;
    if (atom_cmd_rev(idx, &frev, &crev))
        return adjusted;
    d_memset(&a, 0, sizeof(a));
    switch (crev) {
    case 1:
    case 2:
        a.v1.usPixelClock = clock / 10;
        a.v1.ucTransmitterID = dsp.encoder_id;
        a.v1.ucEncodeMode = ATOM_ENCODER_MODE_DP;
        atom_exec(idx, &a, sizeof(a));
        adjusted = a.v1.usPixelClock * 10;
        break;
    case 3:
        a.v3.sInput.usPixelClock = dsp.dp_clock / 10;
        a.v3.sInput.ucTransmitterID = dsp.encoder_id;
        a.v3.sInput.ucEncodeMode = ATOM_ENCODER_MODE_DP;
        a.v3.sInput.ucDispPllConfig = DISPPLL_CONFIG_COHERENT_MODE;
        atom_exec(idx, &a, sizeof(a));
        adjusted = a.v3.sOutput.ulDispPllFreq * 10;
        if (a.v3.sOutput.ucRefDiv) {
            dsp.pll_flags |= PLL_USE_REF_DIV;
            dsp.pll_ref_div = a.v3.sOutput.ucRefDiv;
        }
        if (a.v3.sOutput.ucPostDiv) {
            dsp.pll_flags |= PLL_USE_POST_DIV;
            dsp.pll_post_div = a.v3.sOutput.ucPostDiv;
        }
        break;
    default:
        dprintf("disp: AdjustDisplayPll v%u.%u unsupported\n", frev, crev);
    }
    dprintf("disp: adjust_pll v%u.%u: %u -> %u kHz flags %x ref %u post %u\n", frev, crev,
            clock, adjusted, dsp.pll_flags, dsp.pll_ref_div, dsp.pll_post_div);
    return adjusted;
}

void atom_ss_disable(void)
{
    ENABLE_SPREAD_SPECTRUM_ON_PPLL_V3 a;
    if (dsp.pll_id == ATOM_PPLL_INVALID)
        return;
    d_memset(&a, 0, sizeof(a));
    a.ucSpreadSpectrumType = dsp.pll_id == ATOM_PPLL1 ? ATOM_PPLL_SS_TYPE_V3_P1PLL :
                             dsp.pll_id == ATOM_PPLL2 ? ATOM_PPLL_SS_TYPE_V3_P2PLL :
                             ATOM_PPLL_SS_TYPE_V3_DCPLL;
    a.ucEnable = ATOM_DISABLE;
    atom_exec(GetIndexIntoMasterTable(COMMAND, EnableSpreadSpectrumOnPPLL), &a, sizeof(a));
}

union set_pixel_clock {
    SET_PIXEL_CLOCK_PS_ALLOCATION base;
    PIXEL_CLOCK_PARAMETERS_V3 v3;
    PIXEL_CLOCK_PARAMETERS_V5 v5;
    PIXEL_CLOCK_PARAMETERS_V6 v6;
    PIXEL_CLOCK_PARAMETERS_V7 v7;
};

void atom_program_pll(u32 clock, u32 ref_div, u32 fb_div, u32 frac_fb_div, u32 post_div)
{
    union set_pixel_clock a;
    u8 frev, crev;
    int idx = GetIndexIntoMasterTable(COMMAND, SetPixelClock);
    if (atom_cmd_rev(idx, &frev, &crev))
        return;
    d_memset(&a, 0, sizeof(a));
    switch (crev) {
    case 3:
        a.v3.usPixelClock = clock / 10;
        a.v3.usRefDiv = ref_div;
        a.v3.usFbDiv = fb_div;
        a.v3.ucFracFbDiv = frac_fb_div;
        a.v3.ucPostDiv = post_div;
        a.v3.ucPpll = dsp.pll_id;
        a.v3.ucMiscInfo = dsp.crtc == 1 ? PIXEL_CLOCK_MISC_CRTC_SEL_CRTC2 : PIXEL_CLOCK_MISC_CRTC_SEL_CRTC1;
        a.v3.ucTransmitterId = dsp.encoder_id;
        a.v3.ucEncoderMode = ATOM_ENCODER_MODE_DP;
        break;
    case 5:
        a.v5.ucCRTC = dsp.crtc;
        a.v5.usPixelClock = clock / 10;
        a.v5.ucRefDiv = ref_div;
        a.v5.usFbDiv = fb_div;
        a.v5.ulFbDivDecFrac = frac_fb_div * 100000;
        a.v5.ucPostDiv = post_div;
        a.v5.ucPpll = dsp.pll_id;
        a.v5.ucTransmitterID = dsp.encoder_id;
        a.v5.ucEncoderMode = ATOM_ENCODER_MODE_DP;
        break;
    case 6:
        a.v6.ulDispEngClkFreq = (u32)dsp.crtc << 24 | (clock / 10);
        a.v6.ucRefDiv = ref_div;
        a.v6.usFbDiv = fb_div;
        a.v6.ulFbDivDecFrac = frac_fb_div * 100000;
        a.v6.ucPostDiv = post_div;
        a.v6.ucPpll = dsp.pll_id;
        a.v6.ucTransmitterID = dsp.encoder_id;
        a.v6.ucEncoderMode = ATOM_ENCODER_MODE_DP;
        break;
    case 7:
        a.v7.ulPixelClock = clock * 10;
        a.v7.ucCRTC = dsp.crtc;
        a.v7.ucTransmitterID = dsp.encoder_id;
        a.v7.ucEncoderMode = ATOM_ENCODER_MODE_DP;
        a.v7.ucPpll = dsp.pll_id;
        break;
    default:
        dprintf("disp: SetPixelClock v%u.%u unsupported\n", frev, crev);
        return;
    }
    dprintf("disp: SetPixelClock v%u.%u crtc %d pll %x clk %u ref %u fb %u.%u post %u\n",
            frev, crev, dsp.crtc, dsp.pll_id, clock, ref_div, fb_div, frac_fb_div, post_div);
    atom_exec(idx, &a, sizeof(a));
}

void atom_disp_eng_pll(u32 dispclk)
{
    union set_pixel_clock a;
    u8 frev, crev;
    int idx = GetIndexIntoMasterTable(COMMAND, SetPixelClock);
    if (atom_cmd_rev(idx, &frev, &crev))
        return;
    d_memset(&a, 0, sizeof(a));
    switch (crev) {
    case 5:
        a.v5.ucCRTC = ATOM_CRTC_INVALID;
        a.v5.usPixelClock = dispclk;
        a.v5.ucPpll = ATOM_DCPLL;
        break;
    case 6:
        a.v6.ulDispEngClkFreq = dispclk;
        a.v6.ucPpll = ATOM_EXT_PLL1;
        break;
    default:
        dprintf("disp: disp_eng_pll: SetPixelClock v%u.%u unsupported\n", frev, crev);
        return;
    }
    atom_exec(idx, &a, sizeof(a));
}

/* ---------------- DIG encoder / UNIPHY transmitter ---------------- */

void atom_dig_encoder(int action, int panel_mode)
{
    union {
        DIG_ENCODER_CONTROL_PARAMETERS_V3 v3;
        DIG_ENCODER_CONTROL_PARAMETERS_V4 v4;
        DIG_ENCODER_CONTROL_PARAMETERS_V5 v5;
    } a;
    u8 frev, crev;
    u32 pclk = dsp.mode->clock;
    int idx = GetIndexIntoMasterTable(COMMAND, DIGxEncoderControl);
    if (atom_cmd_rev(idx, &frev, &crev))
        return;
    d_memset(&a, 0, sizeof(a));
    switch (crev) {
    case 2:
    case 3:
        a.v3.ucAction = action;
        a.v3.usPixelClock = pclk / 10;
        if (action == ATOM_ENCODER_CMD_SETUP_PANEL_MODE)
            a.v3.ucPanelMode = panel_mode;
        else
            a.v3.ucEncoderMode = ATOM_ENCODER_MODE_DP;
        a.v3.ucLaneNum = dsp.lanes;
        if (dsp.dp_clock == 270000)
            a.v3.acConfig.ucDPLinkRate = 1;
        a.v3.acConfig.ucDigSel = dsp.dig;
        a.v3.ucBitPerColor = PANEL_8BIT_PER_COLOR;
        break;
    case 4:
        a.v4.ucAction = action;
        a.v4.usPixelClock = pclk / 10;
        if (action == ATOM_ENCODER_CMD_SETUP_PANEL_MODE)
            a.v4.ucPanelMode = panel_mode;
        else
            a.v4.ucEncoderMode = ATOM_ENCODER_MODE_DP;
        a.v4.ucLaneNum = dsp.lanes;
        a.v4.acConfig.ucDPLinkRate = dsp.dp_clock == 540000 ? 2 : dsp.dp_clock == 324000 ? 3 :
                                     dsp.dp_clock == 270000 ? 1 : 0;
        a.v4.acConfig.ucDigSel = dsp.dig;
        a.v4.ucBitPerColor = PANEL_8BIT_PER_COLOR;
        a.v4.ucHPD_ID = dsp.hpd == 0xff ? 0 : dsp.hpd + 1;
        break;
    case 5:
        switch (action) {
        case ATOM_ENCODER_CMD_SETUP_PANEL_MODE:
            a.v5.asDPPanelModeParam.ucAction = action;
            a.v5.asDPPanelModeParam.ucPanelMode = panel_mode;
            a.v5.asDPPanelModeParam.ucDigId = dsp.dig;
            break;
        case ATOM_ENCODER_CMD_STREAM_SETUP:
            a.v5.asStreamParam.ucAction = action;
            a.v5.asStreamParam.ucDigId = dsp.dig;
            a.v5.asStreamParam.ucDigMode = ATOM_ENCODER_MODE_DP;
            a.v5.asStreamParam.ucLaneNum = dsp.lanes;
            a.v5.asStreamParam.ulPixelClock = pclk / 10;
            a.v5.asStreamParam.ucBitPerColor = PANEL_8BIT_PER_COLOR;
            a.v5.asStreamParam.ucLinkRateIn270Mhz = dsp.dp_clock / 27000;
            break;
        default:
            a.v5.asCmdParam.ucAction = action;
            a.v5.asCmdParam.ucDigId = dsp.dig;
        }
        break;
    default:
        dprintf("disp: DIGxEncoderControl v%u.%u unsupported\n", frev, crev);
        return;
    }
    atom_exec(idx, &a, sizeof(a));
}

void atom_dig_transmitter(int action, u8 lane_num, u8 lane_set)
{
    union {
        DIG_TRANSMITTER_CONTROL_PARAMETERS_V3 v3;
        DIG_TRANSMITTER_CONTROL_PARAMETERS_V4 v4;
        DIG_TRANSMITTER_CONTROL_PARAMETERS_V1_5 v5;
        DIG_TRANSMITTER_CONTROL_PARAMETERS_V1_6 v6;
    } a;
    u8 frev, crev, phy = 0, tsel = 0;
    int dig = action == ATOM_TRANSMITTER_ACTION_INIT ? 0 : dsp.dig;
    int idx = GetIndexIntoMasterTable(COMMAND, UNIPHYTransmitterControl);
    if (atom_cmd_rev(idx, &frev, &crev))
        return;
    switch (dsp.encoder_id) {
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY:
        phy = dsp.linkb ? ATOM_PHY_ID_UNIPHYB : ATOM_PHY_ID_UNIPHYA;
        tsel = 0;
        break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY1:
        phy = dsp.linkb ? ATOM_PHY_ID_UNIPHYD : ATOM_PHY_ID_UNIPHYC;
        tsel = 1;
        break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY2:
        phy = dsp.linkb ? ATOM_PHY_ID_UNIPHYF : ATOM_PHY_ID_UNIPHYE;
        tsel = 2;
        break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY3:
        phy = ATOM_PHY_ID_UNIPHYG;
        break;
    }
    d_memset(&a, 0, sizeof(a));
    switch (crev) {
    case 3:
        a.v3.ucAction = action;
        if (action == ATOM_TRANSMITTER_ACTION_INIT)
            a.v3.usInitInfo = dsp.conn_id;
        else if (action == ATOM_TRANSMITTER_ACTION_SETUP_VSEMPH) {
            a.v3.asMode.ucLaneSel = lane_num;
            a.v3.asMode.ucLaneSet = lane_set;
        } else
            a.v3.usPixelClock = dsp.dp_clock / 10;
        a.v3.ucLaneNum = dsp.lanes;
        a.v3.acConfig.ucLinkSel = dsp.linkb;
        a.v3.acConfig.ucEncoderSel = dig & 1;
        a.v3.acConfig.ucRefClkSource = dsp.dp_extclk ? 2 : dsp.pll_id;
        a.v3.acConfig.ucTransmitterSel = tsel;
        a.v3.acConfig.fCoherentMode = 1;
        break;
    case 4:
        a.v4.ucAction = action;
        if (action == ATOM_TRANSMITTER_ACTION_INIT)
            a.v4.usInitInfo = dsp.conn_id;
        else if (action == ATOM_TRANSMITTER_ACTION_SETUP_VSEMPH) {
            a.v4.asMode.ucLaneSel = lane_num;
            a.v4.asMode.ucLaneSet = lane_set;
        } else
            a.v4.usPixelClock = dsp.dp_clock / 10;
        a.v4.ucLaneNum = dsp.lanes;
        a.v4.acConfig.ucLinkSel = dsp.linkb;
        a.v4.acConfig.ucEncoderSel = dig & 1;
        a.v4.acConfig.ucRefClkSource = dsp.dp_extclk ? ENCODER_REFCLK_SRC_EXTCLK : ENCODER_REFCLK_SRC_DCPLL;
        a.v4.acConfig.ucTransmitterSel = tsel;
        a.v4.acConfig.fCoherentMode = 1;
        break;
    case 5:
        a.v5.ucAction = action;
        a.v5.usSymClock = dsp.dp_clock / 10;
        a.v5.ucPhyId = phy;
        a.v5.ucLaneNum = dsp.lanes;
        a.v5.ucConnObjId = dsp.conn_id;
        a.v5.ucDigMode = ATOM_ENCODER_MODE_DP;
        a.v5.asConfig.ucPhyClkSrcId = dsp.dp_extclk ? ENCODER_REFCLK_SRC_EXTCLK : dsp.pll_id;
        a.v5.asConfig.ucCoherentMode = 1;
        a.v5.asConfig.ucHPDSel = dsp.hpd == 0xff ? 0 : dsp.hpd + 1;
        a.v5.ucDigEncoderSel = 1 << dig;
        a.v5.ucDPLaneSet = lane_set;
        break;
    case 6:
        a.v6.ucAction = action;
        a.v6.ulSymClock = dsp.dp_clock / 10;
        a.v6.ucPhyId = phy;
        a.v6.ucLaneNum = dsp.lanes;
        a.v6.ucConnObjId = dsp.conn_id;
        if (action == ATOM_TRANSMITTER_ACTION_SETUP_VSEMPH)
            a.v6.ucDPLaneSet = lane_set;
        else
            a.v6.ucDigMode = ATOM_ENCODER_MODE_DP;
        a.v6.ucHPDSel = dsp.hpd == 0xff ? 0 : dsp.hpd + 1;
        a.v6.ucDigEncoderSel = 1 << dig;
        break;
    default:
        dprintf("disp: UNIPHYTransmitterControl v%u.%u unsupported\n", frev, crev);
        return;
    }
    atom_exec(idx, &a, sizeof(a));
}

/* ---------------- DP AUX ---------------- */

int atom_aux(const u8 *send, int send_bytes, u8 *recv, int recv_size, u8 *ack)
{
    union {
        PROCESS_AUX_CHANNEL_TRANSACTION_PS_ALLOCATION v1;
        PROCESS_AUX_CHANNEL_TRANSACTION_PARAMETERS_V2 v2;
    } a;
    int idx = GetIndexIntoMasterTable(COMMAND, ProcessAuxChannelTransaction);
    u8 *base = (u8 *)(dsp.ctx->scratch + 1);
    d_memset(&a, 0, sizeof(a));
    d_memcpy(base, send, send_bytes);
    a.v2.lpAuxRequest = 0 + 4;
    a.v2.lpDataOut = 16 + 4;
    a.v2.ucDataOutLen = 0;
    a.v2.ucChannelID = dsp.aux_id;
    a.v2.ucDelay = 0;
    a.v2.ucHPD_ID = dsp.hpd == 0xff ? 0 : dsp.hpd;
    if (atom_exec(idx, &a, sizeof(a)))
        return -5;
    *ack = a.v2.ucReplyStatus;
    if (a.v2.ucReplyStatus == 1)
        return -110;
    if (a.v2.ucReplyStatus == 2 || a.v2.ucReplyStatus == 3)
        return -5;
    int n = a.v1.ucDataOutLen;
    if (n > recv_size)
        n = recv_size;
    if (recv && n)
        d_memcpy(recv, base + 16, n);
    return n;
}

