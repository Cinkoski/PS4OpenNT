/*
 * PROJECT:     LiberNT PlayStation 4 GPU Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD Liverpool / CIK DCE8.1 display controller register programming
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#include "ps4_dce8.h"
#include "ps4_ih.h"
#include "ps4_log.h"
#include <ps4/ps4gpu_model.h>

#define NDEBUG
#include <debug.h>

/* Convert AMD ASIC DWORD register index to BAR5 MMIO byte offset. */
#define PS4_DCE8_REG(DwordIndex)                    ((ULONG)(DwordIndex) << 2)

#define PS4_DCE8_MIN_MMIO_LENGTH                    0x10000UL
#define PS4_DCE8_NUM_CRTC                           6UL
#define PS4_DCE8_NUM_DIG                            7UL

/* Global GMC / HDP registers (not per-CRTC). */
#define PS4_DCE8_MC_VM_FB_LOCATION                  PS4_DCE8_REG(0x0809) /* 0x2024 */
#define PS4_DCE8_MC_VM_FB_OFFSET                    PS4_DCE8_REG(0x081A) /* 0x2068 */
#define PS4_DCE8_HDP_NONSURFACE_BASE                PS4_DCE8_REG(0x0B01) /* 0x2C04 */
#define PS4_DCE8_HDP_MEM_COHERENCY_FLUSH_CNTL       PS4_DCE8_REG(0x1520) /* 0x5480 */

/* Global DCCG audio DTO and Azalia Pin 0 endpoint registers (dce_8_0_d.h). */
#define PS4_DCE8_DENTIST_DISPCLK_CNTL               PS4_DCE8_REG(0x0124)
#define PS4_DCE8_DCCG_AUDIO_DTO_SOURCE              PS4_DCE8_REG(0x016B) /* 0x05AC */
#define PS4_DCE8_DCCG_AUDIO_DTO0_PHASE              PS4_DCE8_REG(0x016C) /* 0x05B0 */
#define PS4_DCE8_DCCG_AUDIO_DTO0_MODULE             PS4_DCE8_REG(0x016D) /* 0x05B4 */
#define PS4_DCE8_DCCG_AUDIO_DTO1_PHASE              PS4_DCE8_REG(0x016E) /* 0x05B8 */
#define PS4_DCE8_DCCG_AUDIO_DTO1_MODULE             PS4_DCE8_REG(0x016F) /* 0x05BC */
#define PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_INDEX     PS4_DCE8_REG(0x1780) /* 0x5E00 */
#define PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_DATA      PS4_DCE8_REG(0x1781) /* 0x5E04 */

/* Azalia F0 Codec Endpoint indirect register indices (dce_8_0_d.h). */
#define PS4_DCE8_IX_AZ_PIN_CHANNEL_SPEAKER          0x25UL
#define PS4_DCE8_IX_AZ_PIN_AUDIO_DESCRIPTOR0        0x28UL
#define PS4_DCE8_IX_AZ_PIN_HOT_PLUG_CONTROL         0x54UL
#define PS4_DCE8_IX_AZ_PIN_CONFIG_DEFAULT           0x56UL

/* Per-DIG / AFMT / DP secondary audio registers (DIG0 base, dce_8_0_d.h). */
#define PS4_DCE8_DIG_FE_CNTL                        PS4_DCE8_REG(0x1C00) /* 0x7000 */
#define PS4_DCE8_AFMT_AUDIO_PACKET_CONTROL2         PS4_DCE8_REG(0x1C17) /* 0x705C */
#define PS4_DCE8_AFMT_60958_0                       PS4_DCE8_REG(0x1C41) /* 0x7104 */
#define PS4_DCE8_AFMT_60958_1                       PS4_DCE8_REG(0x1C42) /* 0x7108 */
#define PS4_DCE8_AFMT_RAMP_CONTROL0                 PS4_DCE8_REG(0x1C44) /* 0x7110 */
#define PS4_DCE8_AFMT_RAMP_CONTROL1                 PS4_DCE8_REG(0x1C45) /* 0x7114 */
#define PS4_DCE8_AFMT_RAMP_CONTROL2                 PS4_DCE8_REG(0x1C46) /* 0x7118 */
#define PS4_DCE8_AFMT_RAMP_CONTROL3                 PS4_DCE8_REG(0x1C47) /* 0x711C */
#define PS4_DCE8_AFMT_60958_2                       PS4_DCE8_REG(0x1C48) /* 0x7120 */
#define PS4_DCE8_AFMT_AUDIO_PACKET_CONTROL          PS4_DCE8_REG(0x1C4B) /* 0x712C */
#define PS4_DCE8_AFMT_INFOFRAME_CONTROL0            PS4_DCE8_REG(0x1C4D) /* 0x7134 */
#define PS4_DCE8_AFMT_AUDIO_SRC_CONTROL             PS4_DCE8_REG(0x1C4F) /* 0x713C */
#define PS4_DCE8_DP_SEC_CNTL                        PS4_DCE8_REG(0x1CA0) /* 0x7280 */
#define PS4_DCE8_DP_SEC_AUD_N                       PS4_DCE8_REG(0x1CA5) /* 0x7294 */
#define PS4_DCE8_DP_SEC_TIMESTAMP                   PS4_DCE8_REG(0x1CA9) /* 0x72A4 */
#define PS4_DCE8_DP_VID_STREAM_CNTL                 PS4_DCE8_REG(0x1CC3) /* 0x730C */

/* DCE8 audio bitfields (verified against dce_8_0_sh_mask.h). */
#define PS4_DCE8_DCCG_AUDIO_DTO_SEL_MASK            0x00000030UL
#define PS4_DCE8_DCCG_AUDIO_DTO_SEL_DTO1            (1UL << 4)
#define PS4_DCE8_DCCG_AUDIO_DTO2_USE_512FBR_DTO     (1UL << 20)
#define PS4_DCE8_DCCG_AUDIO_DTO1_PHASE_24MHZ        240000UL  /* 100 Hz units */
#define PS4_DCE8_DCCG_AUDIO_DTO1_DEFAULT_MODULE     6000000UL /* 600 MHz fallback */
#define PS4_DCE8_DENTIST_DPREFCLK_DIV_MASK          0x7F000000UL
#define PS4_DCE8_DENTIST_DPREFCLK_DIV_SHIFT         24
#define PS4_DCE8_VBIOS_SHADOW_BASE                 0xC0000UL
#define PS4_DCE8_VBIOS_SHADOW_SIZE                 0x10000UL
/* Offsets in the ATOM master list of data tables, and ASIC_InternalSS_Info v3.1. */
#define PS4_DCE8_ATOM_FIRMWARE_INFO                0x0CUL
#define PS4_DCE8_ATOM_INTERNAL_SS_INFO             0x38UL
#define PS4_DCE8_ATOM_SS_ENTRY_SIZE                12UL
#define PS4_DCE8_ATOM_SS_ON_DP                     7
#define PS4_DCE8_ATOM_SS_ON_GPUPLL                 11
#define PS4_DCE8_ATOM_SS_CENTER_SPREAD             0x01
#define PS4_DCE8_ATOM_SS_PERCENT_DIV_1000          0x10

#define PS4_DCE8_AZ_HPD_CLOCK_GATING_DISABLE        (1UL << 0)
#define PS4_DCE8_AZ_HPD_AUDIO_ENABLED               (1UL << 31)
#define PS4_DCE8_AZ_DEFAULT_PIN_CONFIG              0x185600F0UL /* HDMI/DP Digital Out, seq 0 */
#define PS4_DCE8_AZ_SPEAKER_ALLOC_MASK              0x0000007FUL
#define PS4_DCE8_AZ_SPEAKER_FL_FR                   0x01UL
#define PS4_DCE8_AZ_HDMI_CONNECTION                 (1UL << 16)
#define PS4_DCE8_AZ_DP_CONNECTION                   (1UL << 17)
/* LPCM SAD: max 2ch (1), 32/44.1/48 kHz (0x07), 16/20/24-bit (0x07), stereo freqs (0x07). */
#define PS4_DCE8_AZ_LPCM_2CH_48K_SAD                0x07070701UL

#define PS4_DCE8_DIG_SOURCE_SELECT_MASK             0x00000007UL
#define PS4_DCE8_DP_VID_STREAM_ENABLE               (1UL << 0)
#define PS4_DCE8_DP_VID_STREAM_STATUS               (1UL << 16)

#define PS4_DCE8_AFMT_AUDIO_SRC_SELECT_MASK         0x00000007UL
#define PS4_DCE8_AFMT_60958_0_CH_L_MASK             0x00F00000UL
#define PS4_DCE8_AFMT_60958_0_CH_L_SHIFT            20
#define PS4_DCE8_AFMT_60958_0_CLK_ACC_MASK          0x30000000UL
#define PS4_DCE8_AFMT_60958_1_CH_R_MASK             0x00F00000UL
#define PS4_DCE8_AFMT_60958_1_CH_R_SHIFT            20
#define PS4_DCE8_AFMT_INFO_AUDIO_SOURCE             (1UL << 6)
#define PS4_DCE8_AFMT_INFO_AUDIO_UPDATE             (1UL << 7)
#define PS4_DCE8_AFMT_PKT2_LAYOUT_OVRD              (1UL << 0)
#define PS4_DCE8_AFMT_PKT2_CH_EN_MASK               0x0000FF00UL
#define PS4_DCE8_AFMT_PKT2_CH_EN_SHIFT              8
#define PS4_DCE8_AFMT_PKT2_OSF_OVRD                 (1UL << 28)
#define PS4_DCE8_AFMT_PKT2_ALL_CH_EN                0xFFUL
#define PS4_DCE8_AFMT_PKT_SAMPLE_SEND               (1UL << 0)
#define PS4_DCE8_AFMT_PKT_RESET_FIFO_DIS            (1UL << 11)
#define PS4_DCE8_AFMT_PKT_60958_CS_UPDATE           (1UL << 26)

#define PS4_DCE8_DP_SEC_STREAM_ENABLE               (1UL << 0)
#define PS4_DCE8_DP_SEC_ASP_ENABLE                  (1UL << 4)
#define PS4_DCE8_DP_SEC_ATP_ENABLE                  (1UL << 8)
#define PS4_DCE8_DP_SEC_AIP_ENABLE                  (1UL << 12)
#define PS4_DCE8_DP_SEC_AUD_N_DEFAULT               0x00008000UL
#define PS4_DCE8_DP_SEC_TIMESTAMP_AUTO_CALC         1UL

/* Per-CRTC graphics primary plane (GRPH) and overlay registers (Pipe 0 base). */
#define PS4_DCE8_GRPH_ENABLE                        PS4_DCE8_REG(0x1A00) /* 0x6800 */
#define PS4_DCE8_GRPH_CONTROL                       PS4_DCE8_REG(0x1A01) /* 0x6804 */
#define PS4_DCE8_GRPH_LUT_10BIT_BYPASS              PS4_DCE8_REG(0x1A02) /* 0x6808 */
#define PS4_DCE8_GRPH_SWAP_CNTL                     PS4_DCE8_REG(0x1A03) /* 0x680C */
#define PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS       PS4_DCE8_REG(0x1A04) /* 0x6810 */
#define PS4_DCE8_GRPH_SECONDARY_SURFACE_ADDRESS     PS4_DCE8_REG(0x1A05) /* 0x6814 */
#define PS4_DCE8_GRPH_PITCH                         PS4_DCE8_REG(0x1A06) /* 0x6818 */
#define PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH  PS4_DCE8_REG(0x1A07) /* 0x681C */
#define PS4_DCE8_GRPH_SECONDARY_SURFACE_ADDRESS_HIGH PS4_DCE8_REG(0x1A08) /* 0x6820 */
#define PS4_DCE8_GRPH_SURFACE_OFFSET_X              PS4_DCE8_REG(0x1A09) /* 0x6824 */
#define PS4_DCE8_GRPH_SURFACE_OFFSET_Y              PS4_DCE8_REG(0x1A0A) /* 0x6828 */
#define PS4_DCE8_GRPH_X_START                       PS4_DCE8_REG(0x1A0B) /* 0x682C */
#define PS4_DCE8_GRPH_Y_START                       PS4_DCE8_REG(0x1A0C) /* 0x6830 */
#define PS4_DCE8_GRPH_X_END                         PS4_DCE8_REG(0x1A0D) /* 0x6834 */
#define PS4_DCE8_GRPH_Y_END                         PS4_DCE8_REG(0x1A0E) /* 0x6838 */
#define PS4_DCE8_GRPH_UPDATE                        PS4_DCE8_REG(0x1A11) /* 0x6844 */
#define PS4_DCE8_GRPH_FLIP_CONTROL                  PS4_DCE8_REG(0x1A12) /* 0x6848 */
#define PS4_DCE8_GRPH_SURFACE_ADDRESS_INUSE         PS4_DCE8_REG(0x1A13) /* 0x684C */
#define PS4_DCE8_GRPH_SURFACE_ADDRESS_HIGH_INUSE    PS4_DCE8_REG(0x1A18) /* 0x6860 */
#define PS4_DCE8_OVL_ENABLE                         PS4_DCE8_REG(0x1A1C) /* 0x6870 */

