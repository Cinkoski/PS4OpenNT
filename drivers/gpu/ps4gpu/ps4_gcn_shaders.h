/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Verified AMD GCN 1.1 (Sea Islands / CIK / gfx704 / Bonaire /
 *              Liverpool / Gladius) machine-code shaders for GFX7 3D graphics
 *              and MEC compute pipelines
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 *
 * All seven shader binaries below were assembled with LLVM (`llvm-mc
 * -triple=amdgcn-- -mcpu=bonaire -filetype=obj`) and bit-verified against
 * the AMD Sea Islands (GCN 1.1) ISA specification.
 */

#pragma once

#include <ntddk.h>

/* ============================================================================
 * Shader BO layout (256-byte aligned offsets inside 16 KiB PS4_GFX3D_STATE.ShaderBo)
 * ============================================================================ */

#define PS4_GCN_SHADER_ALIGN_BYTES          256UL
#define PS4_GCN_VS_COLOR_OFFSET             0x0000UL
#define PS4_GCN_PS_COLOR_OFFSET             0x0100UL
#define PS4_GCN_VS_TEX_OFFSET               0x0200UL
#define PS4_GCN_PS_TEX_OFFSET               0x0300UL
#define PS4_GCN_CS_MAD_OFFSET               0x0400UL
#define PS4_GCN_VS_COLOR_MVP_OFFSET         0x0500UL
#define PS4_GCN_VS_TEX_MVP_OFFSET           0x0600UL
#define PS4_GCN_CS_CLEAR_RAW_OFFSET         0x0700UL
#define PS4_GCN_CS_CLEAR_TYPED_BUF_OFFSET   0x0800UL
#define PS4_GCN_CS_CLEAR_IMG_OFFSET         0x0900UL
#define PS4_GCN_CS_CLEAR_IMG_DA_OFFSET      0x0A00UL
#define PS4_GCN_CS_CLEAR_IMG_1D_DA_OFFSET   0x0B00UL
#define PS4_GCN_PS_VOLUME_BLIT_OFFSET       0x0C00UL
#define PS4_GCN_CS_STORE_PROBE_OFFSET       0x0D00UL
#define PS4_GCN_CS_STATS_PROBE_OFFSET       0x0E00UL
#define PS4_GCN_CS_OCCLUSION_PROBE_OFFSET   0x0F00UL
#define PS4_GCN_VS_OCCLUSION_PROBE_OFFSET   0x1000UL
#define PS4_GCN_PS_OCCLUSION_PROBE_OFFSET   0x1100UL
#define PS4_GCN_CS_RESOLVE4_OFFSET         0x1200UL
#define PS4_GCN_CS_RESOLVE8_OFFSET         0x1300UL
#define PS4_GCN_CS_MSAA_SAMPLE_OFFSET      0x1400UL
#define PS4_GCN_CS_FMASK_SAMPLE_OFFSET     0x1500UL
#define PS4_GCN_CS_SRGB_RESOLVE_OFFSET     0x1600UL
#define PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET 0x1800UL
#define PS4_GCN_VS_SO_PROBE_OFFSET         0x1900UL
#define PS4_GCN_CS_MSAA_ARRAY_OFFSET       0x1A00UL
#define PS4_GCN_VS_SO_DXBC_PROBE_OFFSET    0x1B00UL
#define PS4_GCN_CS_FMASK_ARRAY_OFFSET      0x1C00UL
#define PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET 0x1D00UL
#define PS4_GCN_VS_SO_SLOTS_PROBE_OFFSET   0x1E00UL
#define PS4_GCN_PS_MSAA_INTEGER32_CLEAR_OFFSET 0x2000UL
#define PS4_GCN_RSRC1_VS_SO_PROBE          0x002C00C1UL /* 8 VGPRs, 32 SGPRs */
#define PS4_GCN_RSRC1_CS_RESOLVE           0x000F0102UL /* 12 VGPRs, 40 SGPRs */
#define PS4_GCN_CS_STORE_PROBE_VALUE        0x13579BDFUL

/* ============================================================================
 * Shader Resource Register Constants (CIK / GFX 7.2 verified)
 *
 * PGM_RSRC1:
 *   VGPRS       [5:0]   = ceil(num_vgprs / 4) - 1
 *   SGPRS       [9:6]   = ceil(num_sgprs / 8) - 1
 *   FLOAT_MODE  [19:12] = 0xC0 (VS/PS: RNE, fp32 FTZ) or 0xF0 (CS: IEEE-754 denorms)
 *   DX10_CLAMP  [21]    = 1 for VS/PS, 0 for exact IEEE-754 CS
 *
 * PGM_RSRC2:
 *   SCRATCH_EN  [0]     = 0
 *   USER_SGPR   [5:1]   = number of SPI_SHADER_USER_DATA / COMPUTE_USER_DATA SGPRs
 *   TGID_X_EN   [7]     = 1 for 1D compute dispatch (supplies workgroup_id.x)
 *
 * PGM_RSRC3 (SH register):
 *   CU_EN       [15:0]  = 0xFFFF (enable all CUs per SH)
 * ============================================================================ */

#define PS4_GCN_RSRC1_VS_COLOR              0x002C0002UL /* VGPRS=2(12), SGPRS=0(8), FLOAT=0xC0, DX10_CLAMP=1 */
#define PS4_GCN_RSRC2_VS_COLOR              0x00000008UL /* USER_SGPR=4 (s[0:3] = V#) */

#define PS4_GCN_RSRC1_PS_COLOR              0x002C0001UL /* VGPRS=1(8),  SGPRS=0(8), FLOAT=0xC0, DX10_CLAMP=1 */
#define PS4_GCN_RSRC2_PS_COLOR              0x00000000UL /* USER_SGPR=0 (s0 = SPI prim_mask -> m0) */

#define PS4_GCN_RSRC1_VS_TEX                0x002C0003UL /* VGPRS=3(16), SGPRS=0(8), FLOAT=0xC0, DX10_CLAMP=1 */
#define PS4_GCN_RSRC2_VS_TEX                0x00000008UL /* USER_SGPR=4 (s[0:3] = V#) */

#define PS4_GCN_RSRC1_PS_TEX                0x002C0042UL /* VGPRS=2(12), SGPRS=1(16), FLOAT=0xC0, DX10_CLAMP=1 */
#define PS4_GCN_RSRC2_PS_TEX                0x00000018UL /* USER_SGPR=12 (s[0:7]=T#, s[8:11]=S#, s12=prim_mask) */
#define PS4_GCN_RSRC2_PS_VOLUME_BLIT        0x0000001AUL /* USER_SGPR=13 (s12=Z, s13=prim_mask) */