/* Per-CRTC hardware cursor registers (Pipe 0 base). */
#define PS4_DCE8_CUR_CONTROL                        PS4_DCE8_REG(0x1A66) /* 0x6998 */
#define PS4_DCE8_CUR_SURFACE_ADDRESS                PS4_DCE8_REG(0x1A67) /* 0x699C */
#define PS4_DCE8_CUR_SIZE                           PS4_DCE8_REG(0x1A68) /* 0x69A0 */
#define PS4_DCE8_CUR_SURFACE_ADDRESS_HIGH           PS4_DCE8_REG(0x1A69) /* 0x69A4 */
#define PS4_DCE8_CUR_POSITION                       PS4_DCE8_REG(0x1A6A) /* 0x69A8 */
#define PS4_DCE8_CUR_HOT_SPOT                       PS4_DCE8_REG(0x1A6B) /* 0x69AC */
#define PS4_DCE8_CUR_COLOR1                         PS4_DCE8_REG(0x1A6C) /* 0x69B0 */
#define PS4_DCE8_CUR_COLOR2                         PS4_DCE8_REG(0x1A6D) /* 0x69B4 */
#define PS4_DCE8_CUR_UPDATE                         PS4_DCE8_REG(0x1A6E) /* 0x69B8 */
#define PS4_DCE8_CUR2_CONTROL                       PS4_DCE8_REG(0x1A6F) /* 0x69BC */

/* Per-CRTC line buffer, scaler, viewport, and blender registers (Pipe 0 base). */
#define PS4_DCE8_LB_DATA_FORMAT                     PS4_DCE8_REG(0x1AC0) /* 0x6B00 */
#define PS4_DCE8_LB_DESKTOP_HEIGHT                  PS4_DCE8_REG(0x1AC3) /* 0x6B0C */
#define PS4_DCE8_SCL_MODE                           PS4_DCE8_REG(0x1B42) /* 0x6D08 */
#define PS4_DCE8_SCL_BYPASS_CONTROL                 PS4_DCE8_REG(0x1B45) /* 0x6D14 */
#define PS4_DCE8_VIEWPORT_START                     PS4_DCE8_REG(0x1B5C) /* 0x6D70 */
#define PS4_DCE8_VIEWPORT_SIZE                      PS4_DCE8_REG(0x1B5D) /* 0x6D74 */
#define PS4_DCE8_BLND_CONTROL                       PS4_DCE8_REG(0x1B6D) /* 0x6DB4 */
#define PS4_DCE8_BLND_SM_CONTROL2                   PS4_DCE8_REG(0x1B6E) /* 0x6DB8 */

/* Per-CRTC timing, status, and lock registers (Pipe 0 base). */
#define PS4_DCE8_CRTC_H_TOTAL                       PS4_DCE8_REG(0x1B80) /* 0x6E00 */
#define PS4_DCE8_CRTC_H_BLANK_START_END             PS4_DCE8_REG(0x1B81) /* 0x6E04 */
#define PS4_DCE8_CRTC_H_SYNC_A                      PS4_DCE8_REG(0x1B82) /* 0x6E08 */
#define PS4_DCE8_CRTC_H_SYNC_A_CNTL                 PS4_DCE8_REG(0x1B83) /* 0x6E0C */
#define PS4_DCE8_CRTC_V_TOTAL                       PS4_DCE8_REG(0x1B87) /* 0x6E1C */
#define PS4_DCE8_CRTC_V_TOTAL_MIN                   PS4_DCE8_REG(0x1B88) /* 0x6E20 */
#define PS4_DCE8_CRTC_V_TOTAL_MAX                   PS4_DCE8_REG(0x1B89) /* 0x6E24 */
#define PS4_DCE8_CRTC_V_BLANK_START_END             PS4_DCE8_REG(0x1B8D) /* 0x6E34 */
#define PS4_DCE8_CRTC_V_SYNC_A                      PS4_DCE8_REG(0x1B8E) /* 0x6E38 */
#define PS4_DCE8_CRTC_V_SYNC_A_CNTL                 PS4_DCE8_REG(0x1B8F) /* 0x6E3C */
#define PS4_DCE8_CRTC_CONTROL                       PS4_DCE8_REG(0x1B9C) /* 0x6E70 */
#define PS4_DCE8_CRTC_BLANK_CONTROL                 PS4_DCE8_REG(0x1B9D) /* 0x6E74 */
#define PS4_DCE8_CRTC_INTERLACE_CONTROL             PS4_DCE8_REG(0x1B9E) /* 0x6E78 */
#define PS4_DCE8_CRTC_STATUS                        PS4_DCE8_REG(0x1BA3) /* 0x6E8C */
#define PS4_DCE8_CRTC_STATUS_POSITION               PS4_DCE8_REG(0x1BA4) /* 0x6E90 */
#define PS4_DCE8_CRTC_STATUS_FRAME_COUNT            PS4_DCE8_REG(0x1BA6) /* 0x6E98 */
#define PS4_DCE8_CRTC_STEREO_CONTROL                PS4_DCE8_REG(0x1BAE) /* 0x6EB8 */
#define PS4_DCE8_CRTC_UPDATE_LOCK                   PS4_DCE8_REG(0x1BB5) /* 0x6ED4 */
#define PS4_DCE8_MASTER_UPDATE_LOCK                 PS4_DCE8_REG(0x1BBD) /* 0x6EF4 */
#define PS4_DCE8_MASTER_UPDATE_MODE                 PS4_DCE8_REG(0x1BBE) /* 0x6EF8 */

/* Register bitfields verified against DCE8.0/8.1 (Liverpool / CIK). */
#define PS4_DCE8_GRPH_DEPTH_32BPP                   2UL
#define PS4_DCE8_GRPH_ARRAY_LINEAR_ALIGNED          (1UL << 20)
#define PS4_DCE8_GRPH_CONTROL_ARGB8888_LINEAR       (PS4_DCE8_GRPH_DEPTH_32BPP | PS4_DCE8_GRPH_ARRAY_LINEAR_ALIGNED)
#define PS4_DCE8_GRPH_LUT_10BIT_BYPASS_EN           (1UL << 8)
#define PS4_DCE8_GRPH_UPDATE_LOCK                   (1UL << 16)
#define PS4_DCE8_GRPH_FLIP_H_RETRACE_EN             (1UL << 0)
#define PS4_DCE8_GRPH_PITCH_MASK                    0x7FFFUL
#define PS4_DCE8_GRPH_DIM_MASK                      0x3FFFUL
#define PS4_DCE8_GRPH_ADDR_LOW_MASK                 0xFFFFFF00UL
#define PS4_DCE8_GRPH_ADDR_HIGH_MASK                0xFFUL
#define PS4_DCE8_GRPH_ALIGN_BYTES                   256UL

#define PS4_DCE8_BLND_MODE_MASK                     0x00000300UL
#define PS4_DCE8_BLND_ALPHA_MODE_MASK               0x00030000UL
#define PS4_DCE8_BLND_ALPHA_MODE_CURRENT            0x00020000UL
#define PS4_DCE8_BLND_MULTIPLIED_MODE               0x00100000UL

#define PS4_DCE8_CRTC_MASTER_EN                     (1UL << 0)
#define PS4_DCE8_CRTC_CURRENT_MASTER_EN_STATE       (1UL << 16)
#define PS4_DCE8_CRTC_BLANK_DATA_EN                 (1UL << 8)
#define PS4_DCE8_CRTC_STATUS_V_BLANK                (1UL << 0)
#define PS4_DCE8_CRTC_VERT_COUNT_MASK               0x1FFFUL
#define PS4_DCE8_CRTC_TIMING_MASK                   0x1FFFUL
#define PS4_DCE8_CRTC_FRAME_COUNT_MASK              0x00FFFFFFUL
#define PS4_DCE8_CRTC_SYNC_POL_NEG                  (1UL << 0)
#define PS4_DCE8_CRTC_UPDATE_LOCK_BIT               (1UL << 0)
#define PS4_DCE8_MASTER_UPDATE_LOCK_BIT             (1UL << 0)

#define PS4_DCE8_CUR_EN                             (1UL << 0)
#define PS4_DCE8_CUR_MODE_SHIFT                     8
#define PS4_DCE8_CUR_MODE_24_8_UNPRE_MULT           3UL
#define PS4_DCE8_CUR_URGENT_SHIFT                   24
#define PS4_DCE8_CUR_URGENT_1_2                     4UL
#define PS4_DCE8_CUR_UPDATE_LOCK                    (1UL << 16)
#define PS4_DCE8_CUR_POS_MAX                        0x3FFFUL
#define PS4_DCE8_CUR_HOT_MASK                       0x7FUL
#define PS4_DCE8_CURSOR_MAX_DIM                     64UL
#define PS4_DCE8_CURSOR_BUF_BYTES                   (PS4_DCE8_CURSOR_MAX_DIM * PS4_DCE8_CURSOR_MAX_DIM * sizeof(ULONG))
#define PS4_DCE8_CURSOR_ALIGN_BYTES                 4096ULL

#define PS4_DCE8_VBLANK_DEFAULT_TIMEOUT_MS          50UL
#define PS4_DCE8_VBLANK_MAX_TIMEOUT_MS              200UL
#define PS4_DCE8_DISPATCH_MAX_STALL_US              4000UL
#define PS4_DCE8_STALL_STEP_US                      50UL

/* Per-pipe register block byte offsets (DWORD offsets: 0x0, 0x300, 0x2600, 0x2900, 0x2C00, 0x2F00). */
static const ULONG g_Ps4Dce8PipeByteOffsets[PS4_DCE8_NUM_CRTC] = {
    PS4_DCE8_REG(0x0000), /* 0x0000 */
    PS4_DCE8_REG(0x0300), /* 0x0C00 */
    PS4_DCE8_REG(0x2600), /* 0x9800 */
    PS4_DCE8_REG(0x2900), /* 0xA400 */
    PS4_DCE8_REG(0x2C00), /* 0xB000 */
    PS4_DCE8_REG(0x2F00), /* 0xBC00 */
};

/* Per-DIG/AFMT/DP block byte offsets (dce_8_0_d.h: DIG0..DIG6 = 0x1C00 + offset). */
static const ULONG g_Ps4Dce8DigByteOffsets[PS4_DCE8_NUM_DIG] = {
    PS4_DCE8_REG(0x0000), /* DIG0: 0x0000 */
    PS4_DCE8_REG(0x0300), /* DIG1: 0x0C00 */
    PS4_DCE8_REG(0x2600), /* DIG2: 0x9800 */
    PS4_DCE8_REG(0x2900), /* DIG3: 0xA400 */
    PS4_DCE8_REG(0x2C00), /* DIG4: 0xB000 */
    PS4_DCE8_REG(0x2F00), /* DIG5: 0xBC00 */
    PS4_DCE8_REG(0x3200), /* DIG6: 0xC800 */
};

static BOOLEAN
Ps4Dce8RegInBounds(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG ByteOffset)
{
    if (State == NULL || State->MmioBase == NULL)
        return FALSE;
    if ((ByteOffset & 3UL) != 0)
        return FALSE;
    if (ByteOffset > State->MmioLength)
        return FALSE;
    return (State->MmioLength - ByteOffset) >= sizeof(ULONG);
}

static BOOLEAN
Ps4Dce8PipeByteOffset(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Pipe,
    _In_ ULONG RegByteOffset,
    _Out_ PULONG OutByteOffset)
{
    ULONG PipeOffset;

    if (Pipe >= PS4_DCE8_NUM_CRTC)
        return FALSE;

    PipeOffset = g_Ps4Dce8PipeByteOffsets[Pipe];
    if (PipeOffset > MAXULONG - RegByteOffset)
        return FALSE;

    *OutByteOffset = PipeOffset + RegByteOffset;
    return Ps4Dce8RegInBounds(State, *OutByteOffset);
}

static ULONG
Ps4Dce8Read32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG ByteOffset)
{
    if (!Ps4Dce8RegInBounds(State, ByteOffset))
        return 0;

    return READ_REGISTER_ULONG((volatile ULONG *)(State->MmioBase + ByteOffset));
}

static VOID
Ps4Dce8Write32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG ByteOffset,
    _In_ ULONG Value)
{
    if (!Ps4Dce8RegInBounds(State, ByteOffset))
        return;

    WRITE_REGISTER_ULONG((volatile ULONG *)(State->MmioBase + ByteOffset), Value);
}

static ULONG
Ps4Dce8PipeRead32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Pipe,
    _In_ ULONG RegByteOffset)
{
    ULONG ByteOffset;

    if (!Ps4Dce8PipeByteOffset(State, Pipe, RegByteOffset, &ByteOffset))
        return 0;

    return READ_REGISTER_ULONG((volatile ULONG *)(State->MmioBase + ByteOffset));
}

static VOID
Ps4Dce8PipeWrite32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Pipe,
    _In_ ULONG RegByteOffset,
    _In_ ULONG Value)
{
    ULONG ByteOffset;

    if (!Ps4Dce8PipeByteOffset(State, Pipe, RegByteOffset, &ByteOffset))
        return;

    WRITE_REGISTER_ULONG((volatile ULONG *)(State->MmioBase + ByteOffset), Value);
}

static BOOLEAN
Ps4Dce8PipeRegInBounds(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Pipe,
    _In_ ULONG RegByteOffset)
{
    ULONG ByteOffset;
    return Ps4Dce8PipeByteOffset(State, Pipe, RegByteOffset, &ByteOffset);
}

static VOID
Ps4Dce8EnforceSinglePipeBlender(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Pipe)
{
    ULONG Blnd;
    ULONG Desired;
    ULONG SmCtrl2;

    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_BLND_SM_CONTROL2))
        return;

    Blnd = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_BLND_CONTROL);
    Desired = (Blnd & ~(PS4_DCE8_BLND_MODE_MASK |
                        PS4_DCE8_BLND_ALPHA_MODE_MASK |
                        PS4_DCE8_BLND_MULTIPLIED_MODE)) |
              PS4_DCE8_BLND_ALPHA_MODE_CURRENT;
    if (Blnd != Desired)
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_BLND_CONTROL, Desired);

    SmCtrl2 = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_BLND_SM_CONTROL2);
    if (SmCtrl2 != 0)
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_BLND_SM_CONTROL2, 0);
}

static BOOLEAN
Ps4Dce8WaitForMasterState(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Pipe,
    _In_ BOOLEAN ExpectedEnabled,
    _In_ ULONG TimeoutMs)
{
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_CONTROL))
        return FALSE;

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        ULONGLONG Deadline = KeQueryInterruptTime() + ((ULONGLONG)TimeoutMs * 10000ULL);
        LARGE_INTEGER Interval;

        Interval.QuadPart = -10000LL; /* 1 ms */
        for (;;)
        {
            ULONG Ctrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
            BOOLEAN CurEnabled = ((Ctrl & PS4_DCE8_CRTC_CURRENT_MASTER_EN_STATE) != 0);

            if (CurEnabled == ExpectedEnabled)
                return TRUE;
            if (KeQueryInterruptTime() >= Deadline)
                return FALSE;

            KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        }
    }
    else
    {
        ULONG MaxUs = TimeoutMs * 1000UL;
        ULONG ElapsedUs = 0;

        if (MaxUs > PS4_DCE8_DISPATCH_MAX_STALL_US)
            MaxUs = PS4_DCE8_DISPATCH_MAX_STALL_US;

        for (;;)
        {
            ULONG Ctrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
            BOOLEAN CurEnabled = ((Ctrl & PS4_DCE8_CRTC_CURRENT_MASTER_EN_STATE) != 0);

            if (CurEnabled == ExpectedEnabled)
                return TRUE;
            if (ElapsedUs >= MaxUs)
                return FALSE;

            KeStallExecutionProcessor(PS4_DCE8_STALL_STEP_US);
            ElapsedUs += PS4_DCE8_STALL_STEP_US;
        }
    }
}

static NTSTATUS
Ps4Dce8ValidatePrimarySurface(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONGLONG CpuPhysAddr,
    _In_ ULONG PitchBytes,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _Out_ PULONGLONG OutMcAddr,
    _Out_ PULONG OutPitchPixels)
{
    ULONGLONG McAddr;
    ULONGLONG Offset;
    ULONGLONG SurfaceBytes;
    ULONG PitchPixels;

    *OutMcAddr = 0;
    *OutPitchPixels = 0;

    if (State == NULL || !State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    if (Width == 0 || Height == 0 ||
        Width > PS4_DCE8_GRPH_DIM_MASK || Height > PS4_DCE8_GRPH_DIM_MASK)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (PitchBytes == 0 || (PitchBytes & (PS4_DCE8_GRPH_ALIGN_BYTES - 1UL)) != 0)
        return STATUS_INVALID_PARAMETER;

    PitchPixels = PitchBytes / sizeof(ULONG);
    if (PitchPixels < Width || PitchPixels > PS4_DCE8_GRPH_PITCH_MASK)
        return STATUS_INVALID_PARAMETER;

    if (!Ps4Dce8CpuPhysToMc(State, CpuPhysAddr, &McAddr))
        return STATUS_INVALID_PARAMETER;

    if ((McAddr & (ULONGLONG)(PS4_DCE8_GRPH_ALIGN_BYTES - 1UL)) != 0)
        return STATUS_INVALID_PARAMETER;

    Offset = CpuPhysAddr - State->Bar0Phys;
    SurfaceBytes = (ULONGLONG)PitchBytes * (ULONGLONG)Height;
    if (SurfaceBytes > State->Bar0Size - Offset ||
        SurfaceBytes > State->McFbSize - Offset)
    {
        return STATUS_INVALID_PARAMETER;
    }

    *OutMcAddr = McAddr;
    *OutPitchPixels = PitchPixels;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Dce8Init(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONGLONG Bar0Phys,
    _In_ ULONGLONG Bar0Size)
{
    ULONG FbLoc;
    ULONGLONG FbStart;
    ULONGLONG FbEnd;
    ULONG Pipe;
    ULONG SelectedCrtc;
    BOOLEAN FoundActive;
    ULONG CrtcCtrl;
    ULONG BlankCtrl;
    ULONG GrphCtrl;
    ULONG BytesPerPixel;
    ULONG AddrLow;
    ULONG AddrHigh;
    ULONG PitchPx;
    ULONG XStart;
    ULONG YStart;
    ULONG XEnd;
    ULONG YEnd;
    ULONG VpSize;
    ULONG VpW;
    ULONG VpH;
    ULONG Pass;

    if (State == NULL || MmioBase == NULL ||
        MmioLength < PS4_DCE8_MIN_MMIO_LENGTH || Bar0Size == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(State, sizeof(*State));
    State->MmioBase = MmioBase;
    State->MmioLength = MmioLength;
    State->Bar0Phys = Bar0Phys;
    State->Bar0Size = Bar0Size;

    /* Decode GPU MC framebuffer aperture from MC_VM_FB_LOCATION (16 MiB units). */
    FbLoc = Ps4Dce8Read32(State, PS4_DCE8_MC_VM_FB_LOCATION);
    FbStart = ((ULONGLONG)(FbLoc & 0xFFFFUL)) << 24;
    FbEnd = (((ULONGLONG)((FbLoc >> 16) & 0xFFFFUL)) + 1ULL) << 24;
    if (FbLoc == 0 || FbLoc == 0xFFFFFFFFUL || FbEnd <= FbStart)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: DCE8 invalid MC_VM_FB_LOCATION=0x%08lx, CPU aperture remains unmapped to MC\n",
                FbLoc);
        State->McFbBase = 0;
        State->McFbSize = Bar0Size;
    }
    else
    {
        State->McFbBase = FbStart;
        State->McFbSize = FbEnd - FbStart;
    }

    /* Probe pipes 0..5 for the active scanout CRTC (prefer MASTER_EN + GRPH_ENABLE). */
    SelectedCrtc = 0;
    FoundActive = FALSE;
    for (Pipe = 0; Pipe < PS4_DCE8_NUM_CRTC; Pipe++)
    {
        ULONG Ctrl;
        ULONG GrphEn;

        if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_CONTROL))
            continue;

        Ctrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
        GrphEn = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_ENABLE);
        if ((Ctrl & PS4_DCE8_CRTC_MASTER_EN) != 0 && (GrphEn & 1UL) != 0)
        {
            SelectedCrtc = Pipe;
            FoundActive = TRUE;
            break;
        }
    }

    if (!FoundActive)
    {
        for (Pipe = 0; Pipe < PS4_DCE8_NUM_CRTC; Pipe++)
        {
            ULONG Ctrl;

            if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_CONTROL))
                continue;

            Ctrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
            if ((Ctrl & PS4_DCE8_CRTC_MASTER_EN) != 0)
            {
                SelectedCrtc = Pipe;
                FoundActive = TRUE;
                break;
            }
        }
    }

    State->ActiveCrtc = SelectedCrtc;

    /* Snapshot the boot display geometry and scanout surface on ActiveCrtc. */
    CrtcCtrl = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_CRTC_CONTROL);
    BlankCtrl = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_CRTC_BLANK_CONTROL);
    GrphCtrl = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_CONTROL);

    switch (GrphCtrl & 3UL)
    {
        case 0:
            BytesPerPixel = 1;
            break;
        case 1:
            BytesPerPixel = 2;
            break;
        default:
            BytesPerPixel = 4;
            break;
    }

    AddrLow = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS) &
              PS4_DCE8_GRPH_ADDR_LOW_MASK;
    AddrHigh = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH) &
               PS4_DCE8_GRPH_ADDR_HIGH_MASK;
    if (AddrLow == 0 && AddrHigh == 0)
    {
        AddrLow = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_SURFACE_ADDRESS_INUSE) &
                  PS4_DCE8_GRPH_ADDR_LOW_MASK;
        AddrHigh = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_SURFACE_ADDRESS_HIGH_INUSE) &
                   PS4_DCE8_GRPH_ADDR_HIGH_MASK;
    }

    State->BootPrimaryMc = ((ULONGLONG)AddrHigh << 32) | (ULONGLONG)AddrLow;
    State->ActivePrimaryMc = State->BootPrimaryMc;

    PitchPx = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_PITCH) & PS4_DCE8_GRPH_PITCH_MASK;
    State->ActivePitchBytes = PitchPx * BytesPerPixel;

    XStart = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_X_START) & PS4_DCE8_GRPH_DIM_MASK;
    YStart = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_Y_START) & PS4_DCE8_GRPH_DIM_MASK;
    XEnd = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_X_END) & PS4_DCE8_GRPH_DIM_MASK;
    YEnd = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_GRPH_Y_END) & PS4_DCE8_GRPH_DIM_MASK;
    VpSize = Ps4Dce8PipeRead32(State, SelectedCrtc, PS4_DCE8_VIEWPORT_SIZE);
    VpW = (VpSize >> 16) & PS4_DCE8_GRPH_DIM_MASK;
    VpH = VpSize & PS4_DCE8_GRPH_DIM_MASK;

    if (XEnd > XStart && YEnd > YStart)
    {
        State->ActiveWidth = XEnd - XStart;
        State->ActiveHeight = YEnd - YStart;
    }
    else
    {
        State->ActiveWidth = VpW;
        State->ActiveHeight = VpH;
    }

    State->DisplayPoweredOn = ((CrtcCtrl & PS4_DCE8_CRTC_MASTER_EN) != 0) &&
                              ((BlankCtrl & PS4_DCE8_CRTC_BLANK_DATA_EN) == 0);

    /*
     * Disable powered non-active pipes (Pass 0, e.g. Orbis DCP1 scanning low RAM
     * into CRTC0's blender on PS4 Slim) BEFORE enforcing single-pipe blender and
     * clearing stale cursors/overlays on ActiveCrtc (Pass 1).
     * Never write registers on power-gated pipes (all controls zero) and never
     * touch *_UPDATE lock registers on inactive pipes.
     */
    for (Pass = 0; Pass < 2; Pass++)
    {
        for (Pipe = 0; Pipe < PS4_DCE8_NUM_CRTC; Pipe++)
        {
            ULONG PipeCrtc;
            ULONG PipeGrph;
            ULONG PipeOvl;
            ULONG PipeCur;
            ULONG PipeCur2;

            if ((Pass == 0) == (Pipe == SelectedCrtc))
                continue;

            if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL))
                continue;

            PipeCrtc = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
            PipeGrph = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_ENABLE);
            PipeOvl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_OVL_ENABLE);
            PipeCur = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR_CONTROL);
            PipeCur2 = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR2_CONTROL);

            if (PipeCrtc == 0 && PipeGrph == 0 && PipeOvl == 0 &&
                PipeCur == 0 && PipeCur2 == 0)
            {
                continue;
            }

            if (Pipe != SelectedCrtc && PipeGrph != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_ENABLE, 0);

            if (PipeOvl != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_OVL_ENABLE, 0);

            if (Pipe == SelectedCrtc || PipeCur != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_CONTROL, 0);

            if (PipeCur2 != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR2_CONTROL, 0);

            Ps4Dce8EnforceSinglePipeBlender(State, Pipe);

            if (Pipe == SelectedCrtc)
            {
                if (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL) != 0)
                    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL, 0);
            }
        }
    }

    State->CursorEnabled = FALSE;
    State->Initialized = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: DCE8 init MC=0x%I64x (size 0x%I64x) crtc=%lu boot_mc=0x%I64x %lux%lu pitch=%lu on=%u\n",
            State->McFbBase,
            State->McFbSize,
            State->ActiveCrtc,
            State->BootPrimaryMc,
            State->ActiveWidth,
            State->ActiveHeight,
            State->ActivePitchBytes,
            State->DisplayPoweredOn ? 1U : 0U);

    return STATUS_SUCCESS;
}