#define PS4_GCN_RSRC1_CS_MAD                0x000F0080UL /* VGPRS=0(4),  SGPRS=2(24), FLOAT=0xF0 (IEEE-754) */
#define PS4_GCN_RSRC1_CS_OCCLUSION_PROBE    0x000F00C1UL /* VGPRS=1(8),  SGPRS=3(32), FLOAT=0xF0 */
#define PS4_GCN_RSRC1_VS_OCCLUSION_PROBE    0x002C0041UL /* VGPRS=1(8), SGPRS=1(16) */
#define PS4_GCN_RSRC1_PS_OCCLUSION_PROBE    0x002C0040UL /* VGPRS=0(4), SGPRS=1(16) */
#define PS4_GCN_RSRC2_CS_MAD                0x00000096UL /* USER_SGPR=11, TGID_X_EN=1 (s11=tgid_x, v0=tid_x) */

#define PS4_GCN_RSRC1_VS_COLOR_MVP          0x002C0083UL /* VGPRS=3(16), SGPRS=2(24), FLOAT=0xC0, DX10_CLAMP=1 */
#define PS4_GCN_RSRC2_VS_COLOR_MVP          0x00000010UL /* USER_SGPR=8 (s[0:3]=V#, s[4:7]=C# 64B MVP) */

#define PS4_GCN_RSRC1_VS_TEX_MVP            0x002C0084UL /* VGPRS=4(20), SGPRS=2(24), FLOAT=0xC0, DX10_CLAMP=1 */
#define PS4_GCN_RSRC2_VS_TEX_MVP            0x00000010UL /* USER_SGPR=8 (s[0:3]=V#, s[4:7]=C# 64B MVP) */

#define PS4_GCN_RSRC1_CS_CLEAR_RAW          0x000F0040UL /* VGPRS=0(4),  SGPRS=1(16), FLOAT=0xF0 */
#define PS4_GCN_RSRC2_CS_CLEAR_RAW          0x0000008CUL /* USER_SGPR=6,  TGID_X_EN=1 */

#define PS4_GCN_RSRC1_CS_CLEAR_TYPED_BUF    0x000F0081UL /* VGPRS=1(8),  SGPRS=2(24), FLOAT=0xF0 */
#define PS4_GCN_RSRC2_CS_CLEAR_TYPED_BUF    0x00000092UL /* USER_SGPR=9,  TGID_X_EN=1 */

#define PS4_GCN_RSRC1_CS_CLEAR_IMG          0x000F0081UL /* VGPRS=1(8),  SGPRS=2(24), FLOAT=0xF0 */
#define PS4_GCN_RSRC2_CS_CLEAR_IMG          0x00000B98UL /* USER_SGPR=12, TGID_XYZ_EN=1, TIDIG_COMP_CNT=1 */
#define PS4_GCN_RSRC2_CS_CLEAR_IMG_1D_DA    0x00000198UL /* USER_SGPR=12, TGID_XY_EN=1,  TIDIG_COMP_CNT=0 */

#define PS4_GCN_RSRC3_CU_EN_ALL             0x0000FFFFUL

/* ============================================================================
 * 1. Vertex Shader: Ps4GcnVsColor (11 DWORDs / 44 bytes)
 *
 * Fetches PS4GPU_VERTEX (48-byte stride) from raw buffer descriptor V# in s[0:3]:
 *   offset +0:  float4 pos   (X, Y, Z, W) -> exp pos0 (DONE=1)
 *   offset +16: float4 color (R, G, B, A) -> exp param0 (DONE=0)
 * Hardware input: v0 = vertex_id.
 * ============================================================================ */