VOID
Ps4Dce8AttachIh(
    _Inout_ PPS4_DCE8_STATE State,
    _In_opt_ struct _PS4_IH_STATE *Ih)
{
    if (State == NULL)
        return;

    State->Ih = Ih;
}

BOOLEAN
Ps4Dce8CpuPhysToMc(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONGLONG CpuPhys,
    _Out_ PULONGLONG McAddr)
{
    ULONGLONG Offset;

    if (McAddr != NULL)
        *McAddr = 0;

    if (State == NULL || McAddr == NULL || !State->Initialized)
        return FALSE;

    if (CpuPhys < State->Bar0Phys)
        return FALSE;

    Offset = CpuPhys - State->Bar0Phys;
    if (Offset >= State->Bar0Size || Offset >= State->McFbSize)
        return FALSE;

    if (State->McFbBase > MAXULONGLONG - Offset)
        return FALSE;

    *McAddr = State->McFbBase + Offset;
    return TRUE;
}

VOID
Ps4Dce8FlushHdp(
    _In_ const PS4_DCE8_STATE *State)
{
    if (State == NULL || State->MmioBase == NULL)
        return;

    KeMemoryBarrier();

    if (Ps4Dce8RegInBounds(State, PS4_DCE8_HDP_MEM_COHERENCY_FLUSH_CNTL))
    {
        Ps4Dce8Write32(State, PS4_DCE8_HDP_MEM_COHERENCY_FLUSH_CNTL, 1UL);
        (VOID)Ps4Dce8Read32(State, PS4_DCE8_HDP_MEM_COHERENCY_FLUSH_CNTL);
    }
    else if (Ps4Dce8RegInBounds(State, PS4_DCE8_HDP_NONSURFACE_BASE))
    {
        (VOID)Ps4Dce8Read32(State, PS4_DCE8_HDP_NONSURFACE_BASE);
    }
}

NTSTATUS
Ps4Dce8SetPrimary(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ ULONGLONG CpuPhysAddr,
    _In_ ULONG PitchBytes,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    NTSTATUS Status;
    ULONGLONG McAddr;
    ULONG PitchPixels;
    ULONG Pipe;
    BOOLEAN CrtcRunning;
    ULONG GrphUpdate;
    ULONG LutBypass;
    ULONG FlipCtrl;
    ULONG AddrHigh;
    ULONG AddrLow;

    Status = Ps4Dce8ValidatePrimarySurface(State,
                                           CpuPhysAddr,
                                           PitchBytes,
                                           Width,
                                           Height,
                                           &McAddr,
                                           &PitchPixels);
    if (!NT_SUCCESS(Status))
        return Status;

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL))
        return STATUS_INVALID_DEVICE_STATE;

    /* Flush CPU write-combining buffers and GPU HDP before flipping scanout. */
    Ps4Dce8FlushHdp(State);

    CrtcRunning = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL) &
                   PS4_DCE8_CRTC_MASTER_EN) != 0;

    AddrHigh = (ULONG)((McAddr >> 32) & PS4_DCE8_GRPH_ADDR_HIGH_MASK);
    AddrLow = (ULONG)(McAddr & PS4_DCE8_GRPH_ADDR_LOW_MASK);

    /*
     * Zero-disruption fast path: if the live CRTC is already scanning this exact
     * linear ARGB8888 surface and geometry, leave GRPH registers untouched.
     */
    if (CrtcRunning &&
        (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_ENABLE) & 1UL) != 0 &&
        Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_CONTROL) == PS4_DCE8_GRPH_CONTROL_ARGB8888_LINEAR &&
        (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS) & PS4_DCE8_GRPH_ADDR_LOW_MASK) == AddrLow &&
        (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH) & PS4_DCE8_GRPH_ADDR_HIGH_MASK) == AddrHigh &&
        (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_PITCH) & PS4_DCE8_GRPH_PITCH_MASK) == PitchPixels &&
        (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_X_END) & PS4_DCE8_GRPH_DIM_MASK) == Width &&
        (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_Y_END) & PS4_DCE8_GRPH_DIM_MASK) == Height)
    {
        Ps4Dce8EnforceSinglePipeBlender(State, Pipe);
        State->ActivePrimaryMc = McAddr;
        State->ActivePitchBytes = PitchBytes;
        State->ActiveWidth = Width;
        State->ActiveHeight = Height;
        return STATUS_SUCCESS;
    }

    GrphUpdate = 0;
    if (CrtcRunning)
    {
        GrphUpdate = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_UPDATE);
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_UPDATE,
                           GrphUpdate | PS4_DCE8_GRPH_UPDATE_LOCK);
    }

    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_CONTROL,
                       PS4_DCE8_GRPH_CONTROL_ARGB8888_LINEAR);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SWAP_CNTL, 0);

    LutBypass = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_LUT_10BIT_BYPASS);
    if ((LutBypass & PS4_DCE8_GRPH_LUT_10BIT_BYPASS_EN) != 0)
    {
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_LUT_10BIT_BYPASS,
                           LutBypass & ~PS4_DCE8_GRPH_LUT_10BIT_BYPASS_EN);
    }

    /* Program HIGH before LOW so writing LOW latches the full 40-bit MC address. */
    AddrHigh = (ULONG)((McAddr >> 32) & PS4_DCE8_GRPH_ADDR_HIGH_MASK);
    AddrLow = (ULONG)(McAddr & PS4_DCE8_GRPH_ADDR_LOW_MASK);

    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH, AddrHigh);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SECONDARY_SURFACE_ADDRESS_HIGH, AddrHigh);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS, AddrLow);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SECONDARY_SURFACE_ADDRESS, AddrLow);

    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_PITCH, PitchPixels);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SURFACE_OFFSET_X, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SURFACE_OFFSET_Y, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_X_START, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_Y_START, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_X_END, Width);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_Y_END, Height);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_ENABLE, 1UL);

    /* Wait for VSync on surface flips (H_RETRACE_EN = 0). */
    FlipCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_FLIP_CONTROL);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_FLIP_CONTROL,
                       FlipCtrl & ~PS4_DCE8_GRPH_FLIP_H_RETRACE_EN);

    if (CrtcRunning)
    {
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_UPDATE,
                           GrphUpdate & ~PS4_DCE8_GRPH_UPDATE_LOCK);
        (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_UPDATE);
    }

    Ps4Dce8EnforceSinglePipeBlender(State, Pipe);
    if (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_OVL_ENABLE) != 0)
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_OVL_ENABLE, 0);
    if (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL) != 0)
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL, 0);

    State->ActivePrimaryMc = McAddr;
    State->ActivePitchBytes = PitchBytes;
    State->ActiveWidth = Width;
    State->ActiveHeight = Height;

    return STATUS_SUCCESS;
}

/*
 * Unlike Ps4Dce8SetPrimary, change nothing but the surface address, with the same
 * register sequence. It always releases the update lock and neither waits nor
 * allocates, so the stop screen can use it at any IRQL.
 */