static const ULONG Ps4GcnVsColor[] =
{
    /* +0x00 */ 0x160200B0UL,               /* v_mul_u32_u24_e32 v1, 48, v0 */
    /* +0x04 */ 0xE0381000UL, 0x80000401UL, /* buffer_load_dwordx4 v[4:7], v1, s[0:3], 0 offen */
    /* +0x0C */ 0xE0381010UL, 0x80000801UL, /* buffer_load_dwordx4 v[8:11], v1, s[0:3], 0 offen offset:16 */
    /* +0x14 */ 0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    /* +0x18 */ 0xF80008CFUL, 0x07060504UL, /* exp pos0 v4, v5, v6, v7 done */
    /* +0x20 */ 0xF800020FUL, 0x0B0A0908UL, /* exp param0 v8, v9, v10, v11 */
    /* +0x28 */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 2. Pixel Shader: Ps4GcnPsColor (12 DWORDs / 48 bytes)
 *
 * Interpolates param0 (attr0.xyzw = RGBA) using perspective-center barycentrics
 * (v0 = I, v1 = J) and SPI LDS parameter offset in s0 (-> m0), then exports
 * uncompressed 32-bit float RGBA to MRT0 (SPI_SHADER_32_ABGR, DONE=1, VM=1).
 * ============================================================================ */

static const ULONG Ps4GcnPsColor[] =
{
    /* +0x00 */ 0xBEFC0300UL,               /* s_mov_b32 m0, s0 */
    /* +0x04 */ 0xC8080000UL,               /* v_interp_p1_f32 v2, v0, attr0.x */
    /* +0x08 */ 0xC80C0100UL,               /* v_interp_p1_f32 v3, v0, attr0.y */
    /* +0x0C */ 0xC8100200UL,               /* v_interp_p1_f32 v4, v0, attr0.z */
    /* +0x10 */ 0xC8140300UL,               /* v_interp_p1_f32 v5, v0, attr0.w */
    /* +0x14 */ 0xC8090001UL,               /* v_interp_p2_f32 v2, v1, attr0.x */
    /* +0x18 */ 0xC80D0101UL,               /* v_interp_p2_f32 v3, v1, attr0.y */
    /* +0x1C */ 0xC8110201UL,               /* v_interp_p2_f32 v4, v1, attr0.z */
    /* +0x20 */ 0xC8150301UL,               /* v_interp_p2_f32 v5, v1, attr0.w */
    /* +0x24 */ 0xF800180FUL, 0x05040302UL, /* exp mrt0 v2, v3, v4, v5 done vm */
    /* +0x2C */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 3. Vertex Shader: Ps4GcnVsTex (15 DWORDs / 60 bytes)
 *
 * Fetches PS4GPU_VERTEX (48-byte stride) from raw buffer descriptor V# in s[0:3]:
 *   offset +0:  float4 pos   (X, Y, Z, W) -> exp pos0 (DONE=1)
 *   offset +16: float4 color (R, G, B, A) -> exp param0 (DONE=0)
 *   offset +32: float2 uv    (U, V)       -> exp param1 (DONE=0, EN=0x3)
 * Hardware input: v0 = vertex_id.
 * ============================================================================ */

static const ULONG Ps4GcnVsTex[] =
{
    /* +0x00 */ 0x160200B0UL,               /* v_mul_u32_u24_e32 v1, 48, v0 */
    /* +0x04 */ 0xE0381000UL, 0x80000401UL, /* buffer_load_dwordx4 v[4:7], v1, s[0:3], 0 offen */
    /* +0x0C */ 0xE0381010UL, 0x80000801UL, /* buffer_load_dwordx4 v[8:11], v1, s[0:3], 0 offen offset:16 */
    /* +0x14 */ 0xE0341020UL, 0x80000C01UL, /* buffer_load_dwordx2 v[12:13], v1, s[0:3], 0 offen offset:32 */
    /* +0x1C */ 0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    /* +0x20 */ 0xF80008CFUL, 0x07060504UL, /* exp pos0 v4, v5, v6, v7 done */
    /* +0x28 */ 0xF800020FUL, 0x0B0A0908UL, /* exp param0 v8, v9, v10, v11 */
    /* +0x30 */ 0xF8000213UL, 0x00000D0CUL, /* exp param1 v12, v13, off, off */
    /* +0x38 */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 4. Pixel Shader: Ps4GcnPsTex (23 DWORDs / 92 bytes)
 *
 * User SGPRs:
 *   s[0:7]  = 256-bit 2D texture image descriptor T# (SQ_IMG_RSRC)
 *   s[8:11] = 128-bit texture sampler descriptor  S# (SQ_IMG_SAMP)
 *   s12     = SPI prim_mask / LDS parameter offset (-> m0)
 * Interpolates attr1.xy (UV -> v[6:7]), samples LOD 0 via image_sample_lz
 * into v[8:11] (no WQM quad-derivative dependency, no register reuse while
 * MIMG is in flight), overlaps attr0.xyzw (RGBA -> v[2:5]), modulates
 * color * texel, and exports to MRT0 (SPI_SHADER_32_ABGR, DONE=1, VM=1).
 * ============================================================================ */

static const ULONG Ps4GcnPsTex[] =
{
    /* +0x00 */ 0xBEFC030CUL,               /* s_mov_b32 m0, s12 */
    /* +0x04 */ 0xC8180400UL,               /* v_interp_p1_f32 v6, v0, attr1.x */
    /* +0x08 */ 0xC81C0500UL,               /* v_interp_p1_f32 v7, v0, attr1.y */
    /* +0x0C */ 0xC8190401UL,               /* v_interp_p2_f32 v6, v1, attr1.x */
    /* +0x10 */ 0xC81D0501UL,               /* v_interp_p2_f32 v7, v1, attr1.y */
    /* +0x14 */ 0xF09C0F00UL, 0x00400806UL, /* image_sample_lz v[8:11], v[6:7], s[0:7], s[8:11] dmask:0xf */
    /* +0x1C */ 0xC8080000UL,               /* v_interp_p1_f32 v2, v0, attr0.x */
    /* +0x20 */ 0xC80C0100UL,               /* v_interp_p1_f32 v3, v0, attr0.y */
    /* +0x24 */ 0xC8100200UL,               /* v_interp_p1_f32 v4, v0, attr0.z */
    /* +0x28 */ 0xC8140300UL,               /* v_interp_p1_f32 v5, v0, attr0.w */
    /* +0x2C */ 0xC8090001UL,               /* v_interp_p2_f32 v2, v1, attr0.x */
    /* +0x30 */ 0xC80D0101UL,               /* v_interp_p2_f32 v3, v1, attr0.y */
    /* +0x34 */ 0xC8110201UL,               /* v_interp_p2_f32 v4, v1, attr0.z */
    /* +0x38 */ 0xC8150301UL,               /* v_interp_p2_f32 v5, v1, attr0.w */
    /* +0x3C */ 0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    /* +0x40 */ 0x10041102UL,               /* v_mul_f32_e32 v2, v2, v8 */
    /* +0x44 */ 0x10061303UL,               /* v_mul_f32_e32 v3, v3, v9 */
    /* +0x48 */ 0x10081504UL,               /* v_mul_f32_e32 v4, v4, v10 */
    /* +0x4C */ 0x100A1705UL,               /* v_mul_f32_e32 v5, v5, v11 */
    /* +0x50 */ 0xF800180FUL, 0x05040302UL, /* exp mrt0 v2, v3, v4, v5 done vm */
    /* +0x58 */ 0xBF810000UL                /* s_endpgm */
};

static const ULONG Ps4GcnPsVolumeBlit[] =
{
    0xBEFC030DUL,               /* s_mov_b32 m0, s13 */
    0xC8080400UL,               /* v_interp_p1_f32 v2, v0, attr1.x */
    0xC80C0500UL,               /* v_interp_p1_f32 v3, v0, attr1.y */
    0xC8090401UL,               /* v_interp_p2_f32 v2, v1, attr1.x */
    0xC80D0501UL,               /* v_interp_p2_f32 v3, v1, attr1.y */
    0x7E08020CUL,               /* v_mov_b32_e32 v4, s12 */
    0xF09C0F00UL, 0x00400802UL, /* image_sample_lz v[8:11], v[2:5], s[0:7], s[8:11] dmask:0xf */
    0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    0xF800180FUL, 0x0B0A0908UL, /* exp mrt0 v8, v9, v10, v11 done vm */
    0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 5. Compute Shader: Ps4GcnCsMad (15 DWORDs / 60 bytes)
 *
 * Workgroup size: 64 x 1 x 1 (1 wavefront).
 * User SGPRs (COMPUTE_USER_DATA_0..10):
 *   s[0:3] = raw V# descriptor for Src float[]
 *   s[4:7] = raw V# descriptor for Dst float[]
 *   s8     = ElementCount (ULONG)
 *   s9     = Scale (IEEE-754 float32 bits)
 *   s10    = Bias  (IEEE-754 float32 bits)
 * Hardware SGPR/VGPR:
 *   s11    = workgroup_id.x (TGID_X_EN=1, USER_SGPR=11)
 *   v0     = thread_id.x (0..63)
 * Computes: if (gid < ElementCount) Dst[gid] = Src[gid] * Scale + Bias
 * using separate v_mul_f32 + v_add_f32 (exact IEEE-754 match with x86-64 SSE2).
 * ============================================================================ */

static const ULONG Ps4GcnCsMad[] =
{
    /* +0x00 */ 0x8F0B860BUL,               /* s_lshl_b32 s11, s11, 6 */
    /* +0x04 */ 0x4A02000BUL,               /* v_add_i32_e32 v1, vcc, s11, v0 */
    /* +0x08 */ 0x7D880208UL,               /* v_cmp_gt_u32_e32 vcc, s8, v1 */
    /* +0x0C */ 0xBE8C246AUL,               /* s_and_saveexec_b64 s[12:13], vcc */
    /* +0x10 */ 0xBF880009UL,               /* s_cbranch_execz +9 (target +0x38: s_endpgm) */
    /* +0x14 */ 0x34020282UL,               /* v_lshlrev_b32_e32 v1, 2, v1 */
    /* +0x18 */ 0xE0301000UL, 0x80000201UL, /* buffer_load_dword v2, v1, s[0:3], 0 offen */
    /* +0x20 */ 0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    /* +0x24 */ 0x10040409UL,               /* v_mul_f32_e32 v2, s9, v2 */
    /* +0x28 */ 0x0604040AUL,               /* v_add_f32_e32 v2, s10, v2 */
    /* +0x2C */ 0xE0701000UL, 0x80010201UL, /* buffer_store_dword v2, v1, s[4:7], 0 offen */
    /* +0x34 */ 0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    /* +0x38 */ 0xBF810000UL                /* s_endpgm */
};

static const ULONG Ps4GcnCsStoreProbe[] =
{
    0x7E0002FFUL, PS4_GCN_CS_STORE_PROBE_VALUE, /* v_mov_b32_e32 v0, literal */
    0xE0700000UL, 0x80010000UL,                /* buffer_store_dword v0, off, s[4:7], 0 */
    0xBF8C0F70UL,                              /* s_waitcnt vmcnt(0) */
    0xBF810000UL                               /* s_endpgm */
};

static const ULONG Ps4GcnCsStatsProbe[] = {0xBF810000UL}; /* s_endpgm */

/* UAV0 (s[6:9]) holds whole 256-byte ZPASS records. UAV1 in the CS table
 * receives status (0/1 or -1 for invalid), execute-if-visible, and execute-if-occluded.
 * s10 != 0 folds the next page into the previous status in UAV1. */
static const ULONG Ps4GcnCsOcclusionProbe[] =
{
    0xBE900406UL, 0xBE920408UL,             /* s_mov_b64 s[16:17], s[6:7]; s_mov_b64 s[18:19], s[8:9] */
    0x90158812UL,                           /* s_lshr_b32 s21, s18, 8 */
    0xC08C0188UL, 0xBF8C007FUL,             /* s_load_dwordx4 s[24:27], s[0:1], 0x88; s_waitcnt lgkmcnt(0) */
    0x7E000280UL, 0x7E020280UL,             /* v_mov_b32_e32 v0/v1, 0 */
    0xBF06800AUL, 0xBF850005UL,             /* s_cmp_eq_u32 s10, 0; s_cbranch_scc1 fresh */
    0xE0304000UL, 0x80060100UL,             /* buffer_load_dword v1, off, s[24:27], 0 glc */
    0xBF8C0F70UL, 0x7D820281UL, 0xBF870024UL, /* Wait; branch to invalid if previous status > 1. */
    /* fresh */
    0xBF068015UL, 0xBF85001BUL,             /* s_cmp_eq_u32 s21, 0; s_cbranch_scc1 complete */
    /* record */
    0xBE940390UL,                           /* s_mov_b32 s20, 16 */
    0x7E040280UL,                           /* v_mov_b32_e32 v2, 0 */
    /* loop: v0 = byte offset, v1 = accumulated difference, v2 = any active RB */
    0xE0385000UL, 0x80040400UL,             /* buffer_load_dwordx4 v[4:7], v0, s[16:19], 0 offen glc */
    0xBF8C0F70UL,                           /* s_waitcnt vmcnt(0) */
    0x38060B04UL, 0x38060D03UL, 0x38060F03UL, /* OR all four dwords into v3 */
    0x7D840680UL, 0xBF870008UL,             /* v_cmp_eq_u32_e32 vcc, 0, v3; s_cbranch_vccnz next */
    0x36060F05UL, 0x7D080680UL,             /* v_and_b32_e32 v3, v5, v7; v_cmp_gt_i32_e32 vcc, 0, v3 */
    0xBF860015UL,                           /* s_cbranch_vccz invalid */
    0x3A060D04UL, 0x38020701UL,             /* v_xor_b32_e32 v3, v4, v6; v_or_b32_e32 v1, v1, v3 */
    0x3A060F05UL, 0x38020701UL,             /* v_xor_b32_e32 v3, v5, v7; v_or_b32_e32 v1, v1, v3 */
    0x7E040281UL,                           /* v_mov_b32_e32 v2, 1 */
    /* next */
    0x4A000090UL,                           /* v_add_i32_e32 v0, vcc, 16, v0 */
    0x80948114UL, 0xBF078014UL, 0xBF85FFECUL, /* s_sub_u32 s20, s20, 1; s_cmp_lg_u32 s20, 0; s_cbranch_scc1 loop */
    0x7D840480UL, 0xBF87000AUL,             /* v_cmp_eq_u32_e32 vcc, 0, v2; s_cbranch_vccnz invalid */
    0x80958115UL, 0xBF078015UL, 0xBF85FFE5UL, /* s_sub_u32 s21, s21, 1; s_cmp_lg_u32 s21, 0; s_cbranch_scc1 record */
    /* complete */
    0x7D8A0280UL,                           /* v_cmp_ne_u32_e32 vcc, 0, v1 */
    0xD2000001UL, 0x01A90280UL,             /* v_cndmask_b32_e64 v1, 0, 1, vcc */
    0x7E040301UL,                           /* v_mov_b32_e32 v2, v1 */
    0xD2000003UL, 0x01A90081UL,             /* v_cndmask_b32_e64 v3, 1, 0, vcc */
    0xBF820003UL,                           /* s_branch store */
    /* invalid */
    0x7E0202C1UL, 0x7E040280UL, 0x7E060280UL, /* v_mov_b32_e32 v1, -1; v_mov_b32_e32 v2/v3, 0 */
    /* store */
    0xE07C4000UL, 0x80060100UL,             /* buffer_store_dwordx3 v[1:3], off, s[24:27], 0 glc */
    0xBF8C0F70UL, 0xBF810000UL              /* s_waitcnt vmcnt(0); s_endpgm */
};

/* Fullscreen triangle from vertex ID in v0, and a solid PS without interpolants. */
static const ULONG Ps4GcnVsOcclusionProbe[] =
{
    0x7E060280UL, 0x7E0802F2UL,              /* v_mov_b32_e32 v3, 0; v_mov_b32_e32 v4, 1.0 */
    0x7E0A02FFUL, 0x40400000UL,              /* v_mov_b32_e32 v5, 3.0 */
    0x7D840081UL,                            /* v_cmp_eq_u32_e32 vcc, 1, v0 */
    0xD2000001UL, 0x01AA0AF3UL,              /* v_cndmask_b32_e64 v1, -1.0, v5, vcc */
    0x7D840082UL,                            /* v_cmp_eq_u32_e32 vcc, 2, v0 */
    0xD2000002UL, 0x01AA0AF3UL,              /* v_cndmask_b32_e64 v2, -1.0, v5, vcc */
    0xF80008CFUL, 0x04030201UL,              /* exp pos0 v1, v2, v3, v4 done */
    0xBF810000UL                             /* s_endpgm */
};

/* s[4:7] = raw SO descriptor, s10 = marker base, v0 = vertex ID.
 * After 16 user SGPRs, GFX7 supplies s16 = config, s17 = write index,
 * s18 = slot offset in DWORDs. Only lanes below config[22:16] may store. */
static const ULONG Ps4GcnVsSoProbe[] =
{
    0x9394FF10UL, 0x00070010UL, /* s_bfe_u32 s20, s16, 0x70010 */
    0xD2460001UL, 0x000100C1UL, /* v_mbcnt_lo_u32_b32 v1, -1, 0 */
    0x480202C1UL,               /* v_mbcnt_hi_u32_b32 v1, -1, v1 */
    0x7D880214UL,               /* v_cmp_gt_u32_e32 vcc, s20, v1 */
    0xBE96246AUL,               /* s_and_saveexec_b64 s[22:23], vcc */
    0xBF880006UL,               /* s_cbranch_execz skip_store */
    0x4A020211UL,               /* v_add_i32_e32 v1, vcc, s17, v1 */
    0x4A020212UL,               /* v_add_i32_e32 v1, vcc, s18, v1 */
    0x34020282UL,               /* v_lshlrev_b32_e32 v1, 2, v1 */
    0x4A04000AUL,               /* v_add_i32_e32 v2, vcc, s10, v0 */
    0xE0705000UL, 0x80010201UL, /* buffer_store_dword v2, v1, s[4:7], 0 offen glc */
    0xBEFE0416UL,               /* s_mov_b64 exec, s[22:23] */
    0xBF8C0F70UL,               /* s_waitcnt vmcnt(0) */
    0x7E060280UL,               /* v_mov_b32_e32 v3, 0 */
    0x7E0802F2UL,               /* v_mov_b32_e32 v4, 1.0 */
    0xF80008CFUL, 0x04030303UL, /* exp pos0 v3, v3, v3, v4 done */
    0xBF810000UL                /* s_endpgm */
};

static const ULONG Ps4GcnPsOcclusionProbe[] =
{
    0x7E0002F2UL,                            /* v_mov_b32_e32 v0, 1.0 */
    0xF800180FUL, 0x00000000UL,              /* exp mrt0 v0, v0, v0, v0 done vm */
    0xBF810000UL                             /* s_endpgm */
};

static const ULONG Ps4GcnPsMsaaIntegerClear[] =
{
    0x7E000200UL, 0x7E020201UL, /* v_mov_b32 v0, s0; v_mov_b32 v1, s1 */
    0xF8001C0FUL, 0x00000100UL, /* exp mrt0, compressed RG/BA */
    0xBF810000UL
};

static const ULONG Ps4GcnPsMsaaInteger32Clear[] =
{
    0x7E000200UL, 0x7E020201UL, /* v_mov_b32 v0, s0; v_mov_b32 v1, s1 */
    0x7E040202UL, 0x7E060203UL, /* v_mov_b32 v2, s2; v_mov_b32 v3, s3 */
    0xF800180FUL, 0x03020100UL, /* exp mrt0 v0, v1, v2, v3 done vm */
    0xBF810000UL
};

static const ULONG Ps4GcnPsMsaaIntegerDraw[] =
{
    0x7E0002FFUL, 0x00130071UL, 0x7E0202FFUL, 0x0035002BUL,
    0xF8001C0FUL, 0x00000100UL, 0xBF810000UL
};

/* 8x8, one lane per destination pixel. SRV0 is 2DMS, UAV0 is 2D; both must
 * be registered as color formats with float conversion, initially RGBA8_UNORM.
 * s[0:1] is the WDDM CS table, s16/s17 are group IDs, v0/v1 are thread IDs. */
#define PS4_GCN_RESOLVE_COORDS \
    0xC0CC0110UL, 0xC0D00180UL, 0xC04A01C0UL, /* SRV0, UAV0, UAV0 dimensions */ \
    0x8F108310UL, 0x8F118311UL, 0x4A000010UL, 0x4A020211UL, /* Global XY */ \
    0xBF8C007FUL, 0x7D880014UL, 0x87FE6A7EUL, 0x7D880215UL, 0x87FE6A7EUL
#define PS4_GCN_RESOLVE_INIT \
    0x7E040280UL, 0x7E080280UL, 0x7E0A0280UL, 0x7E0C0280UL, 0x7E0E0280UL
#define PS4_GCN_RESOLVE_AVERAGE \
    0xF0002F00UL, 0x00060800UL, 0xBF8C0F70UL, /* image_load RGBA, v0/v1/v2 = x/y/sample */ \
    0x06080908UL, 0x060A0B09UL, 0x060C0D0AUL, 0x060E0F0BUL, /* Accumulate RGBA. */ \
    0x4A040481UL, 0x80968116UL, 0xBF078016UL, 0xBF85FFF5UL, /* Advance sample; compare count, not borrow. */ \
    0x10080817UL, 0x100A0A17UL, 0x100C0C17UL, 0x100E0E17UL /* Normalize. */
#define PS4_GCN_RESOLVE_STORE \
    0xF0202F00UL, 0x00080400UL, 0xBF8C0F70UL, 0xBF810000UL /* image_store RGBA; end */
#define PS4_GCN_RESOLVE_CODE(Count, Reciprocal) \
    PS4_GCN_RESOLVE_COORDS, 0xBF88001AUL, \
    PS4_GCN_RESOLVE_INIT, (0xBE960300UL | (128UL + (Count))), 0xBE9703FFUL, (Reciprocal), \
    PS4_GCN_RESOLVE_AVERAGE, PS4_GCN_RESOLVE_STORE

static const ULONG Ps4GcnCsResolve4[] = {PS4_GCN_RESOLVE_CODE(4UL, 0x3E800000UL)};
static const ULONG Ps4GcnCsResolve8[] = {PS4_GCN_RESOLVE_CODE(8UL, 0x3E000000UL)};

/* Encode RGB only; the image load decodes sRGB and image_store targets UNORM. */
#define PS4_GCN_ENCODE_SRGB(V) \
    (0x7E104F00UL | (V)),                              /* log2(x) */ \
    0x101010FFUL, 0x3ED55555UL, 0x7E104B08UL,          /* exp2(log2(x) / 2.4) */ \
    0x101010FFUL, 0x3F870A3DUL, 0x061010FFUL, 0xBD6147AEUL, /* 1.055 * pow(x, 1/2.4) - .055 */ \
    (0x101200FFUL | ((V) << 9)), 0x414EB852UL,         /* 12.92 * x */ \
    (0x7C0C00FFUL | ((V) << 9)), 0x3B4D2E1CUL,         /* x <= .0031308 */ \
    (0x00001308UL | ((V) << 17))                       /* select linear segment */

static const ULONG Ps4GcnCsSrgbResolve[] =
{
    PS4_GCN_RESOLVE_COORDS, 0xBF880040UL,
    PS4_GCN_RESOLVE_INIT, 0xBE960302UL, 0xBE970303UL, /* s22/s23 = sample count/reciprocal from USER_DATA */
    PS4_GCN_RESOLVE_AVERAGE,
    PS4_GCN_ENCODE_SRGB(4UL), PS4_GCN_ENCODE_SRGB(5UL), PS4_GCN_ENCODE_SRGB(6UL),
    PS4_GCN_RESOLVE_STORE
};
#undef PS4_GCN_ENCODE_SRGB
#undef PS4_GCN_RESOLVE_INIT
#undef PS4_GCN_RESOLVE_AVERAGE
#undef PS4_GCN_RESOLVE_STORE

static const ULONG Ps4GcnCsMsaaSample[] =
{
    PS4_GCN_RESOLVE_COORDS,
    0xBF880007UL, 0x7E040202UL, /* Skip empty EXEC; sample index from USER_DATA_2. */
    0xF0002F00UL, 0x00060400UL, 0xBF8C0F70UL,
    0xF0202F00UL, 0x00080400UL, 0xBF8C0F70UL, 0xBF810000UL
};
static const ULONG Ps4GcnCsFmaskSample[] =
{
    PS4_GCN_RESOLVE_COORDS,
    0xBF88000FUL, 0xC0C40118UL, 0xBF8C007FUL, /* SRV1 FMASK in s[8:15]. */
    0xF0002100UL, 0x00020300UL, 0xBF8C0F70UL,
    0x7E040202UL, 0x34040482UL, 0xD2900002UL, 0x000E0503UL, /* Extract the fragment from its nibble. */
    0xF0002F00UL, 0x00060400UL, 0xBF8C0F70UL,
    0xF0202F00UL, 0x00080400UL, 0xBF8C0F70UL, 0xBF810000UL
};
static const ULONG Ps4GcnCsMsaaArraySample[] =
{
    PS4_GCN_RESOLVE_COORDS,
    0xBF880008UL, 0x7E040203UL, 0x7E060202UL, /* v2 = relative layer (s3), v3 = sample (s2). */
    0xF0007F00UL, 0x00060400UL, 0xBF8C0F70UL, /* image_load RGBA unorm glc da, v[0:3]. */
    0xF0202F00UL, 0x00080400UL, 0xBF8C0F70UL, 0xBF810000UL
};
static const ULONG Ps4GcnCsFmaskArraySample[] =
{
    PS4_GCN_RESOLVE_COORDS,
    0xBF880010UL, 0xC0C40118UL, 0xBF8C007FUL, 0x7E040203UL,
    0xF0007100UL, 0x00020300UL, 0xBF8C0F70UL, /* FMASK load DA: v3 from x/y/layer. */
    0x7E080202UL, 0x34080882UL, 0xD2900003UL, 0x02120903UL, /* Read the logical sample's nibble into v3. */
    0xF0007F00UL, 0x00060400UL, 0xBF8C0F70UL, /* Color load DA: x/y/layer/physical sample. */
    0xF0202F00UL, 0x00080400UL, 0xBF8C0F70UL, 0xBF810000UL
};
#undef PS4_GCN_RESOLVE_CODE
#undef PS4_GCN_RESOLVE_COORDS

/* ============================================================================
 * 6. Vertex Shader: Ps4GcnVsColorMvp (28 DWORDs / 112 bytes)
 *
 * Fetches PS4GPU_VERTEX (48-byte stride) from raw buffer V# in s[0:3] and
 * column-major 4x4 float MVP matrix from raw buffer C# in s[4:7]:
 *   col0 = s[8:11], col1 = s[12:15], col2 = s[16:19], col3 = s[20:23]
 *   pos' = col0*pos.x + col1*pos.y + col2*pos.z + col3*pos.w -> exp pos0 (DONE=1)
 *   color (R, G, B, A)                                       -> exp param0 (DONE=0)
 * Hardware input: v0 = vertex_id.
 * ============================================================================ */

static const ULONG Ps4GcnVsColorMvp[] =
{
    /* +0x00 */ 0xC3040500UL,               /* s_buffer_load_dwordx16 s[8:23], s[4:7], 0x0 */
    /* +0x04 */ 0x160200B0UL,               /* v_mul_u32_u24_e32 v1, 48, v0 */
    /* +0x08 */ 0xE0381000UL, 0x80000401UL, /* buffer_load_dwordx4 v[4:7], v1, s[0:3], 0 offen */
    /* +0x10 */ 0xE0381010UL, 0x80000801UL, /* buffer_load_dwordx4 v[8:11], v1, s[0:3], 0 offen offset:16 */
    /* +0x18 */ 0xBF8C0070UL,               /* s_waitcnt vmcnt(0) lgkmcnt(0) */
    /* +0x1C */ 0x10180808UL,               /* v_mul_f32_e32 v12, s8, v4 */
    /* +0x20 */ 0x101A0809UL,               /* v_mul_f32_e32 v13, s9, v4 */
    /* +0x24 */ 0x101C080AUL,               /* v_mul_f32_e32 v14, s10, v4 */
    /* +0x28 */ 0x101E080BUL,               /* v_mul_f32_e32 v15, s11, v4 */
    /* +0x2C */ 0x3E180A0CUL,               /* v_mac_f32_e32 v12, s12, v5 */
    /* +0x30 */ 0x3E1A0A0DUL,               /* v_mac_f32_e32 v13, s13, v5 */
    /* +0x34 */ 0x3E1C0A0EUL,               /* v_mac_f32_e32 v14, s14, v5 */
    /* +0x38 */ 0x3E1E0A0FUL,               /* v_mac_f32_e32 v15, s15, v5 */
    /* +0x3C */ 0x3E180C10UL,               /* v_mac_f32_e32 v12, s16, v6 */
    /* +0x40 */ 0x3E1A0C11UL,               /* v_mac_f32_e32 v13, s17, v6 */
    /* +0x44 */ 0x3E1C0C12UL,               /* v_mac_f32_e32 v14, s18, v6 */
    /* +0x48 */ 0x3E1E0C13UL,               /* v_mac_f32_e32 v15, s19, v6 */
    /* +0x4C */ 0x3E180E14UL,               /* v_mac_f32_e32 v12, s20, v7 */
    /* +0x50 */ 0x3E1A0E15UL,               /* v_mac_f32_e32 v13, s21, v7 */
    /* +0x54 */ 0x3E1C0E16UL,               /* v_mac_f32_e32 v14, s22, v7 */
    /* +0x58 */ 0x3E1E0E17UL,               /* v_mac_f32_e32 v15, s23, v7 */
    /* +0x5C */ 0xF80008CFUL, 0x0F0E0D0CUL, /* exp pos0 v12, v13, v14, v15 done */
    /* +0x64 */ 0xF800020FUL, 0x0B0A0908UL, /* exp param0 v8, v9, v10, v11 */
    /* +0x6C */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 7. Vertex Shader: Ps4GcnVsTexMvp (32 DWORDs / 128 bytes)
 *
 * Same as Ps4GcnVsColorMvp plus UV fetch at offset +32:
 *   pos' = col0*pos.x + col1*pos.y + col2*pos.z + col3*pos.w -> exp pos0 (DONE=1)
 *   color (R, G, B, A)                                       -> exp param0 (DONE=0)
 *   uv    (U, V)                                             -> exp param1 (DONE=0, EN=0x3)
 * Hardware input: v0 = vertex_id.
 * ============================================================================ */

static const ULONG Ps4GcnVsTexMvp[] =
{
    /* +0x00 */ 0xC3040500UL,               /* s_buffer_load_dwordx16 s[8:23], s[4:7], 0x0 */
    /* +0x04 */ 0x160200B0UL,               /* v_mul_u32_u24_e32 v1, 48, v0 */
    /* +0x08 */ 0xE0381000UL, 0x80000401UL, /* buffer_load_dwordx4 v[4:7], v1, s[0:3], 0 offen */
    /* +0x10 */ 0xE0381010UL, 0x80000801UL, /* buffer_load_dwordx4 v[8:11], v1, s[0:3], 0 offen offset:16 */
    /* +0x18 */ 0xE0341020UL, 0x80000C01UL, /* buffer_load_dwordx2 v[12:13], v1, s[0:3], 0 offen offset:32 */
    /* +0x20 */ 0xBF8C0070UL,               /* s_waitcnt vmcnt(0) lgkmcnt(0) */
    /* +0x24 */ 0x10200808UL,               /* v_mul_f32_e32 v16, s8, v4 */
    /* +0x28 */ 0x10220809UL,               /* v_mul_f32_e32 v17, s9, v4 */
    /* +0x2C */ 0x1024080AUL,               /* v_mul_f32_e32 v18, s10, v4 */
    /* +0x30 */ 0x1026080BUL,               /* v_mul_f32_e32 v19, s11, v4 */
    /* +0x34 */ 0x3E200A0CUL,               /* v_mac_f32_e32 v16, s12, v5 */
    /* +0x38 */ 0x3E220A0DUL,               /* v_mac_f32_e32 v17, s13, v5 */
    /* +0x3C */ 0x3E240A0EUL,               /* v_mac_f32_e32 v18, s14, v5 */
    /* +0x40 */ 0x3E260A0FUL,               /* v_mac_f32_e32 v19, s15, v5 */
    /* +0x44 */ 0x3E200C10UL,               /* v_mac_f32_e32 v16, s16, v6 */
    /* +0x48 */ 0x3E220C11UL,               /* v_mac_f32_e32 v17, s17, v6 */
    /* +0x4C */ 0x3E240C12UL,               /* v_mac_f32_e32 v18, s18, v6 */
    /* +0x50 */ 0x3E260C13UL,               /* v_mac_f32_e32 v19, s19, v6 */
    /* +0x54 */ 0x3E200E14UL,               /* v_mac_f32_e32 v16, s20, v7 */
    /* +0x58 */ 0x3E220E15UL,               /* v_mac_f32_e32 v17, s21, v7 */
    /* +0x5C */ 0x3E240E16UL,               /* v_mac_f32_e32 v18, s22, v7 */
    /* +0x60 */ 0x3E260E17UL,               /* v_mac_f32_e32 v19, s23, v7 */
    /* +0x64 */ 0xF80008CFUL, 0x13121110UL, /* exp pos0 v16, v17, v18, v19 done */
    /* +0x6C */ 0xF800020FUL, 0x0B0A0908UL, /* exp param0 v8, v9, v10, v11 */
    /* +0x74 */ 0xF8000213UL, 0x00000D0CUL, /* exp param1 v12, v13, off, off */
    /* +0x7C */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 8. Compute Shader: Ps4GcnCsClearRaw (10 DWORDs / 40 bytes)
 *    64x1x1 raw/structured buffer clear: s[0:3]=V#, s4=DwordCount, s5=Val0, s6=TGID_X
 * ============================================================================ */

static const ULONG Ps4GcnCsClearRaw[] =
{
    /* +0x00 */ 0x8F078606UL,               /* s_lshl_b32 s7, s6, 6 */
    /* +0x04 */ 0x4A020007UL,               /* v_add_i32_e32 v1, vcc, s7, v0 */
    /* +0x08 */ 0x7D880204UL,               /* v_cmp_gt_u32_e32 vcc, s4, v1 */
    /* +0x0C */ 0xBE88246AUL,               /* s_and_saveexec_b64 s[8:9], vcc */
    /* +0x10 */ 0xBF880004UL,               /* s_cbranch_execz +4 (-> s_endpgm) */
    /* +0x14 */ 0x34020282UL,               /* v_lshlrev_b32_e32 v1, 2, v1 */
    /* +0x18 */ 0x7E040205UL,               /* v_mov_b32_e32 v2, s5 */
    /* +0x1C */ 0xE0705000UL, 0x80000201UL, /* buffer_store_dword v2, v1, s[0:3], 0 offen glc */
    /* +0x24 */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 9. Compute Shader: Ps4GcnCsClearTypedBuf (12 DWORDs / 48 bytes)
 *    64x1x1 typed RWBuffer<T> clear: s[0:3]=typed V#, s4=ElemCount, s[5:8]=Val[0..3], s9=TGID_X
 * ============================================================================ */

static const ULONG Ps4GcnCsClearTypedBuf[] =
{
    /* +0x00 */ 0x8F0A8609UL,               /* s_lshl_b32 s10, s9, 6 */
    /* +0x04 */ 0x4A08000AUL,               /* v_add_i32_e32 v4, vcc, s10, v0 */
    /* +0x08 */ 0x7D880804UL,               /* v_cmp_gt_u32_e32 vcc, s4, v4 */
    /* +0x0C */ 0xBE8C246AUL,               /* s_and_saveexec_b64 s[12:13], vcc */
    /* +0x10 */ 0xBF880006UL,               /* s_cbranch_execz +6 (-> s_endpgm) */
    /* +0x14 */ 0x7E000205UL,               /* v_mov_b32_e32 v0, s5 */
    /* +0x18 */ 0x7E020206UL,               /* v_mov_b32_e32 v1, s6 */
    /* +0x1C */ 0x7E040207UL,               /* v_mov_b32_e32 v2, s7 */
    /* +0x20 */ 0x7E060208UL,               /* v_mov_b32_e32 v3, s8 */
    /* +0x24 */ 0xE01C6000UL, 0x80000004UL, /* buffer_store_format_xyzw v[0:3], v4, s[0:3], 0 idxen glc */
    /* +0x2C */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 10. Compute Shader: Ps4GcnCsClearImg (12 DWORDs / 48 bytes)
 *     8x8x1 non-array 1D/2D/3D texture UAV clear: s[0:7]=T#, s[8:11]=Val[0..3], s12..14=TGID_XYZ
 * ============================================================================ */

static const ULONG Ps4GcnCsClearImg[] =
{
    /* +0x00 */ 0x8F10830CUL,               /* s_lshl_b32 s16, s12, 3 */
    /* +0x04 */ 0x8F11830DUL,               /* s_lshl_b32 s17, s13, 3 */
    /* +0x08 */ 0x4A080010UL,               /* v_add_i32_e32 v4, vcc, s16, v0 */
    /* +0x0C */ 0x4A0A0211UL,               /* v_add_i32_e32 v5, vcc, s17, v1 */
    /* +0x10 */ 0x7E0C020EUL,               /* v_mov_b32_e32 v6, s14 */
    /* +0x14 */ 0x7E000208UL,               /* v_mov_b32_e32 v0, s8 */
    /* +0x18 */ 0x7E020209UL,               /* v_mov_b32_e32 v1, s9 */
    /* +0x1C */ 0x7E04020AUL,               /* v_mov_b32_e32 v2, s10 */
    /* +0x20 */ 0x7E06020BUL,               /* v_mov_b32_e32 v3, s11 */
    /* +0x24 */ 0xF0203F00UL, 0x00000004UL, /* image_store v[0:3], v[4:6], s[0:7] dmask:0xf unorm glc */
    /* +0x2C */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 11. Compute Shader: Ps4GcnCsClearImgDa (12 DWORDs / 48 bytes)
 *     8x8x1 2D_ARRAY/CUBE texture UAV clear (da=1): s[0:7]=T#, s[8:11]=Val[0..3], s12..14=TGID_XYZ
 * ============================================================================ */

static const ULONG Ps4GcnCsClearImgDa[] =
{
    /* +0x00 */ 0x8F10830CUL,               /* s_lshl_b32 s16, s12, 3 */
    /* +0x04 */ 0x8F11830DUL,               /* s_lshl_b32 s17, s13, 3 */
    /* +0x08 */ 0x4A080010UL,               /* v_add_i32_e32 v4, vcc, s16, v0 */
    /* +0x0C */ 0x4A0A0211UL,               /* v_add_i32_e32 v5, vcc, s17, v1 */
    /* +0x10 */ 0x7E0C020EUL,               /* v_mov_b32_e32 v6, s14 */
    /* +0x14 */ 0x7E000208UL,               /* v_mov_b32_e32 v0, s8 */
    /* +0x18 */ 0x7E020209UL,               /* v_mov_b32_e32 v1, s9 */
    /* +0x1C */ 0x7E04020AUL,               /* v_mov_b32_e32 v2, s10 */
    /* +0x20 */ 0x7E06020BUL,               /* v_mov_b32_e32 v3, s11 */
    /* +0x24 */ 0xF0207F00UL, 0x00000004UL, /* image_store v[0:3], v[4:6], s[0:7] dmask:0xf unorm glc da */
    /* +0x2C */ 0xBF810000UL                /* s_endpgm */
};

/* ============================================================================
 * 12. Compute Shader: Ps4GcnCsClearImg1dDa (10 DWORDs / 40 bytes)
 *     64x1x1 1D_ARRAY texture UAV clear (da=1): s[0:7]=T#, s[8:11]=Val[0..3], s12=TGID_X, s13=Slice
 * ============================================================================ */

static const ULONG Ps4GcnCsClearImg1dDa[] =
{
    /* +0x00 */ 0x8F10860CUL,               /* s_lshl_b32 s16, s12, 6 */
    /* +0x04 */ 0x4A080010UL,               /* v_add_i32_e32 v4, vcc, s16, v0 */
    /* +0x08 */ 0x7E0A020DUL,               /* v_mov_b32_e32 v5, s13 */
    /* +0x0C */ 0x7E000208UL,               /* v_mov_b32_e32 v0, s8 */
    /* +0x10 */ 0x7E020209UL,               /* v_mov_b32_e32 v1, s9 */
    /* +0x14 */ 0x7E04020AUL,               /* v_mov_b32_e32 v2, s10 */
    /* +0x18 */ 0x7E06020BUL,               /* v_mov_b32_e32 v3, s11 */
    /* +0x1C */ 0xF0207F00UL, 0x00000004UL, /* image_store v[0:3], v[4:5], s[0:7] dmask:0xf unorm glc da */
    /* +0x24 */ 0xBF810000UL                /* s_endpgm */
};