NTSTATUS
Ps4Dce8QueueFlip(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ ULONGLONG CpuPhysAddr)
{
    NTSTATUS Status;
    ULONGLONG McAddr;
    ULONG PitchPixels;
    ULONG Pipe;
    ULONG GrphUpdate;
    ULONG FlipCtrl;
    ULONG AddrHigh;
    ULONG AddrLow;

    if (State == NULL)
        return STATUS_INVALID_PARAMETER;

    Status = Ps4Dce8ValidatePrimarySurface(State,
                                           CpuPhysAddr,
                                           State->ActivePitchBytes,
                                           State->ActiveWidth,
                                           State->ActiveHeight,
                                           &McAddr,
                                           &PitchPixels);
    if (!NT_SUCCESS(Status))
        return Status;

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_GRPH_FLIP_CONTROL))
        return STATUS_INVALID_DEVICE_STATE;

    AddrHigh = (ULONG)((McAddr >> 32) & PS4_DCE8_GRPH_ADDR_HIGH_MASK);
    AddrLow = (ULONG)(McAddr & PS4_DCE8_GRPH_ADDR_LOW_MASK);

    GrphUpdate = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_UPDATE);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_UPDATE,
                       GrphUpdate | PS4_DCE8_GRPH_UPDATE_LOCK);

    /* Take the address at the vertical blank, not at the next line. */
    FlipCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_FLIP_CONTROL);
    if ((FlipCtrl & PS4_DCE8_GRPH_FLIP_H_RETRACE_EN) != 0)
    {
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_FLIP_CONTROL,
                           FlipCtrl & ~PS4_DCE8_GRPH_FLIP_H_RETRACE_EN);
    }

    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH, AddrHigh);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SECONDARY_SURFACE_ADDRESS_HIGH, AddrHigh);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS, AddrLow);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_SECONDARY_SURFACE_ADDRESS, AddrLow);

    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_GRPH_UPDATE,
                       GrphUpdate & ~PS4_DCE8_GRPH_UPDATE_LOCK);
    (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_UPDATE);

    State->ActivePrimaryMc = McAddr;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Dce8SetMode(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ const PS4_DCE8_MODE *Mode,
    _In_ ULONGLONG PrimaryCpuPhys)
{
    NTSTATUS Status;
    ULONGLONG McAddr;
    ULONG PitchPixels;
    ULONG Pipe;
    ULONG CrtcCtrl;
    ULONG BlankCtrl;
    BOOLEAN CrtcRunning;
    BOOLEAN HasTimings;
    ULONG ViewportSize;

    if (State == NULL || Mode == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_MASTER_UPDATE_MODE))
        return STATUS_INVALID_DEVICE_STATE;

    /* Validate target primary surface before touching any CRTC register. */
    Status = Ps4Dce8ValidatePrimarySurface(State,
                                           PrimaryCpuPhys,
                                           Mode->Pitch,
                                           Mode->Width,
                                           Mode->Height,
                                           &McAddr,
                                           &PitchPixels);
    if (!NT_SUCCESS(Status))
        return Status;

    CrtcCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
    CrtcRunning = (CrtcCtrl & PS4_DCE8_CRTC_MASTER_EN) != 0;

    /*
     * Seamless takeover fast path: active CRTC is already scanning this exact
     * resolution. Flip primary surface without blanking or disturbing timings/PLL.
     */
    if (Mode->Width == State->ActiveWidth &&
        Mode->Height == State->ActiveHeight &&
        CrtcRunning)
    {
        Status = Ps4Dce8SetPrimary(State,
                                   PrimaryCpuPhys,
                                   Mode->Pitch,
                                   Mode->Width,
                                   Mode->Height);
        if (!NT_SUCCESS(Status))
            return Status;

        BlankCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL);
        if (!State->DisplayPoweredOn || (BlankCtrl & PS4_DCE8_CRTC_BLANK_DATA_EN) != 0)
            (VOID)Ps4Dce8SetPower(State, TRUE);

        return STATUS_SUCCESS;
    }

    HasTimings = (Mode->HTotal > Mode->Width &&
                  Mode->VTotal > Mode->Height &&
                  Mode->HTotal <= (PS4_DCE8_CRTC_TIMING_MASK + 1UL) &&
                  Mode->VTotal <= (PS4_DCE8_CRTC_TIMING_MASK + 1UL) &&
                  Mode->HSyncStart >= Mode->Width &&
                  Mode->HSyncEnd > Mode->HSyncStart &&
                  Mode->HSyncEnd <= Mode->HTotal &&
                  Mode->VSyncStart >= Mode->Height &&
                  Mode->VSyncEnd > Mode->VSyncStart &&
                  Mode->VSyncEnd <= Mode->VTotal);

    ViewportSize = (Mode->Width << 16) | ((Mode->Height + 1UL) & ~1UL);

    if (HasTimings)
    {
        ULONG HTotalReg = (Mode->HTotal - 1UL) & PS4_DCE8_CRTC_TIMING_MASK;
        ULONG HBlankEnd = Mode->HTotal - Mode->HSyncStart;
        ULONG HBlankStart = HBlankEnd + Mode->Width;
        ULONG HBlankReg = ((HBlankEnd & PS4_DCE8_CRTC_TIMING_MASK) << 16) |
                          (HBlankStart & PS4_DCE8_CRTC_TIMING_MASK);
        ULONG HSyncReg = ((Mode->HSyncEnd - Mode->HSyncStart) & PS4_DCE8_CRTC_TIMING_MASK) << 16;
        ULONG HSyncCntl = Mode->HSyncPos ? 0UL : PS4_DCE8_CRTC_SYNC_POL_NEG;

        ULONG VTotalReg = (Mode->VTotal - 1UL) & PS4_DCE8_CRTC_TIMING_MASK;
        ULONG VBlankEnd = Mode->VTotal - Mode->VSyncStart;
        ULONG VBlankStart = VBlankEnd + Mode->Height;
        ULONG VBlankReg = ((VBlankEnd & PS4_DCE8_CRTC_TIMING_MASK) << 16) |
                          (VBlankStart & PS4_DCE8_CRTC_TIMING_MASK);
        ULONG VSyncReg = ((Mode->VSyncEnd - Mode->VSyncStart) & PS4_DCE8_CRTC_TIMING_MASK) << 16;
        ULONG VSyncCntl = Mode->VSyncPos ? 0UL : PS4_DCE8_CRTC_SYNC_POL_NEG;

        BOOLEAN TimingsDiffer =
            !CrtcRunning ||
            (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_H_TOTAL) & PS4_DCE8_CRTC_TIMING_MASK) != HTotalReg ||
            Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_H_BLANK_START_END) != HBlankReg ||
            Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_H_SYNC_A) != HSyncReg ||
            (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_H_SYNC_A_CNTL) & PS4_DCE8_CRTC_SYNC_POL_NEG) != HSyncCntl ||
            (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_V_TOTAL) & PS4_DCE8_CRTC_TIMING_MASK) != VTotalReg ||
            Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_V_BLANK_START_END) != VBlankReg ||
            Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_V_SYNC_A) != VSyncReg ||
            (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_V_SYNC_A_CNTL) & PS4_DCE8_CRTC_SYNC_POL_NEG) != VSyncCntl;

        if (TimingsDiffer)
        {
            if (CrtcRunning)
            {
                /*
                 * Never disable a live CRTC or alter H/V totals without a DCE8
                 * AtomBIOS pixel PLL programmer and DP link trainer: doing so
                 * leaves the pixel clock mismatched and breaks MN864729 sync.
                 */
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: DCE8 refusing live CRTC timing switch %lux%lu -> %lux%lu (no PLL/DP trainer)\n",
                         State->ActiveWidth, State->ActiveHeight, Mode->Width, Mode->Height);
                return STATUS_NOT_SUPPORTED;
            }

            /* Blank CRTC and disable MASTER_EN before reprogramming timing registers. */
            BlankCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL,
                               BlankCtrl | PS4_DCE8_CRTC_BLANK_DATA_EN);

            if (CrtcRunning)
            {
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_CONTROL,
                                   CrtcCtrl & ~PS4_DCE8_CRTC_MASTER_EN);
                (VOID)Ps4Dce8WaitForMasterState(State, Pipe, FALSE, 20UL);
            }

            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_H_TOTAL, HTotalReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_H_BLANK_START_END, HBlankReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_H_SYNC_A, HSyncReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_H_SYNC_A_CNTL, HSyncCntl);

            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_V_TOTAL, VTotalReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_V_TOTAL_MIN, VTotalReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_V_TOTAL_MAX, VTotalReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_V_BLANK_START_END, VBlankReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_V_SYNC_A, VSyncReg);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_V_SYNC_A_CNTL, VSyncCntl);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_INTERLACE_CONTROL, 0);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_STEREO_CONTROL, 0);

            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_LB_DATA_FORMAT, 0);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_LB_DESKTOP_HEIGHT, Mode->Height & 0x7FFFUL);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_VIEWPORT_START, 0);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_VIEWPORT_SIZE, ViewportSize);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_SCL_MODE, 0);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_SCL_BYPASS_CONTROL, 0);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_MASTER_UPDATE_MODE, 0);

            Status = Ps4Dce8SetPrimary(State,
                                       PrimaryCpuPhys,
                                       Mode->Pitch,
                                       Mode->Width,
                                       Mode->Height);
            if (!NT_SUCCESS(Status))
                return Status;

            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_CONTROL,
                               CrtcCtrl | PS4_DCE8_CRTC_MASTER_EN);
            if (!Ps4Dce8WaitForMasterState(State, Pipe, TRUE, 10UL))
                return STATUS_IO_TIMEOUT;

            return Ps4Dce8SetPower(State, TRUE);
        }
    }

    /* Update viewport, scaler bypass, and primary surface without touching CRTC timings. */
    if (CrtcRunning)
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_MASTER_UPDATE_LOCK, PS4_DCE8_MASTER_UPDATE_LOCK_BIT);

    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_LB_DESKTOP_HEIGHT, Mode->Height & 0x7FFFUL);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_VIEWPORT_START, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_VIEWPORT_SIZE, ViewportSize);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_SCL_MODE, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_SCL_BYPASS_CONTROL, 0);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_MASTER_UPDATE_MODE, 0);

    Status = Ps4Dce8SetPrimary(State,
                               PrimaryCpuPhys,
                               Mode->Pitch,
                               Mode->Width,
                               Mode->Height);

    if (CrtcRunning)
    {
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_MASTER_UPDATE_LOCK, 0);
        (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_MASTER_UPDATE_LOCK);
    }

    if (!NT_SUCCESS(Status))
        return Status;

    if (!CrtcRunning)
    {
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_CONTROL,
                           CrtcCtrl | PS4_DCE8_CRTC_MASTER_EN);
        if (!Ps4Dce8WaitForMasterState(State, Pipe, TRUE, 10UL))
            return STATUS_IO_TIMEOUT;
    }

    return Ps4Dce8SetPower(State, TRUE);
}

NTSTATUS
Ps4Dce8SetPower(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ BOOLEAN PowerOn)
{
    ULONG Pipe;
    ULONG BlankCtrl;
    ULONG CrtcCtrl;

    if (State == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL))
        return STATUS_INVALID_DEVICE_STATE;

    if (PowerOn)
    {
        CrtcCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL);
        if ((CrtcCtrl & PS4_DCE8_CRTC_MASTER_EN) == 0)
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_CONTROL, CrtcCtrl | PS4_DCE8_CRTC_MASTER_EN);
        if (!Ps4Dce8WaitForMasterState(State, Pipe, TRUE, 10UL))
            return STATUS_IO_TIMEOUT;

        BlankCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL);
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL,
                           BlankCtrl & ~PS4_DCE8_CRTC_BLANK_DATA_EN);
        (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL);
        State->DisplayPoweredOn = TRUE;
    }
    else
    {
        BlankCtrl = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL);
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL,
                           BlankCtrl | PS4_DCE8_CRTC_BLANK_DATA_EN);
        (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_BLANK_CONTROL);
        State->DisplayPoweredOn = FALSE;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Dce8QueryScanLine(
    _In_ const PS4_DCE8_STATE *State,
    _Out_ PULONG ScanLine,
    _Out_ PBOOLEAN InVBlank)
{
    ULONG Pipe;
    ULONG StatusReg;
    ULONG PosReg;
    ULONG VBlankReg;
    ULONG VertCount;
    ULONG VBlankStart;
    ULONG VBlankEnd;
    BOOLEAN VBlank;

    if (ScanLine != NULL)
        *ScanLine = 0;
    if (InVBlank != NULL)
        *InVBlank = TRUE;

    if (State == NULL || ScanLine == NULL || InVBlank == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_STATUS_POSITION))
        return STATUS_INVALID_DEVICE_STATE;

    StatusReg = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS);
    PosReg = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS_POSITION);
    VBlankReg = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_V_BLANK_START_END);

    VBlank = (StatusReg & PS4_DCE8_CRTC_STATUS_V_BLANK) != 0;
    VertCount = (PosReg >> 16) & PS4_DCE8_CRTC_VERT_COUNT_MASK;
    VBlankStart = VBlankReg & PS4_DCE8_CRTC_TIMING_MASK;
    VBlankEnd = (VBlankReg >> 16) & PS4_DCE8_CRTC_TIMING_MASK;

    if (VBlank)
    {
        *ScanLine = 0;
    }
    else if (VBlankStart > VBlankEnd && VertCount >= VBlankEnd && VertCount < VBlankStart)
    {
        *ScanLine = VertCount - VBlankEnd;
    }
    else if (State->ActiveHeight > 0 && VertCount >= State->ActiveHeight)
    {
        *ScanLine = State->ActiveHeight - 1UL;
    }
    else
    {
        *ScanLine = VertCount;
    }

    *InVBlank = VBlank;
    return STATUS_SUCCESS;
}

BOOLEAN
Ps4Dce8WaitForVBlank(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG TimeoutMs)
{
    ULONG Pipe;
    ULONG StartFrame;
    BOOLEAN StartInVblank;
    BOOLEAN SawActive;
    BOOLEAN InVblank;
    PPS4_IH_STATE Ih;

    if (State == NULL || !State->Initialized)
        return FALSE;

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CRTC_STATUS_FRAME_COUNT))
        return FALSE;

    if ((Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL) & PS4_DCE8_CRTC_MASTER_EN) == 0)
        return FALSE;

    if (TimeoutMs == 0)
        TimeoutMs = PS4_DCE8_VBLANK_DEFAULT_TIMEOUT_MS;
    else if (TimeoutMs > PS4_DCE8_VBLANK_MAX_TIMEOUT_MS)
        TimeoutMs = PS4_DCE8_VBLANK_MAX_TIMEOUT_MS;

    StartFrame = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS_FRAME_COUNT) &
                 PS4_DCE8_CRTC_FRAME_COUNT_MASK;
    StartInVblank = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS) &
                     PS4_DCE8_CRTC_STATUS_V_BLANK) != 0;
    SawActive = FALSE;

    Ih = State->Ih;
    if (Ps4IhHasDeliveredVblankIrqs(Ih) &&
        KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        LONG64 StartIrq = InterlockedCompareExchange64(&Ih->IrqVblankCount, 0, 0);
        ULONGLONG Qpc;
        ULONGLONG Deadline = KeQueryInterruptTimePrecise(&Qpc) + (ULONGLONG)TimeoutMs * 10000ULL;
        LARGE_INTEGER WaitTimeout;

        for (;;)
        {
            ULONGLONG Now;
            LONG64 CurIrq;

            (VOID)KeResetEvent(&Ih->VblankEvent);
            InVblank = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS) &
                        PS4_DCE8_CRTC_STATUS_V_BLANK) != 0;
            CurIrq = InterlockedCompareExchange64(&Ih->IrqVblankCount, 0, 0);
            if (!InVblank)
                SawActive = TRUE;
            else if ((!StartInVblank || SawActive) && CurIrq != StartIrq)
                return TRUE;
            if (CurIrq != StartIrq)
                StartIrq = CurIrq;

            Now = KeQueryInterruptTimePrecise(&Qpc);
            if (Now >= Deadline)
                return FALSE;

            WaitTimeout.QuadPart = -(LONGLONG)(Deadline - Now);
            (VOID)KeWaitForSingleObject(&Ih->VblankEvent, Executive, KernelMode, FALSE, &WaitTimeout);
        }
    }

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        ULONGLONG Deadline = KeQueryInterruptTime() + ((ULONGLONG)TimeoutMs * 10000ULL);
        LARGE_INTEGER Interval;

        if (Ih != NULL && Ih->Enabled && !Ps4IhHasDeliveredIrqs(Ih) && StartFrame >= 8UL)
            Ps4IhLogZeroIrqDiagnosticOnce(Ih, "dce8_vblank");

        Interval.QuadPart = -1000LL; /* 100 us */
        for (;;)
        {
            InVblank = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS) &
                        PS4_DCE8_CRTC_STATUS_V_BLANK) != 0;
            if (!InVblank)
                SawActive = TRUE;
            else if (!StartInVblank || SawActive)
                return TRUE;

            if (KeQueryInterruptTime() >= Deadline)
                return FALSE;

            KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        }
    }
    else
    {
        ULONG MaxUs = TimeoutMs * 1000UL;
        ULONG ElapsedUs = 0;

        if (MaxUs > PS4_DCE8_DISPATCH_MAX_STALL_US)
            MaxUs = PS4_DCE8_DISPATCH_MAX_STALL_US;

        for (;;)
        {
            InVblank = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_STATUS) &
                        PS4_DCE8_CRTC_STATUS_V_BLANK) != 0;
            if (!InVblank)
                SawActive = TRUE;
            else if (!StartInVblank || SawActive)
                return TRUE;

            if (ElapsedUs >= MaxUs)
                return FALSE;

            KeStallExecutionProcessor(PS4_DCE8_STALL_STEP_US);
            ElapsedUs += PS4_DCE8_STALL_STEP_US;
        }
    }
}

PHYSICAL_ADDRESS
Ps4Dce8GetScanoutAddress(
    _In_ const PS4_DCE8_STATE *State,
    _In_ PHYSICAL_ADDRESS Fallback)
{
    ULONG Pipe = State->ActiveCrtc;
    ULONG High, Low;
    ULONGLONG Mc;

    if (!State->Initialized ||
        !Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_GRPH_SURFACE_ADDRESS_HIGH_INUSE))
        return Fallback;

    High = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_SURFACE_ADDRESS_HIGH_INUSE);
    Low = Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_SURFACE_ADDRESS_INUSE);
    if (High == MAXULONG || Low == MAXULONG ||
        High != Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_GRPH_SURFACE_ADDRESS_HIGH_INUSE))
        return Fallback;

    Mc = ((ULONGLONG)(High & PS4_DCE8_GRPH_ADDR_HIGH_MASK) << 32) |
         (Low & PS4_DCE8_GRPH_ADDR_LOW_MASK);
    if (Mc >= State->McFbBase && Mc - State->McFbBase < min(State->McFbSize, State->Bar0Size))
        Fallback.QuadPart = State->Bar0Phys + (Mc - State->McFbBase);

    return Fallback;
}

NTSTATUS
Ps4Dce8SetupCursorBuffer(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ ULONGLONG CursorCpuPhys,
    _In_ PVOID CursorVa)
{
    ULONGLONG CursorMc;
    ULONGLONG Offset;

    if (State == NULL || CursorVa == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    if ((CursorCpuPhys & (PS4_DCE8_CURSOR_ALIGN_BYTES - 1ULL)) != 0)
        return STATUS_INVALID_PARAMETER;

    if (!Ps4Dce8CpuPhysToMc(State, CursorCpuPhys, &CursorMc))
        return STATUS_INVALID_PARAMETER;

    Offset = CursorCpuPhys - State->Bar0Phys;
    if (PS4_DCE8_CURSOR_BUF_BYTES > State->Bar0Size - Offset ||
        PS4_DCE8_CURSOR_BUF_BYTES > State->McFbSize - Offset)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Ps4Dce8DisableCursor(State);

    State->CursorVramMc = CursorMc;
    State->CursorVramVa = CursorVa;
    State->CursorWidth = 0;
    State->CursorHeight = 0;
    State->CursorHotX = 0;
    State->CursorHotY = 0;

    RtlZeroMemory(CursorVa, PS4_DCE8_CURSOR_BUF_BYTES);
    Ps4Dce8FlushHdp(State);

    return STATUS_SUCCESS;
}

VOID
Ps4Dce8DisableCursor(
    _Inout_ PPS4_DCE8_STATE State)
{
    ULONG Pipe;
    BOOLEAN CrtcRunning;

    if (State == NULL || !State->Initialized)
        return;

    Pipe = State->ActiveCrtc;
    if (Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CUR2_CONTROL))
    {
        CrtcRunning = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL) &
                       PS4_DCE8_CRTC_MASTER_EN) != 0;

        if (CrtcRunning)
        {
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_UPDATE, PS4_DCE8_CUR_UPDATE_LOCK);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_CONTROL, 0);
            if (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR2_CONTROL) != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR2_CONTROL, 0);
            Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_UPDATE, 0);
            (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR_UPDATE);
        }
        else
        {
            if (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR_CONTROL) != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_CONTROL, 0);
            if (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR2_CONTROL) != 0)
                Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR2_CONTROL, 0);
        }
    }

    State->CursorEnabled = FALSE;
}

NTSTATUS
Ps4Dce8UpdateCursor(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ BOOLEAN Visible,
    _In_ LONG X,
    _In_ LONG Y,
    _In_opt_ const ULONG *PixelsArgb,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG HotX,
    _In_ ULONG HotY)
{
    ULONG Pipe;
    BOOLEAN CrtcRunning;
    LONGLONG Left;
    LONGLONG Top;
    ULONG PosX;
    ULONG PosY;
    ULONG HwHotX;
    ULONG HwHotY;
    ULONG CurCtrl;

    if (State == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    if (!Visible)
    {
        Ps4Dce8DisableCursor(State);
        return STATUS_SUCCESS;
    }

    if (PixelsArgb == NULL && Width == 0 && Height == 0 &&
        State->CursorWidth != 0 && State->CursorHeight != 0)
    {
        Width = State->CursorWidth;
        Height = State->CursorHeight;
    }

    if (State->CursorVramVa == NULL || State->CursorVramMc == 0 ||
        Width == 0 || Height == 0 ||
        Width > PS4_DCE8_CURSOR_MAX_DIM || Height > PS4_DCE8_CURSOR_MAX_DIM)
    {
        Ps4Dce8DisableCursor(State);
        State->CursorWidth = 0;
        State->CursorHeight = 0;
        return STATUS_NOT_SUPPORTED;
    }

    if (PixelsArgb != NULL)
    {
        ULONG Row;
        const UCHAR *SrcBytes;
        UCHAR *DstBase;

        if (PitchBytes < Width * sizeof(ULONG))
        {
            Ps4Dce8DisableCursor(State);
            State->CursorWidth = 0;
            State->CursorHeight = 0;
            return STATUS_INVALID_PARAMETER;
        }

        SrcBytes = (const UCHAR *)PixelsArgb;
        DstBase = (UCHAR *)State->CursorVramVa;

        /* Copy cursor pixels into the 64x64 linear VRAM buffer and zero transparent padding. */
        for (Row = 0; Row < PS4_DCE8_CURSOR_MAX_DIM; Row++)
        {
            ULONG *DstRow = (ULONG *)(DstBase + (SIZE_T)Row * PS4_DCE8_CURSOR_MAX_DIM * sizeof(ULONG));

            if (Row < Height)
            {
                RtlCopyMemory(DstRow, SrcBytes + (SIZE_T)Row * PitchBytes, Width * sizeof(ULONG));
                if (Width < PS4_DCE8_CURSOR_MAX_DIM)
                {
                    RtlZeroMemory(DstRow + Width,
                                  (PS4_DCE8_CURSOR_MAX_DIM - Width) * sizeof(ULONG));
                }
            }
            else
            {
                RtlZeroMemory(DstRow, PS4_DCE8_CURSOR_MAX_DIM * sizeof(ULONG));
            }
        }

        Ps4Dce8FlushHdp(State);
        State->CursorWidth = Width;
        State->CursorHeight = Height;
    }

    State->CursorHotX = HotX;
    State->CursorHotY = HotY;

    /*
     * DCE8 places pixel (CUR_HOT_SPOT_X, CUR_HOT_SPOT_Y) at screen coordinate
     * (CUR_POSITION_X, CUR_POSITION_Y). Compute desired bitmap top-left (Left, Top)
     * and fold negative edges into CUR_HOT_SPOT for smooth left/top clipping.
     */
    Left = (LONGLONG)X - (LONGLONG)HotX;
    Top = (LONGLONG)Y - (LONGLONG)HotY;

    if (Left + (LONGLONG)Width <= 0 ||
        Top + (LONGLONG)Height <= 0 ||
        (State->ActiveWidth != 0 && Left >= (LONGLONG)State->ActiveWidth) ||
        (State->ActiveHeight != 0 && Top >= (LONGLONG)State->ActiveHeight) ||
        Left > (LONGLONG)PS4_DCE8_CUR_POS_MAX ||
        Top > (LONGLONG)PS4_DCE8_CUR_POS_MAX)
    {
        Ps4Dce8DisableCursor(State);
        return STATUS_SUCCESS;
    }

    if (Left < 0)
    {
        PosX = 0;
        HwHotX = (ULONG)(-Left);
    }
    else
    {
        PosX = (ULONG)Left;
        HwHotX = 0;
    }

    if (Top < 0)
    {
        PosY = 0;
        HwHotY = (ULONG)(-Top);
    }
    else
    {
        PosY = (ULONG)Top;
        HwHotY = 0;
    }

    Pipe = State->ActiveCrtc;
    if (!Ps4Dce8PipeRegInBounds(State, Pipe, PS4_DCE8_CUR2_CONTROL))
        return STATUS_INVALID_DEVICE_STATE;

    CrtcRunning = (Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CRTC_CONTROL) &
                   PS4_DCE8_CRTC_MASTER_EN) != 0;

    if (CrtcRunning)
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_UPDATE, PS4_DCE8_CUR_UPDATE_LOCK);

    /* Write HIGH before LOW per DCE8 cursor surface address latching rules. */
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_SURFACE_ADDRESS_HIGH,
                       (ULONG)((State->CursorVramMc >> 32) & PS4_DCE8_GRPH_ADDR_HIGH_MASK));
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_SURFACE_ADDRESS,
                       (ULONG)(State->CursorVramMc & 0xFFFFFFFFULL));

    /* Always program 64x64 to match the 64-pixel linear stride (padding is alpha=0). */
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_SIZE,
                       ((PS4_DCE8_CURSOR_MAX_DIM - 1UL) << 16) |
                       (PS4_DCE8_CURSOR_MAX_DIM - 1UL));
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_HOT_SPOT,
                       ((HwHotX & PS4_DCE8_CUR_HOT_MASK) << 16) |
                       (HwHotY & PS4_DCE8_CUR_HOT_MASK));
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_POSITION,
                       ((PosX & PS4_DCE8_CUR_POS_MAX) << 16) |
                       (PosY & PS4_DCE8_CUR_POS_MAX));

    CurCtrl = PS4_DCE8_CUR_EN |
              (PS4_DCE8_CUR_MODE_24_8_UNPRE_MULT << PS4_DCE8_CUR_MODE_SHIFT) |
              (PS4_DCE8_CUR_URGENT_1_2 << PS4_DCE8_CUR_URGENT_SHIFT);
    Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_CONTROL, CurCtrl);

    if (CrtcRunning)
    {
        Ps4Dce8PipeWrite32(State, Pipe, PS4_DCE8_CUR_UPDATE, 0);
        (VOID)Ps4Dce8PipeRead32(State, Pipe, PS4_DCE8_CUR_UPDATE);
    }

    State->CursorEnabled = TRUE;
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4Dce8DigRegInBounds(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Dig,
    _In_ ULONG RegOffset)
{
    if (Dig >= PS4_DCE8_NUM_DIG)
        return FALSE;
    return Ps4Dce8RegInBounds(State, RegOffset + g_Ps4Dce8DigByteOffsets[Dig]);
}

static ULONG
Ps4Dce8DigRead32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Dig,
    _In_ ULONG RegOffset)
{
    return Ps4Dce8Read32(State, RegOffset + g_Ps4Dce8DigByteOffsets[Dig]);
}

static VOID
Ps4Dce8DigWrite32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Dig,
    _In_ ULONG RegOffset,
    _In_ ULONG Value)
{
    Ps4Dce8Write32(State, RegOffset + g_Ps4Dce8DigByteOffsets[Dig], Value);
}

static ULONG
Ps4Dce8AzEndpointRead32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Index)
{
    Ps4Dce8Write32(State, PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_INDEX, Index);
    return Ps4Dce8Read32(State, PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_DATA);
}

static VOID
Ps4Dce8AzEndpointWrite32(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG Index,
    _In_ ULONG Value)
{
    Ps4Dce8Write32(State, PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_INDEX, Index);
    Ps4Dce8Write32(State, PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_DATA, Value);
}

static ULONG
Ps4Dce8DetectActiveDig(
    _In_ const PS4_DCE8_STATE *State)
{
    ULONG FallbackActive = (ULONG)-1;
    ULONG Dig;

    for (Dig = 0; Dig < PS4_DCE8_NUM_DIG; Dig++)
    {
        ULONG VidStream;
        ULONG DigFe;

        if (!Ps4Dce8DigRegInBounds(State, Dig, PS4_DCE8_DP_VID_STREAM_CNTL))
            continue;

        VidStream = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_DP_VID_STREAM_CNTL);
        if ((VidStream & (PS4_DCE8_DP_VID_STREAM_ENABLE | PS4_DCE8_DP_VID_STREAM_STATUS)) == 0)
            continue;

        if (FallbackActive == (ULONG)-1)
            FallbackActive = Dig;

        DigFe = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_DIG_FE_CNTL);
        if ((DigFe & PS4_DCE8_DIG_SOURCE_SELECT_MASK) == State->ActiveCrtc)
            return Dig;
    }

    return (FallbackActive != (ULONG)-1) ? FallbackActive : (ULONG)-1;
}

/* Returns the offset of an ATOM data table, or 0 without a usable one. */
static ULONG
Ps4Dce8FindVbiosTable(
    _In_reads_bytes_(PS4_DCE8_VBIOS_SHADOW_SIZE) const UCHAR *Rom,
    _In_ ULONG ListOffset,
    _In_ UCHAR Major,
    _In_ UCHAR Minor,
    _In_ ULONG MinimumSize)
{
    ULONG Size, Pcir, Header, Master, Info, InfoSize;
    USHORT DeviceId;

    /* PCI option ROM and ATOM_ROM_HEADER. */
    Size = Rom[2] * 512UL;
    if (Rom[0] != 0x55 || Rom[1] != 0xAA || Size < 512 || Size > PS4_DCE8_VBIOS_SHADOW_SIZE)
        return 0;

    Pcir = *(const UNALIGNED USHORT *)(Rom + 0x18);
    if (Pcir > Size - 8 || RtlCompareMemory(Rom + Pcir, "PCIR\x02\x10", 6) != 6)
        return 0;
    DeviceId = *(const UNALIGNED USHORT *)(Rom + Pcir + 6);
    if (DeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_FAT &&
        DeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_PLUS &&
        DeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        DeviceId != PS4GPU_PCI_DEVICE_GLADIUS)
        return 0;

    Header = *(const UNALIGNED USHORT *)(Rom + 0x48);
    if (Header > Size - 0x22 || RtlCompareMemory(Rom + Header + 4, "ATOM", 4) != 4)
        return 0;
    Master = *(const UNALIGNED USHORT *)(Rom + Header + 0x20);
    if (!Master || Master > Size - (ListOffset + 2) ||
        *(const UNALIGNED USHORT *)(Rom + Master) < ListOffset + 2)
        return 0;
    Info = *(const UNALIGNED USHORT *)(Rom + Master + ListOffset);
    if (!Info || Info > Size - MinimumSize)
        return 0;
    InfoSize = *(const UNALIGNED USHORT *)(Rom + Info);
    if (InfoSize < MinimumSize || InfoSize > Size - Info || Rom[Info + 2] != Major || Rom[Info + 3] != Minor)
        return 0;

    return Info;
}

static ULONG
Ps4Dce8ParseGpuPllVco(
    _In_reads_bytes_(PS4_DCE8_VBIOS_SHADOW_SIZE) const UCHAR *Rom)
{
    /* ATOM_FIRMWARE_INFO_V2_2 */
    ULONG Info = Ps4Dce8FindVbiosTable(Rom, PS4_DCE8_ATOM_FIRMWARE_INFO, 2, 2, 24);

    return Info ? *(const UNALIGNED ULONG *)(Rom + Info + 20) : 0;
}

/*
 * Returns the offset of the ATOM_ASIC_SS_ASSIGNMENT_V3 that applies to DPREFCLK,
 * or 0 without spread spectrum. As in Linux dce_clock_read_ss_info: the first
 * GPU PLL entry, then the first DisplayPort one. A zero percentage means off.
 */
static ULONG
Ps4Dce8FindDpRefSpread(
    _In_reads_bytes_(PS4_DCE8_VBIOS_SHADOW_SIZE) const UCHAR *Rom)
{
    static const UCHAR Clocks[] = { PS4_DCE8_ATOM_SS_ON_GPUPLL, PS4_DCE8_ATOM_SS_ON_DP };
    ULONG Info, End, Entry, i;

    Info = Ps4Dce8FindVbiosTable(Rom, PS4_DCE8_ATOM_INTERNAL_SS_INFO, 3, 1, 4 + PS4_DCE8_ATOM_SS_ENTRY_SIZE);
    if (!Info)
        return 0;
    End = Info + *(const UNALIGNED USHORT *)(Rom + Info);

    for (i = 0; i < sizeof(Clocks) / sizeof(Clocks[0]); i++)
    {
        for (Entry = Info + 4; Entry + PS4_DCE8_ATOM_SS_ENTRY_SIZE <= End; Entry += PS4_DCE8_ATOM_SS_ENTRY_SIZE)
        {
            if (Rom[Entry + 8] != Clocks[i])
                continue;
            if (*(const UNALIGNED USHORT *)(Rom + Entry + 4) != 0)
                return Entry;
            break;
        }
    }
    return 0;
}

/* Down spread lowers the average clock by half of its peak percentage. */
static ULONG
Ps4Dce8SpreadToPpm(
    _In_ ULONG Percentage,
    _In_ UCHAR Mode)
{
    if (Mode & PS4_DCE8_ATOM_SS_CENTER_SPREAD)
        return 0;
    return Percentage * ((Mode & PS4_DCE8_ATOM_SS_PERCENT_DIV_1000) ? 5UL : 50UL);
}

static ULONG
Ps4Dce8DtoModuleFromReference(
    _In_ ULONG Vco10Khz,
    _In_ ULONG Dentist,
    _In_ ULONG SpreadPpm)
{
    ULONG Code, Divider100;
    ULONGLONG Module;

    Code = (Dentist & PS4_DCE8_DENTIST_DPREFCLK_DIV_MASK) >> PS4_DCE8_DENTIST_DPREFCLK_DIV_SHIFT;
    if (!Vco10Khz || Dentist == MAXULONG || Code < 8 || SpreadPpm > PS4_DCE8_MAX_AUDIO_SPREAD_PPM)
        return 0;

    /* DCE8 DFS divider steps: 1/4, 1/2, and 1, starting at 2, 16, and 32. */
    if (Code < 64)
        Divider100 = Code * 25;
    else if (Code < 96)
        Divider100 = (Code - 32) * 50;
    else
        Divider100 = (Code - 64) * 100;

    Module = ((ULONGLONG)Vco10Khz * 10000 + Divider100 / 2) / Divider100;
    Module = (Module * (1000000 - SpreadPpm) + 500000) / 1000000;
    return (Module <= MAXULONG) ? (ULONG)Module : 0;
}

static ULONG
Ps4Dce8GetDtoModule(
    _In_ const PS4_DCE8_STATE *State)
{
    PHYSICAL_ADDRESS Physical;
    const UCHAR *Rom;
    const char *Source = "default";
    ULONG Vco10Khz, Dentist, Entry, Module;
    ULONG Percentage = 0, SpreadPpm = PS4_DCE8_DEFAULT_AUDIO_SPREAD_PPM;
    UCHAR Clock = 0, Mode = 0;

    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return 0;

    Physical.QuadPart = PS4_DCE8_VBIOS_SHADOW_BASE;
    Rom = MmMapIoSpaceEx(Physical, PS4_DCE8_VBIOS_SHADOW_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    if (!Rom)
        return 0;
    Vco10Khz = Ps4Dce8ParseGpuPllVco(Rom);
    Entry = Ps4Dce8FindDpRefSpread(Rom);
    if (Entry)
    {
        Percentage = *(const UNALIGNED USHORT *)(Rom + Entry + 4);
        Clock = Rom[Entry + 8];
        Mode = Rom[Entry + 9];
        SpreadPpm = Ps4Dce8SpreadToPpm(Percentage, Mode);
        Source = "VBIOS";
    }
    MmUnmapIoSpace((PVOID)Rom, PS4_DCE8_VBIOS_SHADOW_SIZE);

    if (State->AudioSpreadOverride)
    {
        SpreadPpm = State->AudioSpreadPpm;
        Source = "registry";
    }
    else if (SpreadPpm > PS4_DCE8_MAX_AUDIO_SPREAD_PPM)
    {
        SpreadPpm = 0;
        Source = "VBIOS value rejected";
    }

    Dentist = Ps4Dce8Read32(State, PS4_DCE8_DENTIST_DISPCLK_CNTL);
    Module = Ps4Dce8DtoModuleFromReference(Vco10Khz, Dentist, SpreadPpm);

    /* Boot level reaches the UART without verbose logging. */
    Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: audio DTO1 vco=%lu0kHz dentist=0x%08lx "
              "vbios_ss(clock=%u pct=%lu mode=0x%02x) spread=%luppm (%s) phase/module=%lu/%lu\n",
              Vco10Khz, Dentist, Clock, Percentage, Mode, SpreadPpm, Source,
              PS4_DCE8_DCCG_AUDIO_DTO1_PHASE_24MHZ, Module);
    return Module;
}

/*
 * Configure AMD DCE8.1 DisplayPort audio (DTO1 clock, Azalia Pin 0 endpoint,
 * AFMT audio formatter, and DP secondary data packets) for the active DP->HDMI
 * output feeding Panasonic MN864729/MN86471A.
 *
 * Strictly safe on a live UEFI-preserved display link: never touches CRTC
 * timings, pixel PLLs, primary surface registers, or DP_VID_STREAM_CNTL.
 */
NTSTATUS
Ps4Dce8ConfigureAudio(
    _Inout_ PPS4_DCE8_STATE State)
{
    ULONG Dig;
    ULONG DtoSrc;
    ULONG Dto1Phase;
    ULONG Dto1Module;
    ULONG PinCfg;
    ULONG Hpd;
    ULONG Speaker;
    ULONG Reg;

    if (State == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!State->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    if (!Ps4Dce8RegInBounds(State, PS4_DCE8_AZALIA_F0_CODEC_ENDPOINT_DATA) ||
        !Ps4Dce8RegInBounds(State, PS4_DCE8_DCCG_AUDIO_DTO1_MODULE))
    {
        return STATUS_INVALID_DEVICE_STATE;
    }

    Dig = Ps4Dce8DetectActiveDig(State);
    if (Dig == (ULONG)-1)
        return STATUS_DEVICE_NOT_READY;
    if (!Ps4Dce8DigRegInBounds(State, Dig, PS4_DCE8_DP_VID_STREAM_CNTL))
        return STATUS_INVALID_DEVICE_STATE;

    /*
     * 1. DTO1 generates a 24 MHz audio reference from DPREFCLK, not DISPCLK.
     * Use the GPU PLL and live DENTIST divider as in Radeon dce6_dp_audio_set_dto,
     * lowered to the average of a spread clock as in amdgpu dce_get_dp_ref_freq_khz.
     */
    DtoSrc = Ps4Dce8Read32(State, PS4_DCE8_DCCG_AUDIO_DTO_SOURCE);
    DtoSrc = (DtoSrc & ~PS4_DCE8_DCCG_AUDIO_DTO_SEL_MASK) | PS4_DCE8_DCCG_AUDIO_DTO_SEL_DTO1;
    Ps4Dce8Write32(State, PS4_DCE8_DCCG_AUDIO_DTO_SOURCE, DtoSrc);

    Dto1Module = Ps4Dce8GetDtoModule(State);
    if (Dto1Module)
    {
        Dto1Phase = PS4_DCE8_DCCG_AUDIO_DTO1_PHASE_24MHZ;
        Ps4Dce8Write32(State, PS4_DCE8_DCCG_AUDIO_DTO1_MODULE, Dto1Module);
        Ps4Dce8Write32(State, PS4_DCE8_DCCG_AUDIO_DTO1_PHASE, Dto1Phase);
    }
    else
    {
        Dto1Phase = Ps4Dce8Read32(State, PS4_DCE8_DCCG_AUDIO_DTO1_PHASE);
        Dto1Module = Ps4Dce8Read32(State, PS4_DCE8_DCCG_AUDIO_DTO1_MODULE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: DCE8 DPREFCLK unavailable; %s DTO1\n",
                  (Dto1Phase && Dto1Module) ? "preserving existing" : "using 600 MHz fallback for");
        if (!Dto1Phase || !Dto1Module)
        {
            Dto1Phase = PS4_DCE8_DCCG_AUDIO_DTO1_PHASE_24MHZ;
            Dto1Module = PS4_DCE8_DCCG_AUDIO_DTO1_DEFAULT_MODULE;
            Ps4Dce8Write32(State, PS4_DCE8_DCCG_AUDIO_DTO1_MODULE, Dto1Module);
            Ps4Dce8Write32(State, PS4_DCE8_DCCG_AUDIO_DTO1_PHASE, Dto1Phase);
        }
    }

    DtoSrc |= PS4_DCE8_DCCG_AUDIO_DTO2_USE_512FBR_DTO;
    Ps4Dce8Write32(State, PS4_DCE8_DCCG_AUDIO_DTO_SOURCE, DtoSrc);

    /*
     * 2. Azalia Pin 0 endpoint configuration (BAR5 0x5E00/0x5E04).
     * Disable clock gating during endpoint register updates, preserve valid
     * ps4-kexec Pin Configuration Default (0x185600F0), advertise 2ch 48 kHz
     * LPCM DP sink capabilities, then assert AUDIO_ENABLED so the AMD HDMI
     * HDA codec (1002:9921) reports Presence Detect = 1.
     */
    Hpd = Ps4Dce8AzEndpointRead32(State, PS4_DCE8_IX_AZ_PIN_HOT_PLUG_CONTROL);
    Ps4Dce8AzEndpointWrite32(State, PS4_DCE8_IX_AZ_PIN_HOT_PLUG_CONTROL,
                             Hpd | PS4_DCE8_AZ_HPD_CLOCK_GATING_DISABLE);

    PinCfg = Ps4Dce8AzEndpointRead32(State, PS4_DCE8_IX_AZ_PIN_CONFIG_DEFAULT);
    if (PinCfg == 0 || PinCfg == 0xFFFFFFFFUL || ((PinCfg >> 30) & 0x3UL) == 1UL)
    {
        PinCfg = PS4_DCE8_AZ_DEFAULT_PIN_CONFIG;
        Ps4Dce8AzEndpointWrite32(State, PS4_DCE8_IX_AZ_PIN_CONFIG_DEFAULT, PinCfg);
    }

    Speaker = Ps4Dce8AzEndpointRead32(State, PS4_DCE8_IX_AZ_PIN_CHANNEL_SPEAKER);
    Speaker &= ~(PS4_DCE8_AZ_SPEAKER_ALLOC_MASK | PS4_DCE8_AZ_HDMI_CONNECTION);
    Speaker |= (PS4_DCE8_AZ_SPEAKER_FL_FR | PS4_DCE8_AZ_DP_CONNECTION);
    Ps4Dce8AzEndpointWrite32(State, PS4_DCE8_IX_AZ_PIN_CHANNEL_SPEAKER, Speaker);

    Ps4Dce8AzEndpointWrite32(State, PS4_DCE8_IX_AZ_PIN_AUDIO_DESCRIPTOR0,
                             PS4_DCE8_AZ_LPCM_2CH_48K_SAD);

    Hpd &= ~PS4_DCE8_AZ_HPD_CLOCK_GATING_DISABLE;
    Hpd |= PS4_DCE8_AZ_HPD_AUDIO_ENABLED;
    Ps4Dce8AzEndpointWrite32(State, PS4_DCE8_IX_AZ_PIN_HOT_PLUG_CONTROL, Hpd);

    /*
     * 3. AFMT audio formatter on active DIG (maps Azalia Pin 0 -> DP stream).
     * Note: DCE8 does not have AFMT_CNTL (added on DCE11).
     */
    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_AFMT_AUDIO_SRC_CONTROL);
    Reg &= ~PS4_DCE8_AFMT_AUDIO_SRC_SELECT_MASK; /* Pin 0 */
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_AUDIO_SRC_CONTROL, Reg);

    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_AFMT_60958_0);
    Reg &= ~(PS4_DCE8_AFMT_60958_0_CH_L_MASK | PS4_DCE8_AFMT_60958_0_CLK_ACC_MASK);
    Reg |= (1UL << PS4_DCE8_AFMT_60958_0_CH_L_SHIFT);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_60958_0, Reg);

    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_AFMT_60958_1);
    Reg &= ~PS4_DCE8_AFMT_60958_1_CH_R_MASK;
    Reg |= (2UL << PS4_DCE8_AFMT_60958_1_CH_R_SHIFT);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_60958_1, Reg);

    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_60958_2,
                      (3UL << 0) | (4UL << 4) | (5UL << 8) |
                      (6UL << 12) | (7UL << 16) | (8UL << 20));

    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_RAMP_CONTROL0, 0x00FFFFFFUL);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_RAMP_CONTROL1, 0x007FFFFFUL);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_RAMP_CONTROL2, 0x00000001UL);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_RAMP_CONTROL3, 0x00000001UL);

    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_AFMT_INFOFRAME_CONTROL0);
    Reg &= ~PS4_DCE8_AFMT_INFO_AUDIO_SOURCE; /* HW/Azalia generates CEA-861 Audio InfoFrame */
    Reg |= PS4_DCE8_AFMT_INFO_AUDIO_UPDATE;
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_INFOFRAME_CONTROL0, Reg);

    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_AFMT_AUDIO_PACKET_CONTROL2);
    Reg &= ~(PS4_DCE8_AFMT_PKT2_LAYOUT_OVRD |
             PS4_DCE8_AFMT_PKT2_OSF_OVRD |
             PS4_DCE8_AFMT_PKT2_CH_EN_MASK);
    Reg |= (PS4_DCE8_AFMT_PKT2_ALL_CH_EN << PS4_DCE8_AFMT_PKT2_CH_EN_SHIFT);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_AUDIO_PACKET_CONTROL2, Reg);

    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_AFMT_AUDIO_PACKET_CONTROL);
    Reg |= (PS4_DCE8_AFMT_PKT_SAMPLE_SEND |
            PS4_DCE8_AFMT_PKT_RESET_FIFO_DIS |
            PS4_DCE8_AFMT_PKT_60958_CS_UPDATE);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_AFMT_AUDIO_PACKET_CONTROL, Reg);

    /*
     * 4. DisplayPort Secondary Data Packets (ASP/ATP/AIP + STREAM_ENABLE last)
     * per Linux dce110_se_setup_dp_audio + dce110_se_enable_dp_audio.
     */
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_DP_SEC_AUD_N, PS4_DCE8_DP_SEC_AUD_N_DEFAULT);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_DP_SEC_TIMESTAMP, PS4_DCE8_DP_SEC_TIMESTAMP_AUTO_CALC);

    Reg = Ps4Dce8DigRead32(State, Dig, PS4_DCE8_DP_SEC_CNTL);
    Reg |= PS4_DCE8_DP_SEC_ASP_ENABLE;
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_DP_SEC_CNTL, Reg);

    Reg |= (PS4_DCE8_DP_SEC_ATP_ENABLE | PS4_DCE8_DP_SEC_AIP_ENABLE);
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_DP_SEC_CNTL, Reg);

    Reg |= PS4_DCE8_DP_SEC_STREAM_ENABLE;
    Ps4Dce8DigWrite32(State, Dig, PS4_DCE8_DP_SEC_CNTL, Reg);

    State->ActiveDig = Dig;
    State->AudioConfigured = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: DCE8 DP audio enabled (CRTC%lu->DIG%lu DTO_SRC=0x%08lx DTO1=%lu/%lu "
              "AZ_CFG=0x%08lx AZ_HPD=0x%08lx DP_SEC_CNTL=0x%08lx)\n",
              State->ActiveCrtc, Dig, DtoSrc, Dto1Phase, Dto1Module, PinCfg, Hpd, Reg);
    return STATUS_SUCCESS;
}
