/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DXBC SM4/SM5 (SHDR/SHEX) to AMD GCN 1.1 (Sea Islands / CIK /
 *              gfx704 / Bonaire / Liverpool / Gladius) shader compiler.
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "dxbc_gcn.h"
#include <ps4/ps4gfx7_msaa_slices.h>
#include <ps4/ps4gfx7_samples.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ps4/ps4_3d_srv_table.h>

/* ============================================================================
 * Frozen PS4 CIK Hardware / SPI ABI Constants (must match ps4_wddm_3d.h)
 * ============================================================================ */

#define PS4_PGM_RSRC1_BASE              0x002C0000u /* FLOAT_MODE=0xC0, DX10_CLAMP=1 */
#define PS4_PGM_RSRC1_LS_VERTEX         (1u << 24) /* VGPR_COMP_CNT: v1 = RelAutoIndex */
#define PS4_PGM_RSRC1_LS_INSTANCE       (3u << 24) /* VGPR_COMP_CNT: also v3 = InstanceID */
#define PS4_PGM_RSRC1_DS_PATCH          (2u << 24) /* VGPR_COMP_CNT: v0..v2 */
#define PS4_PGM_RSRC1_DS_PRIMITIVE_ID   (3u << 24) /* VGPR_COMP_CNT: also v3 */
#define PS4_PGM_RSRC2_USER_SGPR_16      0x00000020u /* USER_SGPR [5:1] = 16 */
#define PS4_PGM_RSRC2_OC_LDS_EN         (1u << 7)   /* HS and VS: off-chip offset SGPR */
#define PS4_3D_MAX_VBS                  4u
#define PS4_3D_MAX_WDDM_VBS             32u
#define PS4_3D_VS_TBL_VB_OFFSET         0x040u
#define PS4_3D_VS_TBL_VB_EXT_OFFSET     0x1700u
#define PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET 0x18C0u
#define PS4_PGM_RSRC2_VS_SO_SLOT0       ((1u << 8) | (1u << 12)) /* SO_BASE0_EN | SO_EN */
#define PS4_PGM_RSRC2_VS_SO_SLOTS       ((0xfu << 8) | (1u << 12))

#define PS4_PS_IN_PERSP_SAMPLE          (1u << 0)
#define PS4_PS_IN_PERSP_CENTER          (1u << 1)
#define PS4_PS_IN_PERSP_CENTROID        (1u << 2)
#define PS4_PS_IN_LINEAR_SAMPLE         (1u << 4)
#define PS4_PS_IN_LINEAR_CENTER         (1u << 5)
#define PS4_PS_IN_LINEAR_CENTROID       (1u << 6)
#define PS4_PS_IN_POS_X                 (1u << 8)
#define PS4_PS_IN_POS_Y                 (1u << 9)
#define PS4_PS_IN_POS_Z                 (1u << 10)
#define PS4_PS_IN_POS_W                 (1u << 11)
#define PS4_PS_IN_FRONT_FACE            (1u << 12)
#define PS4_PS_IN_ANCILLARY             (1u << 13)
#define PS4_PS_IN_SAMPLE_COVERAGE       (1u << 14)
#define PS4_PS_CNTL_FLAT_SHADE          (1u << 10)

/* SMRD DWORD offsets inside VS/PS/CS Resource Descriptor Tables (s[0:1]) */
#define PS4_VS_TBL_VB_BYTES(slot)       ((slot) < PS4_3D_MAX_VBS \
    ? PS4_3D_VS_TBL_VB_OFFSET + (slot) * 16u \
    : PS4_3D_VS_TBL_VB_EXT_OFFSET + ((slot) - PS4_3D_MAX_VBS) * 16u)
#define PS4_VS_TBL_VB_STRIDE_BYTES(slot) \
    (PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET + ((slot) - PS4_3D_MAX_VBS) * 4u)
#define PS4_PS_TBL_SRV_DW(slot)         (0x10u + ((slot) * 8u))   /* +0x040: SRV0..SRV7 */
#define PS4_PS_TBL_SAMP_DW(slot)        (0x50u + ((slot) * 4u))   /* +0x140: SAMP0..SAMP3 */
#define PS4_PS_TBL_DIM_DW(slot)         (0x60u + ((slot) * 4u))   /* +0x180: SRV_DIM0..7 */
#define PS4_CS_TBL_UAV_DW(slot)         (0x80u + ((slot) * 8u))   /* +0x200: UAV0..UAV7 */
#define PS4_PS_TBL_UAV_BYTES(slot)      (0x600u + (slot) * 32u)
#define PS4_PS_TBL_UAV_DIM_BYTES(slot)  (0x500u + (slot) * 16u)
#define PS4_PS_TBL_COUNTER_BYTES(slot)  (0x580u + (slot) * 16u)
#define PS4_CS_TBL_UAV_DIM_DW(slot)     (0xC0u + ((slot) * 4u))   /* +0x300: UAV_DIM0..7 */
#define PS4_CS_TBL_COUNTER_DW(slot)     (0xE0u + ((slot) * 4u))   /* +0x380: COUNTER0..7 */
#define PS4_VS_TO_PS_TBL_BYTES         0x300u
#define PS4_PS_TBL_VOLUME_BYTES        0x800u
#define PS4_CS_TBL_VOLUME_BYTES        0xB00u
#define PS4_VOLUME_SRV_BYTES           (12u * 32u)
#define PS4_VOLUME_MAX_MIPS            (PS4_VOLUME_SRV_BYTES / 32u)
#define PS4_VS_SRV_DIM_OFFSET          (PS4_GCN_BASE_SRVS * 32u)
#define PS4_VS_SRV_VOLUME_OFFSET       (PS4_VS_SRV_DIM_OFFSET + PS4_GCN_BASE_SRVS * 16u)
#define PS4_VS_SRV_BLOCK_SIZE          (PS4_VS_SRV_VOLUME_OFFSET + PS4_GCN_BASE_SRVS * PS4_VOLUME_SRV_BYTES)
#define PS4_VS_TBL_CB_EXT_BYTES         0x0B0u
#define PS4_VS_TBL_SAMP_BYTES           0x150u
#define PS4_PS_TBL_CB_EXT_BYTES         0x200u
#define PS4_PS_TBL_SAMP_EXT_BYTES       0x2A0u
#define PS4_PS_TBL_SRV_EXT_BYTES        0x360u
#define PS4_PS_TBL_DIM_EXT_BYTES        0x460u
#define PS4_CS_TBL_CB_EXT_BYTES         0x400u
#define PS4_CS_TBL_SAMP_EXT_BYTES       0x4A0u
#define PS4_CS_TBL_SRV_EXT_BYTES        0x560u
#define PS4_CS_TBL_DIM_EXT_BYTES        0x660u

/* Aligned SGPR layout (all V#/T#/S# slots are 4-SGPR aligned for GCN 1.1) */
#define SGPR_TBL_PTR                    0u  /* s[0:1]   descriptor table pointer */
#define SGPR_GS_TBL_PTR                 8u  /* s[8:9]   GS descriptor table pointer, when it has one */
#define SGPR_INLINE_CB0                 2u  /* s[2:5]   inline CB0 V# (unaligned) */
#define SGPR_INLINE_VB0                 6u  /* s[6:9]   VS inline VB0 V# (unaligned) */
#define SGPR_INLINE_SRV0                6u  /* s[6:13]  PS inline SRV0 T# (unaligned) */
#define SGPR_INLINE_UAV0                6u  /* s[6:9]   CS inline UAV0 V# (unaligned) */
#define SGPR_VS_BASE_VERTEX             10u /* s10 */
#define SGPR_VS_START_INSTANCE          11u /* s11 */
#define SGPR_VS_VB_STRIDE0              12u /* s[12:15] VbStride[0..3] */
#define SGPR_PS_RTV_WIDTH               14u /* s14 */
#define SGPR_PS_RTV_HEIGHT              15u /* s15 */
#define SGPR_PS_PRIM_MASK               16u /* s16 (SPI prim_mask -> m0) */
#define SGPR_VS_SO_CONFIG               16u
#define SGPR_VS_SO_INDEX                17u
#define SGPR_VS_SO_OFFSET                18u
#define SGPR_VS_SO_OFFSET_SLOT3          21u
#define SGPR_TESS_OFFCHIP_V             6u  /* s[6:9]   HS and DS off-chip ring V# (unaligned) */
#define SGPR_HS_FACTOR_V                10u /* s[10:13] HS tess factor ring V# (unaligned) */
#define SGPR_HS_PATCHES                 14u /* s14      patches per thread group */
#define SGPR_DS_PATCHES                 10u /* s10      patches per thread group */
#define SGPR_HS_OFFCHIP_OFFSET          16u /* s16      system: off-chip block of the group */
/* A hardware VS has one stream-output SGPR in front of the off-chip offset even when it
 * writes no stream output (declare_streamout_params in Mesa si_shader.c). */
#define SGPR_DS_OFFCHIP_OFFSET          17u /* s17      system: off-chip block of the group */
#define SGPR_DS_ES_OFFCHIP_OFFSET       16u /* s16      system: the same as hardware ES */
#define SGPR_DS_SO_OFFCHIP_OFFSET       22u /* s22      system: the same behind four stream-output offsets */
#define SGPR_ES_RING_OFFSET             16u /* s16      system: ESGS offset of a vertex shader */
/* An ES that reads the off-chip ring has two SGPRs in front of the ESGS offset, and the
 * second one holds nothing (si_init_shader_args in Mesa si_shader.c). */
#define SGPR_DS_ES_RING_OFFSET          18u /* s18      system: ESGS offset of a domain shader */
#define SGPR_HS_FACTOR_OFFSET           17u /* s17      system: tess factors of the group */
#define SGPR_COPY_VS_TBL_PTR            4u  /* s[4:5]   copy VS stream-output table pointer */
#define SGPR_CS_TG_SIZE0                10u /* s[10:12] ThreadGroupSize.xyz */
#define SGPR_CS_GROUPS0                 13u /* s[13:15] DispatchGroups.xyz */
#define SGPR_CS_TGID_X                  16u /* s[16:18] system TGID.xyz */

#define SGPR_CB0_ALIGNED                20u /* s[20:23] 4-aligned copy of CB0 */
#define SGPR_HS_FACTOR_ALIGNED          28u /* s[28:31] HS 4-aligned copy of the factor ring */
#define SGPR_VB0_ALIGNED                24u /* s[24:27] VS 4-aligned copy of VB0 */
#define SGPR_SRV0_ALIGNED               24u /* s[24:31] PS 4-aligned copy of SRV0 */
#define SGPR_UAV0_ALIGNED               24u /* s[24:27] CS 4-aligned copy of buffer UAV0 */
#define SGPR_OFFCHIP_ALIGNED            24u /* s[24:27] HS and DS 4-aligned copy of the off-chip ring */
#define SGPR_TMP_DESC4                  28u /* s[28:31] VS temp V# (VB1..3 / CB1..3) */
#define SGPR_TMP_DESC8                  32u /* s[32:39] PS/CS temp T#/V# / CB1..3 */
#define SGPR_SAMP0_ALIGNED              40u /* s[40:43] PS preloaded SAMP0 S# */
#define SGPR_VS_SO_SAVED                40u /* s[40:41] VS stream-output offsets 2 and 3, which the CB0 copy overwrites */
#define SGPR_DS_OFFCHIP_SAVED           42u /* s42      VS copy of SGPR_DS_SO_OFFCHIP_OFFSET for the same reason */
#define SGPR_TMP_SAMP4                  44u /* s[44:47] PS temp S# / SRV_DIM4 */
#define SGPR_SCRATCH0                   48u /* s[48:51] scalar scratch */
#define SGPR_CF_BASE                    52u /* s52..s101 CF EXEC mask stack */
#define SGPR_PERSISTENT_CB4             96u /* s[96:99], when CF leaves this range unused */
#define SGPR_SCRATCH_DESC               96u /* s[96:99] V# of the scratch ring, in shaders that spill */
#define SGPR_SCRATCH_WAVE_OFFSET        100u /* s100 its part for this wave */
#define SGPR_MAX_USER                   102u

/* ============================================================================
 * AMD GCN 1.1 (Sea Islands / CIK / Bonaire) ISA Constants & Encoders
 * ============================================================================ */

#define GCN_SRC_VCC_LO                  0x6Au
#define GCN_SRC_M0                      0x7Cu
#define GCN_SRC_EXEC_LO                 0x7Eu
#define GCN_SRC_ZERO                    0x80u /* int 0 / float 0.0 */
#define GCN_SRC_ONE_INT                 0x81u /* int 1 */
#define GCN_SRC_NEG1_INT                0xC1u /* int -1 (0xFFFFFFFF) */
#define GCN_SRC_HALF                    0xF0u /* 0.5f */
#define GCN_SRC_NEG_HALF                0xF1u /* -0.5f */
#define GCN_SRC_ONE_F32                 0xF2u /* 1.0f */
#define GCN_SRC_NEG_ONE_F32             0xF3u /* -1.0f */
#define GCN_SRC_TWO_F32                 0xF4u /* 2.0f */
#define GCN_SRC_NEG_TWO_F32             0xF5u /* -2.0f */
#define GCN_SRC_FOUR_F32                0xF6u /* 4.0f */
#define GCN_SRC_NEG_FOUR_F32            0xF7u /* -4.0f */
#define GCN_SRC_LITERAL                 0xFFu
#define GCN_VSRC(v)                     (256u + ((uint32_t)(v) & 0xFFu))

/* SOP1 opcodes */
#define SOP1_MOV_B32                    0x03u
#define SOP1_MOV_B64                    0x04u
#define SOP1_NOT_B64                    0x08u
#define SOP1_WQM_B64                    0x0Au
#define SOP1_BITSET1_B32                0x1Du
#define SOP1_GETPC_B64                  0x1Fu
#define SOP1_SETPC_B64                  0x20u
#define SOP1_AND_SAVEEXEC_B64           0x24u
#define SOP1_OR_SAVEEXEC_B64            0x25u

/* SOP2 opcodes */
#define SOP2_ADD_U32                    0x00u
#define SOP2_SUB_U32                    0x01u
#define SOP2_ADDC_U32                   0x04u
#define SOP2_MIN_U32                    0x07u
#define SOP2_MAX_U32                    0x09u
#define SOP2_CSELECT_B32                0x0Au
#define SOP2_CSELECT_B64                0x0Bu
#define SOP2_AND_B32                    0x0Eu
#define SOP2_AND_B64                    0x0Fu
#define SOP2_OR_B32                     0x10u
#define SOP2_OR_B64                     0x11u
#define SOP2_XOR_B32                    0x12u
#define SOP2_XOR_B64                    0x13u
#define SOP2_ANDN2_B64                  0x15u
#define SOP2_LSHL_B32                   0x1Eu
#define SOP2_LSHR_B32                   0x20u
#define SOP2_BFE_U32                    0x27u
#define SOP2_MUL_I32                    0x26u

/* SOPP opcodes */
#define SOPP_NOP                        0x00u
#define SOPP_ENDPGM                     0x01u
#define SOPP_BRANCH                     0x02u
#define SOPP_CBRANCH_SCC0               0x04u
#define SOPP_CBRANCH_SCC1               0x05u
#define SOPP_CBRANCH_VCCZ               0x06u
#define SOPP_CBRANCH_VCCNZ              0x07u
#define SOPP_CBRANCH_EXECZ              0x08u
#define SOPP_CBRANCH_EXECNZ             0x09u
#define SOPP_BARRIER                    0x0Au
#define SOPP_WAITCNT                    0x0Cu
#define SOPP_SENDMSG                    0x10u
#define GS_MSG_CUT                      0x12u
#define GS_MSG_EMIT                     0x22u
#define GS_MSG_EMIT_CUT                 0x32u
#define GS_MSG_DONE                     0x03u

#define WAITCNT_VM_LGKM                 0x0070u /* vmcnt(0) & lgkmcnt(0) */
#define WAITCNT_VM0                     0x0F70u /* vmcnt(0) */
#define WAITCNT_LGKM0                   0x007Fu /* lgkmcnt(0) */

/* SMRD opcodes */
#define SMRD_LOAD_DWORD                 0x00u
#define SMRD_LOAD_DWORDX2               0x01u
#define SMRD_LOAD_DWORDX4               0x02u
#define SMRD_LOAD_DWORDX8               0x03u
#define SMRD_BUFFER_LOAD_DWORD          0x08u
#define SMRD_BUFFER_LOAD_DWORDX2        0x09u
#define SMRD_BUFFER_LOAD_DWORDX4        0x0Au

/* VOP1 opcodes */
#define VOP1_MOV_B32                    0x01u
#define VOP1_READFIRSTLANE_B32          0x02u
#define VOP1_CVT_F32_I32                0x05u
#define VOP1_CVT_F32_U32                0x06u
#define VOP1_CVT_U32_F32                0x07u
#define VOP1_CVT_I32_F32                0x08u
#define VOP1_CVT_F32_F16                0x0Bu
#define VOP1_FRACT_F32                  0x20u
#define VOP1_TRUNC_F32                  0x21u
#define VOP1_CEIL_F32                   0x22u
#define VOP1_RNDNE_F32                  0x23u
#define VOP1_FLOOR_F32                  0x24u
#define VOP1_EXP_F32                    0x25u
#define VOP1_LOG_F32                    0x27u
#define VOP1_RCP_F32                    0x2Au
#define VOP1_RSQ_F32                    0x2Eu
#define VOP1_SQRT_F32                   0x33u
#define VOP1_SIN_F32                    0x35u
#define VOP1_COS_F32                    0x36u
#define VOP1_NOT_B32                    0x37u
#define VOP1_BFREV_B32                  0x38u
#define VOP1_FFBH_U32                   0x39u
#define VOP1_FFBL_B32                   0x3Au
#define VOP1_FFBH_I32                   0x3Bu

/* VOP2 opcodes */
#define VOP2_CNDMASK_B32                0x00u
#define VOP2_READLANE_B32               0x01u
#define VOP2_WRITELANE_B32              0x02u
#define VOP2_ADD_F32                    0x03u
#define VOP2_SUB_F32                    0x04u
#define VOP2_SUBREV_F32                 0x05u
#define VOP2_MUL_LEGACY_F32             0x07u
#define VOP2_MUL_F32                    0x08u
#define VOP2_MUL_I32_I24                0x09u
#define VOP2_MIN_F32                    0x0Fu
#define VOP2_MAX_F32                    0x10u
#define VOP2_MIN_I32                    0x11u
#define VOP2_MAX_I32                    0x12u
#define VOP2_MIN_U32                    0x13u
#define VOP2_MAX_U32                    0x14u
#define VOP2_LSHRREV_B32                0x16u
#define VOP2_ASHRREV_I32                0x18u
#define VOP2_LSHLREV_B32                0x1Au
#define VOP2_AND_B32                    0x1Bu
#define VOP2_OR_B32                     0x1Cu
#define VOP2_XOR_B32                    0x1Du
#define VOP2_MAC_F32                    0x1Fu
#define VOP2_ADD_I32                    0x25u
#define VOP2_SUB_I32                    0x26u
#define VOP2_SUBREV_I32                 0x27u

/* VOP3a opcodes (VOPC + VOP2-in-VOP3 + 3-operand VOP3) */
#define VOP3_CMP_LT_F32                 0x001u
#define VOP3_CMP_EQ_F32                 0x002u
#define VOP3_CMP_LE_F32                 0x003u
#define VOP3_CMP_GT_F32                 0x004u
#define VOP3_CMP_LG_F32                 0x005u
#define VOP3_CMP_GE_F32                 0x006u
#define VOP3_CMP_NEQ_F32                0x00Du
#define VOP3_CMP_LT_I32                 0x081u
#define VOP3_CMP_EQ_I32                 0x082u
#define VOP3_CMP_LE_I32                 0x083u
#define VOP3_CMP_GT_I32                 0x084u
#define VOP3_CMP_NE_I32                 0x085u
#define VOP3_CMP_GE_I32                 0x086u
#define VOP3_CMP_LT_U32                 0x0C1u
#define VOP3_CMP_EQ_U32                 0x0C2u
#define VOP3_CMP_LE_U32                 0x0C3u
#define VOP3_CMP_GT_U32                 0x0C4u
#define VOP3_CMP_NE_U32                 0x0C5u
#define VOP3_CMP_GE_U32                 0x0C6u

#define VOP3_CNDMASK_B32                0x100u
#define VOP3_ADD_F32                    0x103u
#define VOP3_SUB_F32                    0x104u
#define VOP3_MUL_F32                    0x108u
#define VOP3_MIN_F32                    0x10Fu
#define VOP3_MAX_F32                    0x110u
#define VOP3_BCNT_U32_B32               0x122u
#define VOP3_CVT_PK_U16_U32             0x130u
#define VOP3_CVT_PK_I16_I32             0x131u
#define VOP3_CVT_PKRTZ_F16_F32         0x12Fu
#define VOP3_MAD_F32                    0x141u
#define VOP3_CUBEID_F32                 0x144u
#define VOP3_CUBESC_F32                 0x145u
#define VOP3_CUBETC_F32                 0x146u
#define VOP3_CUBEMA_F32                 0x147u
#define VOP3_BFE_U32                    0x148u
#define VOP3_MBCNT_LO_U32_B32           0x123u
#define VOP3_MBCNT_HI_U32_B32           0x124u
#define VOP3_BFE_I32                    0x149u
#define VOP3_BFI_B32                    0x14Au
#define VOP3_FMA_F32                    0x14Bu
#define VOP3_MSAD_U8                    0x171u
#define VOP3_MED3_F32                   0x157u
#define VOP3_MUL_LO_U32                 0x169u
#define VOP3_MUL_HI_U32                 0x16Au
#define VOP3_MUL_LO_I32                 0x16Bu
#define VOP3_MUL_HI_I32                 0x16Cu
#define VOP3_RCP_F32                    0x1AAu

/* VINTRP opcodes */
#define VINTRP_P1_F32                   0u
#define VINTRP_P2_F32                   1u
#define VINTRP_MOV_F32                  2u

/* MUBUF opcodes */
#define MUBUF_LOAD_FORMAT_XYZW          0x03u
#define MUBUF_STORE_FORMAT_X            0x04u
#define MUBUF_STORE_FORMAT_XYZW         0x07u
#define MUBUF_LOAD_UBYTE                0x08u
#define MUBUF_LOAD_USHORT               0x0Au
#define MUBUF_LOAD_DWORD                0x0Cu
#define MUBUF_LOAD_DWORDX2              0x0Du
#define MUBUF_LOAD_DWORDX4              0x0Eu
#define MUBUF_LOAD_DWORDX3              0x0Fu
#define MUBUF_STORE_DWORD               0x1Cu
#define MUBUF_STORE_DWORDX2             0x1Du
#define MUBUF_STORE_DWORDX4             0x1Eu
#define MUBUF_STORE_DWORDX3             0x1Fu
#define MUBUF_WBINVL1                   0x71u /* GFX7 buffer_wbinvl1 */
#define MUBUF_ATOMIC_SWAP               0x30u
#define MUBUF_ATOMIC_CMPSWAP            0x31u
#define MUBUF_ATOMIC_ADD                0x32u
#define MUBUF_ATOMIC_SUB                0x33u
#define MUBUF_ATOMIC_SMIN               0x35u
#define MUBUF_ATOMIC_UMIN               0x36u
#define MUBUF_ATOMIC_SMAX               0x37u
#define MUBUF_ATOMIC_UMAX               0x38u
#define MUBUF_ATOMIC_AND                0x39u
#define MUBUF_ATOMIC_OR                 0x3Au
#define MUBUF_ATOMIC_XOR                0x3Bu

/* MIMG opcodes */
#define MIMG_LOAD                       0x00u
#define MIMG_LOAD_MIP                   0x01u
#define MIMG_STORE                      0x08u
#define MIMG_ATOMIC_SWAP                0x0Fu
#define MIMG_ATOMIC_CMPSWAP             0x10u
#define MIMG_ATOMIC_ADD                 0x11u
#define MIMG_ATOMIC_SUB                 0x12u
#define MIMG_ATOMIC_SMIN                0x14u
#define MIMG_ATOMIC_UMIN                0x15u
#define MIMG_ATOMIC_SMAX                0x16u
#define MIMG_ATOMIC_UMAX                0x17u
#define MIMG_ATOMIC_AND                 0x18u
#define MIMG_ATOMIC_OR                  0x19u
#define MIMG_ATOMIC_XOR                 0x1Au
#define MIMG_SAMPLE                     0x20u
#define MIMG_SAMPLE_D                   0x22u
#define MIMG_SAMPLE_L                   0x24u
#define MIMG_SAMPLE_B                   0x25u
#define MIMG_SAMPLE_LZ                  0x27u
#define MIMG_SAMPLE_C                   0x28u
#define MIMG_SAMPLE_C_LZ                0x2Fu
#define MIMG_SAMPLE_C_L                 0x2Cu
#define MIMG_SAMPLE_O                   0x30u
#define MIMG_GATHER4_LZ                 0x47u
#define MIMG_GATHER4_C_LZ               0x4Fu
#define MIMG_GATHER4_LZ_O               0x57u
#define MIMG_GATHER4_C_LZ_O             0x5Fu
#define MIMG_GET_LOD                    0x60u
#define CIK_IMG_LAST_LEVEL_SHIFT        16u
#define CIK_IMG_LAST_LEVEL_MAX          0xFu
#define CIK_IMG_BASE_LEVEL_SHIFT        12u
#define CIK_IMG_BASE_LEVEL_MASK         (0xFu << CIK_IMG_BASE_LEVEL_SHIFT)
#define CIK_IMG_DST_SEL_W_SHIFT         9u
#define CIK_IMG_DST_SEL_ONE             1u
#define CIK_RAW_BUFFER_WORD3            0x00024FACu /* XYZW, 32 uint; as Ps4Gfx3dBuildBufDesc */
#define CIK_IMG_NUM_FORMAT_SHIFT        26u
#define CIK_IMG_NUM_FORMAT_UINT         4u
#define CIK_IMG_NUM_FORMAT_INT_MASK     0xEu /* UINT and SINT differ only in bit 0. */
#define PS4_IMG_MINLOD_FRACTION_BITS    8u
#define PS4_IMG_MINLOD_MAX_VALID_MIP    15u
#define PS4_IMG_MINLOD_EMPTY            0x1000u
#define CIK_SAMP_MIN_LOD_BITS           12u
#define CIK_SAMP_DEPTH_COMPARE_SHIFT    12u /* SQ_IMG_SAMP_WORD0.DEPTH_COMPARE_FUNC */
#define CIK_SAMP_LOD_MASK               0xFFFu
#define CIK_SAMP_MAX_LOD_SHIFT          12u

/* DS (LDS) opcodes */
#define DS_ADD_U32                      0x00u
#define DS_MIN_I32                      0x05u
#define DS_MAX_I32                      0x06u
#define DS_MIN_U32                      0x07u
#define DS_MAX_U32                      0x08u
#define DS_AND_B32                      0x09u
#define DS_OR_B32                       0x0Au
#define DS_XOR_B32                      0x0Bu
#define DS_WRITE_B32                    0x0Du
#define DS_CMPST_B32                    0x10u
#define DS_ADD_RTN_U32                  0x20u
#define DS_MIN_RTN_I32                  0x25u
#define DS_MAX_RTN_I32                  0x26u
#define DS_MIN_RTN_U32                  0x27u
#define DS_MAX_RTN_U32                  0x28u
#define DS_AND_RTN_B32                  0x29u
#define DS_OR_RTN_B32                   0x2Au
#define DS_XOR_RTN_B32                  0x2Bu
#define DS_WRXCHG_RTN_B32               0x2Du
#define DS_CMPST_RTN_B32                0x30u
#define DS_READ_B32                     0x36u

/* EXP targets */
#define EXP_MRT0                        0u
#define EXP_MRTZ                        8u
#define EXP_NULL                        9u
#define EXP_POS0                        12u
#define EXP_PARAM0                      32u

/* ============================================================================
 * DXBC Container & SM4/SM5 Bytecode Definitions
 * ============================================================================ */

#define FOURCC_DXBC                     0x43425844u
#define FOURCC_SHDR                     0x52444853u
#define FOURCC_SHEX                     0x58454853u
#define FOURCC_ISGN                     0x4E475349u
#define FOURCC_ISG1                     0x31475349u
#define FOURCC_OSGN                     0x4E47534Fu
#define FOURCC_OSG1                     0x3147534Fu
#define FOURCC_OSG5                     0x3547534Fu

/* SM4/SM5 opcodes (D3D10_SB_OPCODE_TYPE / D3D11_SB_OPCODE_TYPE) */
#define SM4_OP_ADD                      0x00u
#define SM4_OP_AND                      0x01u
#define SM4_OP_BREAK                    0x02u
#define SM4_OP_BREAKC                   0x03u
#define SM4_OP_CALL                     0x04u
#define SM4_OP_CALLC                    0x05u
#define SM4_OP_CASE                     0x06u
#define SM4_OP_CONTINUE                 0x07u
#define SM4_OP_CONTINUEC                0x08u
#define SM4_OP_DEFAULT                  0x0Au
#define SM4_OP_DERIV_RTX                0x0Bu
#define SM4_OP_DERIV_RTY                0x0Cu
#define SM4_OP_DISCARD                  0x0Du
#define SM4_OP_DIV                      0x0Eu
#define SM4_OP_DP2                      0x0Fu
#define SM4_OP_DP3                      0x10u
#define SM4_OP_DP4                      0x11u
#define SM4_OP_CUT                      0x09u
#define SM4_OP_EMIT                     0x13u
#define SM4_OP_EMITTHENCUT              0x14u
#define SM4_OP_ELSE                     0x12u
#define SM4_OP_ENDIF                    0x15u
#define SM4_OP_ENDLOOP                  0x16u
#define SM4_OP_ENDSWITCH                0x17u
#define SM4_OP_EQ                       0x18u
#define SM4_OP_EXP                      0x19u
#define SM4_OP_FRC                      0x1Au
#define SM4_OP_FTOI                     0x1Bu
#define SM4_OP_FTOU                     0x1Cu
#define SM4_OP_GE                       0x1Du
#define SM4_OP_IADD                     0x1Eu
#define SM4_OP_IF                       0x1Fu
#define SM4_OP_IEQ                      0x20u
#define SM4_OP_IGE                      0x21u
#define SM4_OP_ILT                      0x22u
#define SM4_OP_IMAD                     0x23u
#define SM4_OP_IMAX                     0x24u
#define SM4_OP_IMIN                     0x25u
#define SM4_OP_IMUL                     0x26u
#define SM4_OP_INE                      0x27u
#define SM4_OP_INEG                     0x28u
#define SM4_OP_ISHL                     0x29u
#define SM4_OP_ISHR                     0x2Au
#define SM4_OP_ITOF                     0x2Bu
#define SM4_OP_LD                       0x2Du
#define SM4_OP_LABEL                    0x2Cu
#define SM4_OP_LD_MS                    0x2Eu
#define SM4_OP_LOG                      0x2Fu
#define SM4_OP_LOOP                     0x30u
#define SM4_OP_LT                       0x31u
#define SM4_OP_MAD                      0x32u
#define SM4_OP_MIN                      0x33u
#define SM4_OP_MAX                      0x34u
#define SM4_OP_SHADER_DATA              0x35u
#define SM4_OP_MOV                      0x36u
#define SM4_OP_MOVC                     0x37u
#define SM4_OP_MUL                      0x38u
#define SM4_OP_NE                       0x39u
#define SM4_OP_NOP                      0x3Au
#define SM4_OP_NOT                      0x3Bu
#define SM4_OP_OR                       0x3Cu
#define SM4_OP_RESINFO                  0x3Du
#define SM4_OP_RET                      0x3Eu
#define SM4_OP_RETC                     0x3Fu
#define SM4_OP_ROUND_NE                 0x40u
#define SM4_OP_ROUND_NI                 0x41u
#define SM4_OP_ROUND_PI                 0x42u
#define SM4_OP_ROUND_Z                  0x43u
#define SM4_OP_RSQ                      0x44u
#define SM4_OP_SAMPLE                   0x45u
#define SM4_OP_SAMPLE_C                 0x46u
#define SM4_OP_SAMPLE_C_LZ              0x47u
#define SM4_OP_SAMPLE_L                 0x48u
#define SM4_OP_SAMPLE_D                 0x49u
#define SM4_OP_SAMPLE_B                 0x4Au
#define SM4_OP_SQRT                     0x4Bu
#define SM4_OP_SWITCH                   0x4Cu
#define SM4_OP_SINCOS                   0x4Du
#define SM4_OP_UDIV                     0x4Eu
#define SM4_OP_ULT                      0x4Fu
#define SM4_OP_UGE                      0x50u
#define SM4_OP_UMUL                     0x51u
#define SM4_OP_UMAD                     0x52u
#define SM4_OP_UMAX                     0x53u
#define SM4_OP_UMIN                     0x54u
#define SM4_OP_USHR                     0x55u
#define SM4_OP_UTOF                     0x56u
#define SM4_OP_XOR                      0x57u
#define SM4_OP_DCL_RESOURCE             0x58u
#define SM4_OP_DCL_CONSTANT_BUFFER      0x59u
#define SM4_OP_DCL_SAMPLER              0x5Au
#define SM4_OP_DCL_INDEX_RANGE          0x5Bu
#define SM4_OP_DCL_OUTPUT_TOPOLOGY      0x5Cu
#define SM4_OP_DCL_INPUT_PRIMITIVE      0x5Du
#define SM4_OP_DCL_VERTICES_OUT         0x5Eu
#define SM4_OP_DCL_INPUT                0x5Fu
#define SM4_OP_DCL_INPUT_SGV            0x60u
#define SM4_OP_DCL_INPUT_SIV            0x61u
#define SM4_OP_DCL_INPUT_PS             0x62u
#define SM4_OP_DCL_INPUT_PS_SGV         0x63u
#define SM4_OP_DCL_INPUT_PS_SIV         0x64u
#define SM4_OP_DCL_OUTPUT               0x65u
#define SM4_OP_DCL_OUTPUT_SGV           0x66u
#define SM4_OP_DCL_OUTPUT_SIV           0x67u
#define SM4_OP_DCL_TEMPS                0x68u
#define SM4_OP_DCL_INDEXABLE_TEMP       0x69u
#define SM4_OP_DCL_GLOBAL_FLAGS         0x6Au
#define SM4_GLOBAL_FORCE_EARLY_DEPTH_STENCIL (0x04u << 11)
#define SM4_OP_LOD                      0x6Cu
#define SM4_OP_GATHER4                  0x6Du
#define SM4_OP_SAMPLE_POS               0x6Eu
#define SM4_OP_SAMPLE_INFO              0x6Fu
#define SM5_OP_HS_CONTROL_POINT_PHASE   0x72u
#define SM5_OP_HS_FORK_PHASE            0x73u
#define SM5_OP_HS_JOIN_PHASE            0x74u
#define SM5_OP_FCALL                     0x78u
#define SM5_OP_BUFINFO                  0x79u
#define SM4_OP_DERIV_RTX_COARSE         0x7Au
#define SM4_OP_DERIV_RTX_FINE           0x7Bu
#define SM4_OP_DERIV_RTY_COARSE         0x7Cu
#define SM4_OP_DERIV_RTY_FINE           0x7Du
#define SM5_OP_GATHER4_C                 0x7Eu
#define SM5_OP_GATHER4_PO                0x7Fu
#define SM5_OP_GATHER4_PO_C              0x80u
#define SM4_OP_RCP                      0x81u
#define SM4_OP_F32TOF16                 0x82u
#define SM4_OP_F16TOF32                 0x83u
#define SM4_OP_UADDC                    0x84u
#define SM4_OP_USUBB                    0x85u
#define SM4_OP_COUNTBITS                0x86u
#define SM4_OP_FIRSTBIT_HI              0x87u
#define SM4_OP_FIRSTBIT_LO              0x88u
#define SM4_OP_FIRSTBIT_SHI             0x89u
#define SM4_OP_UBFE                     0x8Au
#define SM4_OP_IBFE                     0x8Bu
#define SM4_OP_BFI                      0x8Cu
#define SM4_OP_BFREV                    0x8Du
#define SM4_OP_SWAPC                    0x8Eu
#define SM5_OP_DCL_STREAM                0x8Fu
#define SM5_OP_DCL_FUNCTION_BODY         0x90u
#define SM5_OP_DCL_FUNCTION_TABLE        0x91u
#define SM5_OP_DCL_INTERFACE             0x92u
#define SM5_OP_EMIT_STREAM               0x75u
#define SM5_OP_CUT_STREAM                0x76u
#define SM5_OP_EMITTHENCUT_STREAM        0x77u
#define SM5_OP_DCL_INPUT_CONTROL_POINTS  0x93u
#define SM5_OP_DCL_OUTPUT_CONTROL_POINTS 0x94u
#define SM5_OP_DCL_TESS_DOMAIN           0x95u
#define SM5_OP_DCL_TESS_PARTITIONING     0x96u
#define SM5_OP_DCL_TESS_OUTPUT_PRIMITIVE 0x97u
#define SM5_OP_DCL_HS_MAX_TESS_FACTOR    0x98u
#define SM5_OP_DCL_HS_FORK_INSTANCES     0x99u
#define SM5_OP_DCL_HS_JOIN_INSTANCES     0x9Au
#define SM5_OP_DCL_THREAD_GROUP         0x9Bu
#define SM5_OP_DCL_UAV_TYPED            0x9Cu
#define SM5_OP_DCL_UAV_RAW              0x9Du
#define SM5_OP_DCL_UAV_STRUCTURED       0x9Eu
#define SM5_OP_DCL_TGSM_RAW             0x9Fu
#define SM5_OP_DCL_TGSM_STRUCTURED      0xA0u
#define SM5_OP_DCL_RESOURCE_RAW         0xA1u
#define SM5_OP_DCL_RESOURCE_STRUCTURED  0xA2u
#define SM5_OP_LD_UAV_TYPED             0xA3u
#define SM5_OP_STORE_UAV_TYPED          0xA4u
#define SM5_OP_LD_RAW                   0xA5u
#define SM5_OP_STORE_RAW                0xA6u
#define SM5_OP_LD_STRUCTURED            0xA7u
#define SM5_OP_STORE_STRUCTURED         0xA8u
#define SM5_OP_ATOMIC_AND               0xA9u
#define SM5_OP_ATOMIC_OR                0xAAu
#define SM5_OP_ATOMIC_XOR               0xABu
#define SM5_OP_ATOMIC_CMP_STORE         0xACu
#define SM5_OP_ATOMIC_IADD              0xADu
#define SM5_OP_ATOMIC_IMAX              0xAEu
#define SM5_OP_ATOMIC_IMIN              0xAFu
#define SM5_OP_ATOMIC_UMAX              0xB0u
#define SM5_OP_ATOMIC_UMIN              0xB1u
#define SM5_OP_IMM_ATOMIC_ALLOC         0xB2u
#define SM5_OP_IMM_ATOMIC_CONSUME       0xB3u
#define SM5_OP_IMM_ATOMIC_IADD          0xB4u
#define SM5_OP_IMM_ATOMIC_AND           0xB5u
#define SM5_OP_IMM_ATOMIC_OR            0xB6u
#define SM5_OP_IMM_ATOMIC_XOR           0xB7u
#define SM5_OP_IMM_ATOMIC_EXCH          0xB8u
#define SM5_OP_IMM_ATOMIC_CMP_EXCH      0xB9u
#define SM5_OP_IMM_ATOMIC_IMAX          0xBAu
#define SM5_OP_IMM_ATOMIC_IMIN          0xBBu
#define SM5_OP_IMM_ATOMIC_UMAX          0xBCu
#define SM5_OP_IMM_ATOMIC_UMIN          0xBDu
#define SM5_OP_SYNC                     0xBEu
#define SM5_OP_EVAL_SNAPPED             0xCBu
#define SM5_OP_EVAL_SAMPLE_INDEX        0xCCu
#define SM5_OP_EVAL_CENTROID            0xCDu
#define SM5_OP_DCL_GS_INSTANCES         0xCEu
#define SM5_OP_MSAD                     0xD5u

/* SM4/SM5 register types */
#define SM4_RT_TEMP                     0x00u
#define SM4_RT_INPUT                    0x01u
#define SM4_RT_OUTPUT                   0x02u
#define SM4_RT_INDEXABLE_TEMP           0x03u
#define SM4_RT_IMMCONST                 0x04u
#define SM4_RT_IMMCONST64               0x05u
#define SM4_RT_SAMPLER                  0x06u
#define SM4_RT_RESOURCE                 0x07u
#define SM4_RT_CONSTBUFFER              0x08u
#define SM4_RT_IMMCONSTBUFFER           0x09u
#define SM4_RT_LABEL                    0x0Au
#define SM4_RT_PRIMID                   0x0Bu
#define SM5_RT_GS_INSTANCE_ID           0x25u
#define SM4_RT_DEPTHOUT                 0x0Cu
#define SM4_RT_NULL                     0x0Du
#define SM4_RT_COVERAGEOUT              0x0Fu
#define SM4_RT_RASTERIZER               0x0Eu
#define SM4_RT_OMASK                    0x0Fu
#define SM5_RT_FUNCTION_BODY            0x11u /* fb#, the label of an interface function */
#define SM5_RT_FUNCTION_POINTER         0x13u
#define SM5_RT_OUTPUT_CONTROL_POINT_ID  0x16u /* vOutputControlPointID */
#define SM5_RT_FORK_INSTANCE_ID         0x17u /* vForkInstanceID */
#define SM5_RT_JOIN_INSTANCE_ID         0x18u /* vJoinInstanceID */
#define SM5_RT_INPUT_CONTROL_POINT      0x19u /* vicp */
#define SM5_RT_OUTPUT_CONTROL_POINT     0x1Au /* vocp */
#define SM5_RT_INPUT_PATCH_CONSTANT     0x1Bu /* vpc */
#define SM5_RT_INPUT_DOMAIN_POINT       0x1Cu /* vDomain */
#define SM5_RT_THIS                     0x1Du /* Data of the class instances */
#define SM5_RT_UAV                      0x1Eu
#define SM5_RT_TGSM                     0x1Fu
#define SM5_RT_THREAD_ID                0x20u /* SV_DispatchThreadID */
#define SM5_RT_THREAD_GROUP_ID          0x21u /* SV_GroupID */
#define SM5_RT_THREAD_ID_IN_GROUP       0x22u /* SV_GroupThreadID */
#define SM5_RT_COVERAGE                 0x23u /* SV_Coverage input */
#define SM5_RT_THREAD_ID_IN_GROUP_FLAT  0x24u /* SV_GroupIndex */
#define SM5_RT_DEPTHOUT_GE              0x26u
#define SM5_RT_DEPTHOUT_LE              0x27u

/* SM4/SM5 resource dimensions (bits [15:11] of dcl_resource opcode token) */
#define SM4_RES_DIM_BUFFER              1u
#define SM4_RES_DIM_TEXTURE1D           2u
#define SM4_RES_DIM_TEXTURE2D           3u
#define SM4_RES_DIM_TEXTURE2DMS         4u
#define SM4_RES_DIM_TEXTURE3D           5u
#define SM4_RES_DIM_TEXTURECUBE         6u
#define SM4_RES_DIM_TEXTURE1DARRAY      7u
#define SM4_RES_DIM_TEXTURE2DARRAY      8u
#define SM4_RES_DIM_TEXTURE2DMSARRAY    9u
#define SM4_RES_DIM_TEXTURECUBEARRAY    10u
#define SM5_RES_DIM_RAW_BUFFER          11u
#define SM5_RES_DIM_STRUCTURED_BUFFER   12u

/* DXGI_FORMAT values used in vertex input unpacking */
#define DXGI_FMT_R32G32B32A32_FLOAT     2u
#define DXGI_FMT_R32G32B32A32_UINT      3u
#define DXGI_FMT_R32G32B32A32_SINT      4u
#define DXGI_FMT_R32G32B32_FLOAT        6u
#define DXGI_FMT_R32G32B32_UINT         7u
#define DXGI_FMT_R32G32B32_SINT         8u
#define DXGI_FMT_R16G16B16A16_FLOAT     10u
#define DXGI_FMT_R16G16B16A16_UNORM     11u
#define DXGI_FMT_R16G16B16A16_UINT      12u
#define DXGI_FMT_R16G16B16A16_SNORM     13u
#define DXGI_FMT_R16G16B16A16_SINT      14u
#define DXGI_FMT_R32G32_FLOAT           16u
#define DXGI_FMT_R32G32_UINT            17u
#define DXGI_FMT_R32G32_SINT            18u
#define DXGI_FMT_R10G10B10A2_UNORM      24u
#define DXGI_FMT_R10G10B10A2_UINT       25u
#define DXGI_FMT_R11G11B10_FLOAT        26u
#define DXGI_FMT_R8G8B8A8_UNORM         28u
#define DXGI_FMT_R8G8B8A8_UNORM_SRGB    29u
#define DXGI_FMT_R8G8B8A8_UINT          30u
#define DXGI_FMT_R8G8B8A8_SNORM         31u
#define DXGI_FMT_R8G8B8A8_SINT          32u
#define DXGI_FMT_R16G16_FLOAT           34u
#define DXGI_FMT_R16G16_UNORM           35u
#define DXGI_FMT_R16G16_UINT            36u
#define DXGI_FMT_R16G16_SNORM           37u
#define DXGI_FMT_R16G16_SINT            38u
#define DXGI_FMT_R32_FLOAT              41u
#define DXGI_FMT_R32_UINT               42u
#define DXGI_FMT_R32_SINT               43u
#define DXGI_FMT_R8G8_UNORM             49u
#define DXGI_FMT_R8G8_UINT              50u
#define DXGI_FMT_R8G8_SNORM             51u
#define DXGI_FMT_R8G8_SINT              52u
#define DXGI_FMT_R16_FLOAT              54u
#define DXGI_FMT_R16_UNORM              56u
#define DXGI_FMT_R16_UINT               57u
#define DXGI_FMT_R16_SNORM              58u
#define DXGI_FMT_R16_SINT               59u
#define DXGI_FMT_R8_UNORM               61u
#define DXGI_FMT_R8_UINT                62u
#define DXGI_FMT_R8_SNORM               63u
#define DXGI_FMT_R8_SINT                64u
#define DXGI_FMT_B8G8R8A8_UNORM         87u
#define DXGI_FMT_B8G8R8X8_UNORM         88u
#define DXGI_FMT_B8G8R8A8_UNORM_SRGB    91u

/* Compiler limits */
#define MAX_IO_REGS                     32u
#define MAX_TEMPS                       4096u /* D3D limit of r# and x#[] registers together */
#define MAX_FIXED_TEMPS                 48u   /* Above it, only the used components get VGPRs. */
#define MAX_SRVS                        PS4_GCN_PHYSICAL_SRVS
#define MAX_UAVS                        PS4_GCN_PHYSICAL_UAVS
#define PS_UAV_DIMS                     (1u << SM4_RES_DIM_BUFFER | 1u << SM4_RES_DIM_TEXTURE1D | \
                                         1u << SM4_RES_DIM_TEXTURE2D | 1u << SM4_RES_DIM_TEXTURE3D | \
                                         1u << SM4_RES_DIM_TEXTURE1DARRAY | 1u << SM4_RES_DIM_TEXTURE2DARRAY)
#define MAX_TGSMS                       16u
#define MAX_LDS_BYTES                   32768u
#define MAX_SAMPLERS                    PS4_GCN_PHYSICAL_SAMPLERS
#define MAX_CBS                         PS4_GCN_PHYSICAL_CBS
#define MAX_CF_DEPTH                    96u /* D3D limits: 64 blocks and 32 calls */
#define MAX_STATIC_LABELS               4096u
#define MAX_INLINED_INSTRUCTIONS         65536u
#define MAX_HS_PHASE_INSTANCES          128u
#define MAX_TESS_FACTORS                6u
#define MUBUF_MAX_OFFSET                0xfffu
#define MAX_ICB_VEC4S                   4096u
#define MAX_SELECTED_ICB_VEC4S          256u /* A relative index into more reads them from memory. */

#define RES_KIND_TYPED                  0u
#define RES_KIND_RAW                    1u
#define RES_KIND_STRUCTURED             2u

/* ============================================================================
 * Parsed DXBC Operand Representation
 * ============================================================================ */

typedef struct _DXBC_INDEX
{
    uint32_t Imm;
    uint32_t Rep;
    int      HasRel;
    uint32_t RelRegType;
    uint32_t RelRegIdx;
    uint32_t RelComp;
    int      RelHasSubIdx;
    int      RelNested; /* The index register has a form that is not translated. */
    uint32_t RelSubIdx;
    int      RelSubHasRel; /* The index register is x#[r# + RelSubIdx]. */
    uint32_t RelSubRegIdx;
    uint32_t RelSubComp;
} DXBC_INDEX;

typedef struct _DXBC_OPERAND
{
    uint32_t   RegType;
    uint32_t   NumComps;    /* 0, 1, or 4 */
    uint32_t   WriteMask;   /* [3:0] */
    uint8_t    Swizzle[4];  /* 0..3 per channel */
    uint32_t   Order;       /* 0, 1, 2, or 3 */
    DXBC_INDEX Idx[3];
    uint32_t   Imm[4];
    int        Neg;
    int        Abs;
} DXBC_OPERAND;

/* ============================================================================
 * Control Flow Frame (GCN SGPR EXEC Mask Stack)
 * ============================================================================ */

/*
 * Nested blocks can need more masks than there are SGPRs. The others live in
 * two lanes each of VGPRs that no lane uses for its own value, so EXEC does not
 * matter for them.
 */
#define CF_LANE_MASK            0x100u
#define CF_LANE_MASKS_PER_VGPR  32u
#define CF_LANE_VGPRS           16u

typedef enum _CF_KIND
{
    CF_IF = 1,
    CF_LOOP = 2,
    CF_SWITCH = 3,
    CF_CALL = 4
} CF_KIND;

typedef struct _CF_FRAME
{
    CF_KIND  Kind;
    /* Masks: a 2-SGPR pair, or CF_LANE_MASK + n in the lanes of a VGPR. */
    uint32_t SgprSaved;       /* saved EXEC on entry */
    uint32_t SgprAux1;        /* IF: then_mask; LOOP/SWITCH: broken_mask; CALL: not_returned */
    uint32_t SgprAux2;        /* LOOP: cont_mask; SWITCH: matched_mask */
    uint32_t SgprAux3;        /* SWITCH: in_case_mask */
    uint32_t SgprAllocEnd;    /* restore points of the allocators */
    uint32_t LaneAllocEnd;
    uint32_t VgprAllocEnd;
    uint32_t SwitchCondVgpr;  /* VGPR holding switch selector */
    uint32_t CallLabel;
    uint32_t PatchBranch1;    /* IF: cbranch_execz to else/endif; LOOP: top_dw */
    uint32_t PatchBranch2;    /* IF: else cbranch_execz to endif */
    int      HasElse;
    int      HasContMask;
} CF_FRAME;

typedef struct _DXBC_LABEL
{
    uint32_t Id, Begin, End;
} DXBC_LABEL;

/* Function bodies fb# have their own numbers. */
#define FUNCTION_BODY_LABEL 0x80000000u

typedef struct _DXBC_FUNCTION_TABLE
{
    uint32_t Id, BodyCount;
    uint32_t *BodyIds;
} DXBC_FUNCTION_TABLE;

typedef struct _DXBC_INTERFACE
{
    uint32_t Id, ArraySize, CallSiteCount, TableCount;
    uint32_t *TableIds;
} DXBC_INTERFACE;

/*
 * Dynamic linkage is resolved while compiling: the class instances are known, so a read of
 * this[] is a constant. DXBC copies it to r# before it indexes cb#, t# or s#, so the
 * compiler follows the r# components whose value is the same constant in all active lanes.
 */
typedef struct _KNOWN_VALUE
{
    uint8_t  RegType, Comp;
    uint16_t Reg;
    uint32_t Value;
} KNOWN_VALUE;

typedef struct _KNOWN_VALUES
{
    uint32_t Count;
    KNOWN_VALUE Items[64]; /* Values that do not fit are not known. */
} KNOWN_VALUES;

/* A block that not all lanes may run, or run to its end. */
typedef struct _KNOWN_BLOCK
{
    KNOWN_VALUES Entry; /* Where the block starts, */
    KNOWN_VALUES Exit;  /* and what of it no instruction in the block has written. */
} KNOWN_BLOCK;

/* ============================================================================
 * Compiler State
 * ============================================================================ */

typedef struct _IO_DECL
{
    int      Declared;
    uint32_t Mask;
    uint32_t SysVal;
    uint8_t  ClipMask, CullMask;
    uint32_t SampleIndexMask;
    uint32_t PrimitiveIdMask;
    uint32_t InterpMode;  /* D3D11_DDI_INTERPOLATION_MODE */
    int      AttrIdx;     /* PS param slot 0..15, or VS param slot 0..15 (-1 if sysval) */
    int      VgprBase;    /* Allocated VGPR base (-1 if unallocated) */
    int      GsVgprBase[6]; /* GS input bases; adjacency has up to six vertices */
    uint8_t  IndexFirst[4], IndexEnd[4];
} IO_DECL;

typedef struct _IDX_TEMP_DECL
{
    int      Declared;
    uint32_t Count;
    uint32_t Comps;
    uint32_t VgprBase;
    int      InScratch;     /* Then it has one more element, for all indices out of range. */
    uint32_t ScratchOffset; /* In bytes per lane */
} IDX_TEMP_DECL;

/* Hull and domain shader inputs by register: declarations for each register type.
 * A domain shader reads all of them from the off-chip ring. */
enum
{
    TESS_INPUT_POINTS,        /* Input control points, for the HS in LDS: v[][] or vicp[][]. */
    TESS_INPUT_OUTPUT_POINTS, /* Output control points in LDS: vocp[][]. */
    TESS_INPUT_PATCH,         /* Patch constants, for the HS in VGPRs: vpc[]. */
    TESS_INPUT_KINDS
};

/* An fcall has a block around all of its bodies and one for each. */
#define MAX_KNOWN_BLOCKS (2u * MAX_CF_DEPTH)

typedef enum _HS_PHASE_KIND
{
    HS_PHASE_NONE,
    HS_PHASE_CONTROL_POINT,
    HS_PHASE_FORK,
    HS_PHASE_JOIN
} HS_PHASE_KIND;

typedef struct _HS_PHASE
{
    HS_PHASE_KIND Kind;
    uint32_t Begin, End; /* DWORDs of the phase, without its opcode. */
} HS_PHASE;

/*
 * How an attempt to compile a shader places its registers. The fixed layout
 * gives r# and x#[] consecutive VGPRs. A shader that exceeds a register budget
 * is compiled again with the next layout, so a shader that fits never changes.
 */
typedef enum _GCN_LAYOUT
{
    GCN_LAYOUT_FIXED,
    GCN_LAYOUT_COMPACT, /* VGPRs only for the r# components that the shader names. */
    GCN_LAYOUT_SCRATCH  /* The same, with what exceeds the VGPRs in scratch memory. */
} GCN_LAYOUT;

/* The host tests also run with the later layouts forced on every shader. */
#ifndef GCN_FIRST_LAYOUT
#define GCN_FIRST_LAYOUT GCN_LAYOUT_FIXED
#endif
/* They also lower this limit, so that small shaders use scratch memory. */
#ifndef GCN_SCRATCH_LAYOUT_VGPRS
#define GCN_SCRATCH_LAYOUT_VGPRS 256u /* For r# and x#[] together. */
#endif

typedef struct _GCN_ATTEMPT
{
    GCN_LAYOUT Layout;
    uint32_t FlowVgprs; /* Kept free for switch selectors and masks, not in the fixed layout. */
    int Retry; /* Set by an attempt that fails and has a next layout to try. */
} GCN_ATTEMPT;

/* Placement of an r# component that the shader does not name. */
#define TEMP_UNUSED UINT32_MAX
/* Placement of an r# component in scratch memory: this and its byte offset. */
#define TEMP_IN_SCRATCH 0x80000000u
/* COMPUTE_TMPRING_SIZE and SPI_TMPRING_SIZE count KiB per wave in 13 bits. */
#define MAX_SCRATCH_DWORDS (8191u * 1024u / (64u * 4u))

typedef struct _GCN_CTX
{
    PS4_GCN_STAGE Stage;
    GCN_LAYOUT Layout;
    int OverBudget; /* The failure may not happen with another layout, */
    int OverFlowBudget; /* or with more FlowVgprs. */
    uint32_t FlowVgprs;
    uint64_t Options;
    const PS4_GCN_SO_DECL *SoDecl;
    uint32_t SoDescOffset;
    uint32_t SoSlotCount;
    uint32_t SoSgpr;       /* SO_CONFIG, write index and buffer offsets. */
    uint32_t SoTableSgpr;
    uint32_t SoStream;
    uint32_t DsAsEs;
    uint32_t DsOffchipSgpr; /* System SGPR with the off-chip offset of a domain shader. */
    uint32_t *Code;
    uint32_t CodeLen;
    uint32_t CodeCap;
    int      Failed;
    char     ErrorMsg[256];

    /* Resource / metadata tracking */
    uint32_t MaxVgprUsed;
    uint32_t MaxSgprUsed;
    uint8_t CbSlots[MAX_CBS];
    uint8_t SrvSlots[MAX_SRVS];
    uint8_t SamplerSlots[MAX_SAMPLERS];
    uint8_t VsSrvRemap[PS4_GCN_LOGICAL_SRVS];
    uint32_t VsSrvTableOffset;
    uint8_t VsSamplerRemap[PS4_GCN_LOGICAL_SAMPLERS];
    uint32_t VsSrvRemapCount;
    uint32_t VsSamplerRemapCount;
    uint32_t UsedVbMask;
    uint32_t UsedUavMask;
    PS4_GCN_PS_UAV PsUavs[MAX_UAVS];
    uint32_t UsedUavCounterMask;
    uint32_t CachedCbSlot;
    uint32_t MaxCfSgprs;
    uint32_t PersistentCb4Sgpr;
    uint32_t ThreadGroupSize[3];
    uint32_t LdsBytes;
    uint32_t CsUsesFlattenedId;
    uint32_t CsFlatIdVgpr;
    uint32_t UsesKill;
    uint32_t UsesVolumeMipLoads;
    uint32_t NeedsWqm;
    uint32_t UsesInstanceId;
    uint32_t GsReadsPrimitiveId;
    uint32_t GsReadsInstanceId;
    uint32_t UsesVertexId;
    uint32_t UsesEarlyRet;
    uint32_t UsesLoopContinue;
    uint32_t UsesDepthOut;
    uint32_t ForceEarlyDepthStencil;
    uint32_t UsesCoverageOut;
    uint32_t HasIoIndexRange;
    uint32_t GsInputVertices;
    uint32_t GsUserSgprs; /* The GSVS offset and wave ID follow the user SGPRs. */
    uint32_t GsEmitOrdinalVgpr, GsStaticEmitOrdinal, GsMaxVertices;
    int GsStaticEmit;
    /* Output masks per stream; c->Outputs holds their union. Fixed-function
     * outputs matter only in the stream that reaches the rasterizer. */
    uint8_t GsStreamOutputs[PS4_GCN_SO_STREAMS][MAX_IO_REGS];
    uint32_t GsStreamDwords[PS4_GCN_SO_STREAMS];
    uint32_t GsStreams, GsExportStream;
    /* Per-stream vertex counts, kept only for several streams. */
    uint32_t GsStreamEmitVgpr[PS4_GCN_SO_STREAMS], GsStreamStaticOrdinal[PS4_GCN_SO_STREAMS];
    uint32_t NoParamMask; /* VS outputs without a parameter export. */
    /* GS outputs the copy VS also routes to fixed hardware destinations, as
     * 1 + register * 4 + component; zero means the GS does not write them. */
    uint32_t GsLayerOut, GsViewportOut, GsPrimitiveIdOut;
    uint32_t GsOneLayer; /* 1 + the layer that the copy VS keeps, 0 to export the layer. */
    uint32_t IoIndexVgpr;
    uint32_t GsRingVgpr; /* Not in the fixed layout: inputs stay in the ESGS ring until their use. */
    uint32_t PsReadsPosW;
    uint32_t PsNeedsLinearInterp;
    uint32_t PsNeedsPerspSample;
    uint32_t PsNeedsLinearSample;
    uint32_t PsCentroidInputs;
    uint32_t PsNeedsPerspCentroid;
    uint32_t PsNeedsLinearCentroid;
    uint32_t PsReadsPos;
    uint32_t PsReadsFrontFace;
    uint32_t PsReadsCoverage;
    uint32_t PsSnappedInputs;
    uint32_t PsSnappedPersp;
    uint32_t PsSnappedLinear;
    uint32_t PsInputEna;
    uint32_t ParamCount;
    uint32_t VsDistanceMasks;
    uint32_t PsReadsPrimitiveId;
    uint32_t PsPrimitiveIdVgpr;
    uint32_t PsPrimitiveIdAttr;
    uint32_t PsInputCntl[PS4_GCN_MAX_INTERP_PARAMS];
    uint8_t  ParamRegMap[PS4_GCN_MAX_INTERP_PARAMS];
    const PS4_GCN_PS_LANES *PsLanes;

    /* Hardware input VGPRs (PS) */
    uint32_t PsPerspIVgpr;
    uint32_t PsPerspJVgpr;
    uint32_t PsLinIVgpr;
    uint32_t PsLinJVgpr;
    uint32_t PsPerspSampleVgpr;
    uint32_t PsLinSampleVgpr;
    uint32_t PsPerspCentroidVgpr;
    uint32_t PsLinCentroidVgpr;
    uint32_t PsPosVgprBase;
    uint32_t PsPosWVgpr;
    uint32_t PsFrontFaceVgpr;
    uint32_t PsCoverageVgpr;
    uint32_t PsAncillaryVgpr;
    uint32_t PsSnapPerspBase;
    uint32_t PsSnapLinearBase;

    /* Hardware input VGPRs (VS) */
    uint32_t VsVertexIdVgpr;
    uint32_t VsInstanceIdVgpr;
    const PS4_GCN_LS_LAYOUT *LsLayout; /* VS as LS; v1 holds the vertex index. */

    /* Hull and domain shader */
    const PS4_GCN_TESS_LAYOUT *TessLayout;
    HS_PHASE_KIND HsPhase; /* The phase that is scanned or translated. */
    IO_DECL TessInputs[TESS_INPUT_KINDS][MAX_IO_REGS];
    uint32_t TessReadsPrimitiveId, HsReadsPointId, HsReadsInstanceId;
    uint32_t HsInstanceCount, HsInstanceId; /* Of the current fork or join phase. */
    uint32_t HsFactor[MAX_TESS_FACTORS]; /* In ring order: 1 + register * 4 + component. */
    uint32_t HsIdxTempVgprs, HsIdxTempBase; /* The indexable temporaries of all phases overlap. */
    uint32_t HsOutputVgprBase; /* So do the control-point outputs and the patch constants. */
    uint32_t HsOutputRegisters;
    uint32_t HsPointIdVgpr;   /* Output control point, 0..31. */
    uint32_t TessPatchVgpr;     /* Patch in the thread group. */
    uint32_t HsInputBaseVgpr; /* LDS address of the input control points of the patch. */
    uint32_t HsOutputBaseVgpr; /* LDS address of the output control points of the patch. */
    uint32_t DsPointBaseVgpr, DsPatchBaseVgpr; /* Off-chip addresses of the points and constants of the patch. */
    uint32_t DsDomainMask, DsDomainWVgpr;

    /* Shader register maps */
    IO_DECL       Inputs[MAX_IO_REGS];
    IO_DECL       Outputs[MAX_IO_REGS];
    uint32_t      NumTemps;
    uint32_t      TempVgprBase; /* Fixed layout. */
    uint32_t     *TempUse; /* Other layouts: weighted uses per component, */
    uint32_t     *TempLoc; /* and the VGPR of each component, or its place in scratch memory. */
    uint32_t      ScratchDwords;  /* Per lane; zero in a shader without scratch memory. */
    uint32_t      ScratchVgpr;    /* Address of stores beyond the immediate offsets. */
    uint32_t      ScratchWaveSgpr; /* The SGPR after all others that the hardware sets. */
    uint32_t      LoopDepth;
    uint32_t      DepthOutVgpr;
    uint32_t      CoverageOutVgpr;
    IDX_TEMP_DECL *IdxTemps;
    uint32_t      IdxTempCount;
    uint32_t      ResDim[MAX_SRVS];
    uint32_t      SrvKind[MAX_SRVS];
    uint32_t      SrvStride[MAX_SRVS];
    uint32_t      UavDim[MAX_UAVS];
    uint32_t      UavKind[MAX_UAVS];
    uint32_t      UavStride[MAX_UAVS];
    int           TgsmDeclared[MAX_TGSMS];
    uint32_t      TgsmOffset[MAX_TGSMS];
    uint32_t      TgsmStride[MAX_TGSMS];
    uint32_t      TgsmSize[MAX_TGSMS];

    /* Immediate constant buffer (dcl_immediateConstantBuffer) */
    uint32_t *IcbData;
    uint32_t  IcbVec4Count;
    uint32_t  IcbCodePos; /* Of its copy in the code, 0 without one. */

    /* Scratch VGPR pool (24 VGPRs) */
    uint32_t ScratchRes[4];   /* 4 VGPRs: per-component output staging */
    uint32_t ScratchSrc[4];   /* 4 VGPRs: current-channel operands */
    uint32_t ScratchAddr[12]; /* 12 consecutive VGPRs: MIMG vaddr / vdata / udiv rem */
    uint32_t ScratchAux[4];   /* 4 VGPRs: div/udiv/index/deriv temps */
    uint32_t FlowVgprCursor, FlowVgprEnd; /* Switch selectors and mask lanes. */
    uint32_t LaneMaskCursor, LaneVgprs[CF_LANE_VGPRS];

    /* SGPR allocation for CF stack and global masks */
    uint32_t SgprLiveMask;    /* 2-SGPR pair if NeedsWqm || UsesKill || UsesEarlyRet (exact EXEC minus kills) */
    uint32_t SgprNotRetMask;  /* 2-SGPR pair if UsesEarlyRet */
    uint32_t SgprCfCursor;
    CF_FRAME CfStack[MAX_CF_DEPTH];
    DXBC_LABEL *Labels;
    uint32_t LabelCount, LabelCapacity, MainEnd, InlinedInstructions;
    uint32_t CfDepth;
    DXBC_FUNCTION_TABLE *FunctionTables;
    uint32_t FunctionTableCount, FunctionTableCapacity;
    DXBC_INTERFACE *Interfaces;
    uint32_t InterfaceCount, InterfaceSlotCount, InterfaceCapacity;
    const uint32_t *FunctionTableIds;
    uint32_t FunctionTableIdCount;
    const uint32_t *PointerData;   /* One for each function table; NULL without linkage. */
    KNOWN_VALUES Known;
    KNOWN_BLOCK *KnownBlocks;
    uint32_t KnownBlockCount;
    uint8_t SrvLinked[MAX_SRVS];   /* Slots for undeclared resources that an instance selects. */

    /* Input layout (VS) */
    const PS4_GCN_INPUT_ELEMENT *InputLayout;
    uint32_t InputElementCount;
} GCN_CTX;

/* ============================================================================
 * Error & Code Buffer Helpers
 * ============================================================================ */

static void
ctx_fail(GCN_CTX *c, const char *fmt, ...)
{
    va_list ap;
    if (c->Failed)
        return;
    c->Failed = 1;
    va_start(ap, fmt);
    vsnprintf(c->ErrorMsg, sizeof(c->ErrorMsg), fmt, ap);
    va_end(ap);
}

/* Call in front of ctx_fail() when the shader needs too many registers. */
static void
note_over_budget(GCN_CTX *c)
{
    if (!c->Failed)
        c->OverBudget = 1;
}

/* Decides what follows a failed attempt. */
static void
plan_retry(const GCN_CTX *c, GCN_ATTEMPT *attempt)
{
    attempt->Retry = 1;
    if (c->OverBudget && attempt->Layout == GCN_LAYOUT_FIXED)
        attempt->Layout = GCN_LAYOUT_COMPACT;
    else if (c->OverBudget && attempt->Layout == GCN_LAYOUT_COMPACT)
        attempt->Layout = GCN_LAYOUT_SCRATCH;
    else if (c->OverFlowBudget && attempt->FlowVgprs < MAX_CF_DEPTH)
        attempt->FlowVgprs += attempt->FlowVgprs < 4u ? 1u : attempt->FlowVgprs;
    else
        attempt->Retry = 0;
}

/*
 * The VGPRs that a wave may use. All waves of a thread group run at once on one
 * compute unit, where each of the four SIMDs has 256 VGPRs for its waves, in
 * blocks of four. The dispatcher waits forever for a group that needs more.
 */
static uint32_t
vgpr_limit(const GCN_CTX *c)
{
    uint32_t threads;

    if (c->Stage != PS4_GCN_STAGE_CS)
        return 256u;
    threads = c->ThreadGroupSize[0] * c->ThreadGroupSize[1] * c->ThreadGroupSize[2];
    return threads <= 256u ? 256u : (256u / ((threads + 255u) / 256u)) & ~3u;
}

static void
touch_vgpr(GCN_CTX *c, uint32_t v)
{
    if (v >= vgpr_limit(c))
    {
        note_over_budget(c);
        ctx_fail(c, "VGPR overflow (v%u >= %u)", v, vgpr_limit(c));
        return;
    }
    if (v > c->MaxVgprUsed)
        c->MaxVgprUsed = v;
}

static void
touch_vgpr_range(GCN_CTX *c, uint32_t base, uint32_t count)
{
    if (count > 0u)
        touch_vgpr(c, base + count - 1u);
}

static void
touch_sgpr(GCN_CTX *c, uint32_t s)
{
    if (s < SGPR_MAX_USER)
    {
        if (s > c->MaxSgprUsed)
            c->MaxSgprUsed = s;
    }
}

static void
touch_sgpr_range(GCN_CTX *c, uint32_t base, uint32_t count)
{
    if (count > 0u && base < SGPR_MAX_USER)
        touch_sgpr(c, base + count - 1u);
}

static uint32_t
emit_dw(GCN_CTX *c, uint32_t dw)
{
    uint32_t pos = c->CodeLen;
    if (c->Failed)
        return pos;
    if (c->CodeLen >= c->CodeCap)
    {
        uint32_t new_cap = c->CodeCap ? c->CodeCap * 2u : 512u;
        uint32_t *new_buf = (uint32_t *)realloc(c->Code, (size_t)new_cap * sizeof(uint32_t));
        if (!new_buf)
        {
            ctx_fail(c, "Out of memory growing GCN code buffer");
            return pos;
        }
        c->Code = new_buf;
        c->CodeCap = new_cap;
    }
    c->Code[c->CodeLen++] = dw;
    return pos;
}

static uint32_t
encode_inline_const(uint32_t val, int *is_inline)
{
    *is_inline = 1;
    if (val <= 64u)
        return 0x80u + val;
    if ((int32_t)val >= -16 && (int32_t)val <= -1)
        return 0xC0u + (uint32_t)(-(int32_t)val);
    switch (val)
    {
        case 0x3F000000u: return GCN_SRC_HALF;
        case 0xBF000000u: return GCN_SRC_NEG_HALF;
        case 0x3F800000u: return GCN_SRC_ONE_F32;
        case 0xBF800000u: return GCN_SRC_NEG_ONE_F32;
        case 0x40000000u: return GCN_SRC_TWO_F32;
        case 0xC0000000u: return GCN_SRC_NEG_TWO_F32;
        case 0x40800000u: return GCN_SRC_FOUR_F32;
        case 0xC0800000u: return GCN_SRC_NEG_FOUR_F32;
        default:
            *is_inline = 0;
            return GCN_SRC_LITERAL;
    }
}

/* ============================================================================
 * Low-Level GCN 1.1 (CIK / Bonaire) Instruction Emitters
 * ============================================================================ */

static void
emit_sop1(GCN_CTX *c, uint32_t op, uint32_t sdst, uint32_t ssrc0)
{
    int is64 = (op == SOP1_MOV_B64 || op == SOP1_NOT_B64 || op == SOP1_WQM_B64 ||
                op == SOP1_GETPC_B64 || op == SOP1_SETPC_B64 ||
                op == SOP1_AND_SAVEEXEC_B64 || op == SOP1_OR_SAVEEXEC_B64);
    if (sdst < SGPR_MAX_USER)
        touch_sgpr_range(c, sdst, is64 ? 2u : 1u);
    if (ssrc0 < SGPR_MAX_USER)
        touch_sgpr_range(c, ssrc0, is64 ? 2u : 1u);
    emit_dw(c, 0xBE800000u | ((sdst & 0x7Fu) << 16) | ((op & 0xFFu) << 8) | (ssrc0 & 0xFFu));
}

static void
emit_sop1_lit(GCN_CTX *c, uint32_t op, uint32_t sdst, uint32_t imm)
{
    int is_inl = 0;
    uint32_t enc = encode_inline_const(imm, &is_inl);
    emit_sop1(c, op, sdst, enc);
    if (!is_inl)
        emit_dw(c, imm);
}

static void
emit_sop2(GCN_CTX *c, uint32_t op, uint32_t sdst, uint32_t ssrc0, uint32_t ssrc1)
{
    int is64 = (op == SOP2_AND_B64 || op == SOP2_OR_B64 ||
                op == SOP2_XOR_B64 || op == SOP2_ANDN2_B64);
    if (sdst < SGPR_MAX_USER)
        touch_sgpr_range(c, sdst, is64 ? 2u : 1u);
    if (ssrc0 < SGPR_MAX_USER)
        touch_sgpr_range(c, ssrc0, is64 ? 2u : 1u);
    if (ssrc1 < SGPR_MAX_USER)
        touch_sgpr_range(c, ssrc1, is64 ? 2u : 1u);
    emit_dw(c, 0x80000000u | ((op & 0x7Fu) << 23) | ((sdst & 0x7Fu) << 16) |
               ((ssrc1 & 0xFFu) << 8) | (ssrc0 & 0xFFu));
}

/* Both ignore EXEC. The lane is a constant below 64. */
static void
emit_readlane(GCN_CTX *c, uint32_t sdst, uint32_t vsrc, uint32_t lane)
{
    touch_sgpr(c, sdst);
    touch_vgpr(c, vsrc);
    emit_dw(c, (VOP2_READLANE_B32 << 25) | (sdst << 17) | ((GCN_SRC_ZERO + lane) << 9) | GCN_VSRC(vsrc));
}

static void
emit_writelane(GCN_CTX *c, uint32_t vdst, uint32_t ssrc, uint32_t lane)
{
    touch_vgpr(c, vdst);
    touch_sgpr(c, ssrc);
    emit_dw(c, (VOP2_WRITELANE_B32 << 25) | (vdst << 17) | ((GCN_SRC_ZERO + lane) << 9) | ssrc);
}

static uint32_t
emit_sopp(GCN_CTX *c, uint32_t op, int16_t simm16)
{
    return emit_dw(c, 0xBF800000u | ((op & 0x7Fu) << 16) | ((uint32_t)(uint16_t)simm16));
}

static void
patch_branch(GCN_CTX *c, uint32_t branch_pos, uint32_t target_pos)
{
    int32_t delta;
    if (c->Failed || branch_pos >= c->CodeLen)
        return;
    delta = (int32_t)target_pos - (int32_t)(branch_pos + 1u);
    if (delta > 32767 && (c->Code[branch_pos] & 0xFFFF0000u) == (0xBF800000u | (SOPP_CBRANCH_EXECZ << 16)))
    {
        /* The skip only saves time: without active lanes the block has no effect. */
        c->Code[branch_pos] = 0xBF800000u | (SOPP_NOP << 16);
        return;
    }
    if (delta < -32768 || delta > 32767)
    {
        ctx_fail(c, "SOPP branch offset out of int16 range (%d)", (int)delta);
        return;
    }
    c->Code[branch_pos] = (c->Code[branch_pos] & 0xFFFF0000u) |
                          ((uint32_t)(uint16_t)(int16_t)delta);
}

/* Repeats a loop while lanes remain, at any distance. */
static void
emit_loop_branch(GCN_CTX *c, uint32_t top)
{
    uint32_t skip, delta;

    if (c->CodeLen - top < 32768u)
    {
        patch_branch(c, emit_sopp(c, SOPP_CBRANCH_EXECNZ, 0), top);
        return;
    }
    skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
    emit_sop1(c, SOP1_GETPC_B64, SGPR_SCRATCH0, 0u); /* The address of the next instruction. */
    delta = (top - c->CodeLen) * 4u;
    emit_sop2(c, SOP2_ADD_U32, SGPR_SCRATCH0, SGPR_SCRATCH0, GCN_SRC_LITERAL);
    emit_dw(c, delta);
    emit_sop2(c, SOP2_ADDC_U32, SGPR_SCRATCH0 + 1u, SGPR_SCRATCH0 + 1u, GCN_SRC_NEG1_INT);
    emit_sop1(c, SOP1_SETPC_B64, 0u, SGPR_SCRATCH0);
    patch_branch(c, skip, c->CodeLen);
}

static void
emit_waitcnt(GCN_CTX *c, uint16_t mask)
{
    emit_sopp(c, SOPP_WAITCNT, (int16_t)mask);
}

static void
emit_smrd(GCN_CTX *c, uint32_t op, uint32_t sdst, uint32_t sbase, uint32_t imm, uint32_t off)
{
    uint32_t dst_cnt = 1u;
    uint32_t base_cnt = (op >= SMRD_BUFFER_LOAD_DWORD) ? 4u : 2u;
    if (op == SMRD_LOAD_DWORDX2 || op == SMRD_BUFFER_LOAD_DWORDX2)
        dst_cnt = 2u;
    else if (op == SMRD_LOAD_DWORDX4 || op == SMRD_BUFFER_LOAD_DWORDX4)
        dst_cnt = 4u;
    else if (op == SMRD_LOAD_DWORDX8)
        dst_cnt = 8u;
    touch_sgpr_range(c, sdst, dst_cnt);
    touch_sgpr_range(c, sbase, base_cnt);
    if (!imm && off < SGPR_MAX_USER)
        touch_sgpr(c, off);
    emit_dw(c, 0xC0000000u | ((op & 0x1Fu) << 22) | ((sdst & 0x7Fu) << 15) |
               (((sbase >> 1) & 0x3Fu) << 9) | ((imm & 1u) << 8) | (off & 0xFFu));
}

static void
emit_vop1(GCN_CTX *c, uint32_t op, uint32_t vdst, uint32_t src0)
{
    touch_vgpr(c, vdst);
    if (src0 >= 256u)
        touch_vgpr(c, src0 - 256u);
    else if (src0 < SGPR_MAX_USER)
        touch_sgpr(c, src0);
    emit_dw(c, 0x7E000000u | ((vdst & 0xFFu) << 17) | ((op & 0xFFu) << 9) | (src0 & 0x1FFu));
}

static void
emit_v_mov_imm(GCN_CTX *c, uint32_t vdst, uint32_t imm)
{
    int is_inl = 0;
    uint32_t enc = encode_inline_const(imm, &is_inl);
    emit_vop1(c, VOP1_MOV_B32, vdst, enc);
    if (!is_inl)
        emit_dw(c, imm);
}

static void
emit_vop2(GCN_CTX *c, uint32_t op, uint32_t vdst, uint32_t src0, uint32_t vsrc1)
{
    touch_vgpr(c, vdst);
    touch_vgpr(c, vsrc1);
    if (src0 >= 256u)
        touch_vgpr(c, src0 - 256u);
    else if (src0 < SGPR_MAX_USER)
        touch_sgpr(c, src0);
    emit_dw(c, ((op & 0x3Fu) << 25) | ((vdst & 0xFFu) << 17) |
               ((vsrc1 & 0xFFu) << 9) | (src0 & 0x1FFu));
}

static void
emit_vop2_imm(GCN_CTX *c, uint32_t op, uint32_t vdst, uint32_t imm, uint32_t vsrc1)
{
    int is_inl = 0;
    uint32_t enc = encode_inline_const(imm, &is_inl);
    emit_vop2(c, op, vdst, enc, vsrc1);
    if (!is_inl)
        emit_dw(c, imm);
}

static void
emit_vop3(GCN_CTX *c, uint32_t op, uint32_t vdst,
          uint32_t src0, uint32_t src1, uint32_t src2,
          uint32_t clamp, uint32_t abs3, uint32_t neg3)
{
    if (op < 0x100u)
    {
        /* VOPC-in-VOP3 writes 64-bit SGPR mask (e.g. vcc) */
        if (vdst < SGPR_MAX_USER)
            touch_sgpr_range(c, vdst, 2u);
    }
    else
    {
        touch_vgpr(c, vdst);
    }
    if (src0 >= 256u) touch_vgpr(c, src0 - 256u); else if (src0 < SGPR_MAX_USER) touch_sgpr(c, src0);
    if (src1 >= 256u) touch_vgpr(c, src1 - 256u); else if (src1 < SGPR_MAX_USER) touch_sgpr(c, src1);
    if (src2 >= 256u) touch_vgpr(c, src2 - 256u); else if (src2 < SGPR_MAX_USER) touch_sgpr(c, src2);

    emit_dw(c, 0xD0000000u | ((op & 0x1FFu) << 17) | ((clamp & 1u) << 11) |
               ((abs3 & 7u) << 8) | (vdst & 0xFFu));
    emit_dw(c, ((neg3 & 7u) << 29) | ((src2 & 0x1FFu) << 18) |
               ((src1 & 0x1FFu) << 9) | (src0 & 0x1FFu));
}

static void
emit_vinterp(GCN_CTX *c, uint32_t op, uint32_t vdst, uint32_t vsrc, uint32_t attr, uint32_t chan)
{
    if (c->PsLanes)
    {
        uint32_t input = c->PsLanes->Input[attr][chan];
        chan ^= (c->PsLanes->Xor[attr] >> (2u * chan)) & 3u;
        if (input)
            attr = input - 1u;
    }
    touch_vgpr(c, vdst);
    if (op != VINTRP_MOV_F32)
        touch_vgpr(c, vsrc);
    emit_dw(c, 0xC8000000u | ((vdst & 0xFFu) << 18) | ((op & 3u) << 16) |
               ((attr & 0x3Fu) << 10) | ((chan & 3u) << 8) | (vsrc & 0xFFu));
}

static void
emit_mubuf_flags(GCN_CTX *c, uint32_t op, uint32_t vdata, uint32_t vaddr,
                 uint32_t srsrc, uint32_t soffset, uint32_t offen, uint32_t idxen,
                 uint32_t glc, uint32_t slc, uint32_t imm_off, uint32_t vdata_cnt)
{
    touch_vgpr_range(c, vdata, vdata_cnt);
    if (offen || idxen)
        touch_vgpr_range(c, vaddr, offen && idxen ? 2u : 1u);
    touch_sgpr_range(c, srsrc, 4u);
    if (soffset < SGPR_MAX_USER)
        touch_sgpr(c, soffset);
    emit_dw(c, 0xE0000000u | ((op & 0x7Fu) << 18) | ((glc & 1u) << 14) |
               ((idxen & 1u) << 13) | ((offen & 1u) << 12) | (imm_off & 0xFFFu));
    emit_dw(c, ((soffset & 0xFFu) << 24) | (((srsrc >> 2) & 0x1Fu) << 16) |
               ((slc & 1u) << 22) |
               ((vdata & 0xFFu) << 8) | (vaddr & 0xFFu));
}

static void
emit_mubuf_ex(GCN_CTX *c, uint32_t op, uint32_t vdata, uint32_t vaddr,
              uint32_t srsrc, uint32_t soffset, uint32_t offen, uint32_t idxen,
              uint32_t glc, uint32_t imm_off, uint32_t vdata_cnt)
{
    emit_mubuf_flags(c, op, vdata, vaddr, srsrc, soffset, offen, idxen, glc, 0u, imm_off, vdata_cnt);
}

static void
emit_mubuf(GCN_CTX *c, uint32_t op, uint32_t vdata, uint32_t vaddr,
           uint32_t srsrc, uint32_t soffset, uint32_t offen, uint32_t imm_off)
{
    uint32_t cnt = 1u;
    if (op == MUBUF_LOAD_DWORDX2 || op == MUBUF_STORE_DWORDX2) cnt = 2u;
    else if (op == MUBUF_LOAD_DWORDX3 || op == MUBUF_STORE_DWORDX3) cnt = 3u;
    else if (op == MUBUF_LOAD_DWORDX4 || op == MUBUF_STORE_DWORDX4 ||
             op == MUBUF_LOAD_FORMAT_XYZW || op == MUBUF_STORE_FORMAT_XYZW) cnt = 4u;
    emit_mubuf_ex(c, op, vdata, vaddr, srsrc, soffset, offen, 0u, 0u, imm_off, cnt);
}

static void
emit_mimg_ex(GCN_CTX *c, uint32_t op, uint32_t vdata, uint32_t vaddr,
             uint32_t srsrc, uint32_t ssamp, uint32_t dmask,
             uint32_t unrm, uint32_t da, uint32_t glc,
             uint32_t vdata_cnt, uint32_t vaddr_cnt)
{
    touch_vgpr_range(c, vdata, vdata_cnt);
    touch_vgpr_range(c, vaddr, vaddr_cnt);
    touch_sgpr_range(c, srsrc, 8u);
    if (op >= MIMG_SAMPLE)
        touch_sgpr_range(c, ssamp, 4u);
    emit_dw(c, 0xF0000000u | ((op & 0x7Fu) << 18) | ((da & 1u) << 14) |
               ((glc & 1u) << 13) | ((unrm & 1u) << 12) | ((dmask & 0xFu) << 8));
    emit_dw(c, (((ssamp >> 2) & 0x1Fu) << 21) | (((srsrc >> 2) & 0x1Fu) << 16) |
               ((vdata & 0xFFu) << 8) | (vaddr & 0xFFu));
}

static void
emit_mimg(GCN_CTX *c, uint32_t op, uint32_t vdata, uint32_t vaddr,
          uint32_t srsrc, uint32_t ssamp, uint32_t dmask,
          uint32_t unrm, uint32_t da, uint32_t vdata_cnt, uint32_t vaddr_cnt)
{
    emit_mimg_ex(c, op, vdata, vaddr, srsrc, ssamp, dmask, unrm, da, 0u, vdata_cnt, vaddr_cnt);
}

static void
emit_ds(GCN_CTX *c, uint32_t op, uint32_t vdst, uint32_t vaddr,
        uint32_t vdata0, uint32_t vdata1, uint16_t offset,
        int has_dst, int has_d0, int has_d1)
{
    touch_vgpr(c, vaddr);
    if (has_dst) touch_vgpr(c, vdst);
    if (has_d0)  touch_vgpr(c, vdata0);
    if (has_d1)  touch_vgpr(c, vdata1);
    emit_dw(c, 0xD8000000u | ((op & 0xFFu) << 18) | (uint32_t)offset);
    emit_dw(c, ((has_dst ? (vdst & 0xFFu) : 0u) << 24) |
               ((has_d1 ? (vdata1 & 0xFFu) : 0u) << 16) |
               ((has_d0 ? (vdata0 & 0xFFu) : 0u) << 8) |
               (vaddr & 0xFFu));
}

static void
emit_ds_swizzle(GCN_CTX *c, uint32_t vdst, uint32_t vsrc, uint16_t swizzle_off)
{
    touch_vgpr(c, vdst);
    touch_vgpr(c, vsrc);
    emit_dw(c, 0xD8D40000u | (uint32_t)swizzle_off);
    emit_dw(c, ((vdst & 0xFFu) << 24) | (vsrc & 0xFFu));
}

static void
emit_exp(GCN_CTX *c, uint32_t target, uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3,
         uint32_t en, uint32_t done, uint32_t vm)
{
    if (en & 1u) touch_vgpr(c, v0);
    if (en & 2u) touch_vgpr(c, v1);
    if (en & 4u) touch_vgpr(c, v2);
    if (en & 8u) touch_vgpr(c, v3);
    emit_dw(c, 0xF8000000u | ((vm & 1u) << 12) | ((done & 1u) << 11) |
               ((target & 0x3Fu) << 4) | (en & 0xFu));
    emit_dw(c, ((v3 & 0xFFu) << 24) | ((v2 & 0xFFu) << 16) |
               ((v1 & 0xFFu) << 8) | (v0 & 0xFFu));
}

static void
emit_packed_color(GCN_CTX *c, uint32_t target, uint32_t vb, uint32_t done, uint32_t pack)
{
    emit_vop3(c, pack, vb, GCN_VSRC(vb), GCN_VSRC(vb + 1u), 0u, 0u, 0u, 0u);
    emit_vop3(c, pack, vb + 1u, GCN_VSRC(vb + 2u), GCN_VSRC(vb + 3u), 0u, 0u, 0u, 0u);
    emit_dw(c, 0xF8000000u | (1u << 12) | (done << 11) | (1u << 10) | (target << 4) | 0xFu);
    emit_dw(c, ((vb + 1u) << 8) | vb);
}

static uint32_t
integer_export_mode(uint64_t options, uint32_t slot)
{
    return (uint32_t)(options >> (PS4_GCN_COMPILE_INTEGER_SHIFT + 3u * slot)) & 7u;
}

static void
emit_integer_color(GCN_CTX *c, uint32_t target, uint32_t vb, uint32_t done, uint32_t mode)
{
    int is_signed = mode == PS4_GCN_EXPORT_S8 || mode == PS4_GCN_EXPORT_S16;
    uint32_t ch;

    /* CIK's packed export saturates to 16 bits, not to smaller CB channels. */
    if (mode == PS4_GCN_EXPORT_S8 || mode == PS4_GCN_EXPORT_U8 || mode == PS4_GCN_EXPORT_U10A2)
    {
        for (ch = 0u; ch < 4u; ++ch)
        {
            uint32_t v = vb + ch;
            uint32_t hi = is_signed ? 127u : mode == PS4_GCN_EXPORT_U8 ? 255u : ch == 3u ? 3u : 1023u;
            emit_vop2_imm(c, is_signed ? VOP2_MIN_I32 : VOP2_MIN_U32, v, hi, v);
            if (is_signed)
                emit_vop2_imm(c, VOP2_MAX_I32, v, (uint32_t)-128, v);
        }
    }
    emit_packed_color(c, target, vb, done, is_signed ? VOP3_CVT_PK_I16_I32 : VOP3_CVT_PK_U16_U32);
}

static void
emit_sat_inplace(GCN_CTX *c, uint32_t v)
{
    /* v_max_f32_e64 v, v, v clamp: clamps to [0.0, 1.0] and flushes NaN to 0.0 */
    emit_vop3(c, VOP3_MAX_F32, v, GCN_VSRC(v), GCN_VSRC(v), 0u, 1u, 0u, 0u);
}

static void
emit_apply_modifiers(GCN_CTX *c, uint32_t v, int has_abs, int has_neg)
{
    if (has_abs && has_neg)
        emit_vop2_imm(c, VOP2_OR_B32, v, 0x80000000u, v);
    else if (has_abs)
        emit_vop2_imm(c, VOP2_AND_B32, v, 0x7FFFFFFFu, v);
    else if (has_neg)
        emit_vop2_imm(c, VOP2_XOR_B32, v, 0x80000000u, v);
}

/* ============================================================================
 * DXBC Container & Signature Parser
 * ============================================================================ */

static uint32_t
read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int
ascii_ieq(const char *a, const char *b)
{
    while (*a && *b)
    {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 'a' + 'A');
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 'a' + 'A');
        if (ca != cb)
            return 0;
    }
    return (*a == '\0' && *b == '\0');
}

static uint32_t
sysval_from_semantic(const char *name, uint32_t sig_sysval)
{
    if (sig_sysval != 0u)
        return sig_sysval;
    if (!name)
        return PS4_SV_UNDEFINED;
    if (ascii_ieq(name, "SV_POSITION") || ascii_ieq(name, "POSITIONT"))
        return PS4_SV_POSITION;
    if (ascii_ieq(name, "SV_VERTEXID"))
        return PS4_SV_VERTEX_ID;
    if (ascii_ieq(name, "SV_INSTANCEID"))
        return PS4_SV_INSTANCE_ID;
    if (ascii_ieq(name, "SV_PRIMITIVEID"))
        return PS4_SV_PRIMITIVE_ID;
    if (ascii_ieq(name, "SV_ISFRONTFACE"))
        return PS4_SV_IS_FRONT_FACE;
    if (ascii_ieq(name, "SV_SAMPLEINDEX"))
        return PS4_SV_SAMPLE_INDEX;
    if (ascii_ieq(name, "SV_TARGET"))
        return PS4_SV_TARGET;
    return PS4_SV_UNDEFINED;
}

int
Ps4GcnReadLinkageSignature(const uint8_t *Chunk, uint32_t Size, uint32_t Tag,
                          PS4_GCN_STAGE Stage, PS4_GCN_LINKAGE_SIGNATURE *Out)
{
    uint32_t Count, Start, Stride, End, i;
    uint32_t StreamBytes = Tag == FOURCC_OSG5 || Tag == FOURCC_ISG1 || Tag == FOURCC_OSG1 ? 4u : 0u;

    Out->Valid = Out->Count = 0u;
    if (!Chunk || Size < 8u ||
        (Stage == PS4_GCN_STAGE_VS ? Tag != FOURCC_OSGN && Tag != FOURCC_OSG5 && Tag != FOURCC_OSG1 :
         Stage != PS4_GCN_STAGE_PS || (Tag != FOURCC_ISGN && Tag != FOURCC_ISG1)))
        return -1;
    Count = read_u32_le(Chunk);
    Start = read_u32_le(Chunk + 4u);
    Stride = 24u + StreamBytes + (Tag == FOURCC_ISG1 || Tag == FOURCC_OSG1 ? 4u : 0u);
    if (Start < 8u || Start > Size || Count > PS4_GCN_MAX_SIG_ENTRIES ||
        Count > (Size - Start) / Stride)
        return -1;
    End = Start + Count * Stride;
    for (i = 0u; i < Count; ++i)
    {
        const uint8_t *Record = Chunk + Start + i * Stride;
        const uint8_t *Fields = Record + StreamBytes;
        uint32_t NameOffset = read_u32_le(Fields);
        const char *Name, *Nul;
        uint32_t Register = read_u32_le(Fields + 16u);
        uint32_t Mask = Fields[20] & 15u;
        PS4_GCN_LINKAGE_ENTRY *Entry;

        if ((StreamBytes && read_u32_le(Record)) || NameOffset < End || NameOffset >= Size)
            return -1;
        Name = (const char *)(Chunk + NameOffset);
        Nul = (const char *)memchr(Name, 0, Size - NameOffset);
        if (!Nul || Nul == Name)
            return -1;
        if (sysval_from_semantic(Name, read_u32_le(Fields + 8u)) != PS4_SV_UNDEFINED)
            continue;
        if (Register >= MAX_IO_REGS || !Mask || (size_t)(Nul - Name) >= PS4_GCN_LINKAGE_NAME_BYTES)
            return -1;
        Entry = &Out->Entries[Out->Count++];
        Entry->Register = Register;
        Entry->Index = read_u32_le(Fields + 4u);
        Entry->Mask = Mask;
        Entry->ComponentType = read_u32_le(Fields + 12u);
        memcpy(Entry->Name, Name, (size_t)(Nul - Name) + 1u);
    }
    Out->Valid = 1u;
    return 0;
}

int
Ps4GcnReadDxbcLinkageSignature(const uint8_t *Dxbc, uint32_t Size,
                               PS4_GCN_STAGE Stage,
                               PS4_GCN_LINKAGE_SIGNATURE *Out)
{
    uint32_t ChunkCount, ChunkTableEnd, ContainerSize, Index;

    Out->Valid = Out->Count = 0u;
    if (Dxbc == NULL || Size < 36u || read_u32_le(Dxbc) != FOURCC_DXBC)
        return -1;
    ContainerSize = read_u32_le(Dxbc + 24u);
    ChunkCount = read_u32_le(Dxbc + 28u);
    if (ContainerSize < 36u || ContainerSize > Size ||
        ChunkCount > (ContainerSize - 32u) / 4u)
        return -1;
    ChunkTableEnd = 32u + ChunkCount * 4u;
    for (Index = 0; Index < ChunkCount; ++Index)
    {
        uint32_t ChunkOffset = read_u32_le(Dxbc + 32u + Index * 4u);
        uint32_t ChunkSize, Tag;

        if (ChunkOffset < ChunkTableEnd || ChunkOffset > ContainerSize - 8u)
            return -1;
        Tag = read_u32_le(Dxbc + ChunkOffset);
        ChunkSize = read_u32_le(Dxbc + ChunkOffset + 4u);
        if (ChunkSize > ContainerSize - ChunkOffset - 8u)
            return -1;
        if (Stage == PS4_GCN_STAGE_VS ?
            Tag != FOURCC_OSGN && Tag != FOURCC_OSG5 && Tag != FOURCC_OSG1 :
            Stage != PS4_GCN_STAGE_PS || (Tag != FOURCC_ISGN && Tag != FOURCC_ISG1))
            continue;
        if (!Ps4GcnReadLinkageSignature(
                Dxbc + ChunkOffset + 8u, ChunkSize, Tag, Stage, Out))
            return 0;
    }
    Out->Valid = Out->Count = 0u;
    return -1;
}

static const PS4_GCN_LINKAGE_ENTRY *
find_linkage_output(const PS4_GCN_LINKAGE_SIGNATURE *Vs, const PS4_GCN_LINKAGE_ENTRY *Input)
{
    const PS4_GCN_LINKAGE_ENTRY *Output = NULL;
    uint32_t i;

    for (i = 0u; i < Vs->Count; ++i)
    {
        const PS4_GCN_LINKAGE_ENTRY *Candidate = &Vs->Entries[i];

        if (Input->Index == Candidate->Index && ascii_ieq(Input->Name, Candidate->Name))
        {
            if (Output)
                return NULL;
            Output = Candidate;
        }
    }
    return Output;
}

PS4_GCN_COMPONENT_LINKAGE_RESULT
Ps4GcnPlanComponentLinkage(const PS4_GCN_LINKAGE_SIGNATURE *Vs,
                           const PS4_GCN_LINKAGE_SIGNATURE *Ps, uint32_t PsRegister,
                           PS4_GCN_COMPONENT_LINKAGE *Out)
{
    PS4_GCN_COMPONENT_LINKAGE Plan = {0u, {0xffu, 0xffu, 0xffu, 0xffu}, {0xffu, 0xffu, 0xffu, 0xffu}};
    uint8_t VsMasks[MAX_IO_REGS] = {0};
    uint32_t i, FirstRegister = MAX_IO_REGS;
    int Remap = 0;

    if (!Vs->Valid || !Ps->Valid)
        return PS4_GCN_COMPONENT_LINKAGE_LEGACY;
    for (i = 0u; i < Ps->Count; ++i)
    {
        const PS4_GCN_LINKAGE_ENTRY *Input = &Ps->Entries[i];
        const PS4_GCN_LINKAGE_ENTRY *Output;
        uint32_t Dst, Src = 0u;

        if (Input->Register != PsRegister)
            continue;
        Output = find_linkage_output(Vs, Input);
        if (!Output || Input->ComponentType < 1u || Input->ComponentType > 3u ||
            Output->ComponentType != Input->ComponentType || Output->Register >= MAX_IO_REGS ||
            (Plan.PsMask & Input->Mask) || (VsMasks[Output->Register] & Output->Mask))
            return PS4_GCN_COMPONENT_LINKAGE_DEFAULT;
        if (FirstRegister == MAX_IO_REGS)
            FirstRegister = Output->Register;
        Remap |= Output->Register != FirstRegister;

        /* Match ordinal components of this semantic, not physical register lanes. */
        for (Dst = 0u; Dst < 4u; ++Dst)
        {
            if (!(Input->Mask & (1u << Dst)))
                continue;
            while (Src < 4u && !(Output->Mask & (1u << Src)))
                ++Src;
            if (Src == 4u)
                return PS4_GCN_COMPONENT_LINKAGE_DEFAULT;
            Plan.SourceRegister[Dst] = (uint8_t)Output->Register;
            Plan.SourceLane[Dst] = (uint8_t)Src;
            Remap |= Dst != Src;
            ++Src;
        }
        Plan.PsMask |= Input->Mask;
        VsMasks[Output->Register] |= (uint8_t)Output->Mask;
    }
    if (!Plan.PsMask)
        return PS4_GCN_COMPONENT_LINKAGE_LEGACY;
    *Out = Plan;
    return Remap ? PS4_GCN_COMPONENT_LINKAGE_REMAP : PS4_GCN_COMPONENT_LINKAGE_DIRECT;
}

uint8_t
Ps4GcnPackComponentLinkage(const PS4_GCN_COMPONENT_LINKAGE *Plan)
{
    uint32_t ch, packed = 0u;
    for (ch = 0u; ch < 4u; ++ch)
        if (Plan->PsMask & (1u << ch))
            packed |= (Plan->SourceLane[ch] ^ ch) << (2u * ch);
    return (uint8_t)packed;
}

static void
parse_dxbc_sig_chunk(const uint8_t *chunk, uint32_t chunk_size, uint32_t tag,
                     PS4_GCN_SIG_ENTRY *out_entries, uint32_t *out_count)
{
    uint32_t count, hdr_size, stride, pos, i;
    int has_stream = (tag == FOURCC_OSG5 || tag == FOURCC_ISG1 || tag == FOURCC_OSG1);
    int has_minprec = (tag == FOURCC_ISG1 || tag == FOURCC_OSG1);

    *out_count = 0u;
    if (chunk_size < 8u)
        return;

    count = read_u32_le(chunk);
    hdr_size = read_u32_le(chunk + 4u);
    if (hdr_size < 8u || hdr_size > chunk_size)
        return;

    stride = 24u + (has_stream ? 4u : 0u) + (has_minprec ? 4u : 0u);
    pos = hdr_size;
    for (i = 0u; i < count && *out_count < PS4_GCN_MAX_SIG_ENTRIES; ++i)
    {
        uint32_t name_off, sem_idx, sysval, reg_idx, mask_rw;
        const char *name = NULL;
        PS4_GCN_SIG_ENTRY *e;

        if (pos + stride > chunk_size)
            break;

        if (has_stream)
            pos += 4u;
        name_off = read_u32_le(chunk + pos + 0u);
        sem_idx  = read_u32_le(chunk + pos + 4u);
        sysval   = read_u32_le(chunk + pos + 8u);
        /* +12: component_type */
        reg_idx  = read_u32_le(chunk + pos + 16u);
        mask_rw  = read_u32_le(chunk + pos + 20u);
        pos += 24u + (has_minprec ? 4u : 0u);

        if (name_off < chunk_size)
        {
            uint32_t k;
            for (k = name_off; k < chunk_size; ++k)
            {
                if (chunk[k] == 0u)
                {
                    name = (const char *)(chunk + name_off);
                    break;
                }
            }
        }

        e = &out_entries[(*out_count)++];
        e->SystemValue       = sysval_from_semantic(name, sysval);
        e->Register          = reg_idx;
        e->Mask              = mask_rw & 0xFu;
        e->SemanticIndex     = sem_idx;
        e->InterpolationMode = 0u;
    }
}

static int
extract_dxbc_streams(const uint32_t *pCode, uint32_t CodeDwords,
                     const uint32_t **out_tokens, uint32_t *out_token_dwords,
                     PS4_GCN_SIG_ENTRY *isgn, uint32_t *isgn_count,
                     PS4_GCN_SIG_ENTRY *osgn, uint32_t *osgn_count,
                     GCN_CTX *c)
{
    *isgn_count = 0u;
    *osgn_count = 0u;

    if (!pCode)
    {
        ctx_fail(c, "NULL shader bytecode pointer");
        return -1;
    }

    if (pCode[0] == FOURCC_DXBC)
    {
        const uint8_t *base = (const uint8_t *)pCode;
        uint32_t byte_len, total_size, chunk_count, i;
        const uint32_t *shdr = NULL;
        uint32_t shdr_dwords = 0u;

        if (CodeDwords < 8u)
        {
            ctx_fail(c, "DXBC container too small (%u dwords)", CodeDwords);
            return -1;
        }
        byte_len = CodeDwords * 4u;
        total_size = read_u32_le(base + 24u);
        if (total_size > byte_len)
        {
            ctx_fail(c, "DXBC container truncated (%u > %u bytes)", total_size, byte_len);
            return -1;
        }
        chunk_count = read_u32_le(base + 28u);
        if (32u + chunk_count * 4u > byte_len)
        {
            ctx_fail(c, "DXBC chunk table out of bounds (%u chunks)", chunk_count);
            return -1;
        }
        for (i = 0u; i < chunk_count; ++i)
        {
            uint32_t coff = read_u32_le(base + 32u + i * 4u);
            uint32_t tag, csize;
            if (coff + 8u > byte_len)
                continue;
            tag = read_u32_le(base + coff);
            csize = read_u32_le(base + coff + 4u);
            if (coff + 8u + csize > byte_len)
                continue;
            if ((tag == FOURCC_SHDR || tag == FOURCC_SHEX) && csize >= 8u && ((coff + 8u) & 3u) == 0u)
            {
                shdr = (const uint32_t *)(base + coff + 8u);
                shdr_dwords = csize / 4u;
            }
            else if (tag == FOURCC_ISGN || tag == FOURCC_ISG1)
            {
                parse_dxbc_sig_chunk(base + coff + 8u, csize, tag, isgn, isgn_count);
            }
            else if (tag == FOURCC_OSGN || tag == FOURCC_OSG1 || tag == FOURCC_OSG5)
            {
                parse_dxbc_sig_chunk(base + coff + 8u, csize, tag, osgn, osgn_count);
            }
        }
        if (!shdr || shdr_dwords < 2u)
        {
            ctx_fail(c, "DXBC container has no SHDR/SHEX chunk");
            return -1;
        }
        *out_tokens = shdr;
        *out_token_dwords = shdr_dwords;
        return 0;
    }

    /* Raw SHDR/SHEX token stream */
    if (CodeDwords != 0u && CodeDwords < 2u)
    {
        ctx_fail(c, "Raw SHDR/SHEX stream too small (%u dwords)", CodeDwords);
        return -1;
    }
    *out_tokens = pCode;
    *out_token_dwords = (CodeDwords != 0u) ? CodeDwords : pCode[1];
    if (*out_token_dwords < 2u)
    {
        ctx_fail(c, "Invalid SHDR/SHEX dword count (%u)", *out_token_dwords);
        return -1;
    }
    return 0;
}

int
Ps4GcnBuildSoLayout(const PS4_GCN_SO_ENTRY *Entries, uint32_t Count, PS4_GCN_SO_LAYOUT *Out)
{
    PS4_GCN_SO_LAYOUT Layout = {0};
    uint32_t StreamDwords[PS4_GCN_SO_STREAMS] = {0};
    uint32_t i;

    if (!Out || Count > PS4_GCN_SO_MAX_ENTRIES || (Count && !Entries))
        return -1;

    for (i = 0; i < Count; ++i)
    {
        const PS4_GCN_SO_ENTRY *Entry = &Entries[i];
        uint32_t Slot = Entry->OutputSlot, Stream = Entry->Stream;
        uint32_t Mask = Entry->RegisterMask, Run = Mask, Width = 0;

        if (Slot >= PS4_GCN_SO_SLOTS || Stream >= PS4_GCN_SO_STREAMS || !Mask || (Mask & ~0xfu) ||
            (Layout.SlotDwords[Slot] && Layout.SlotStreams[Slot] != Stream))
            return -1;

        while (!(Run & 1u))
            Run >>= 1;
        if ((Run & (Run + 1u)) || (Entry->Register == PS4_GCN_SO_GAP_REGISTER && Run != Mask))
            return -1;
        for (; Run; Run >>= 1)
            ++Width;
        if (Width > PS4_GCN_SO_STREAM_DWORDS - StreamDwords[Stream])
            return -1;

        Layout.EntryOffsets[i] = Layout.SlotDwords[Slot];
        Layout.SlotStreams[Slot] = (uint8_t)Stream;
        Layout.SlotDwords[Slot] += (uint16_t)Width;
        StreamDwords[Stream] += Width;
    }

    *Out = Layout;
    return 0;
}

int
Ps4GcnPlanSoTarget(uint32_t BufferBytes, uint32_t ByteOffset, PS4_GCN_SO_TARGET *Out)
{
    PS4_GCN_SO_TARGET Target = {PS4_GCN_SO_UNBOUND, 0, 0};

    if (!Out)
        return -1;
    if (BufferBytes)
    {
        if (ByteOffset != UINT32_MAX && ((ByteOffset & 3u) || ByteOffset > BufferBytes))
            return -1;
        Target.SizeDwords = BufferBytes / 4u;
        if (ByteOffset == UINT32_MAX)
            Target.Mode = PS4_GCN_SO_APPEND;
        else
        {
            Target.Mode = PS4_GCN_SO_EXPLICIT;
            Target.StartDwords = ByteOffset / 4u;
        }
    }
    *Out = Target;
    return 0;
}

int
Ps4GcnBuildSoSlot0Decl(const PS4_GCN_SO_ENTRY *Entries, uint32_t Count, uint32_t StrideBytes,
                      PS4_GCN_SO_SLOT0_DECL *Out)
{
    PS4_GCN_SO_SLOT0_DECL Decl = {0};
    PS4_GCN_SO_LAYOUT Layout;
    uint8_t Seen[MAX_IO_REGS] = {0};
    uint32_t i;

    if (!Out || !Count || Count > PS4_GCN_SO_STREAM_DWORDS || !StrideBytes ||
        (StrideBytes & 3u) || StrideBytes > 2048u ||
        Ps4GcnBuildSoLayout(Entries, Count, &Layout) != 0 || StrideBytes < Layout.SlotDwords[0] * 4u)
        return -1;
    for (i = 0; i < Count; ++i)
    {
        const PS4_GCN_SO_ENTRY *Entry = &Entries[i];
        uint32_t Reg = Entry->Register, Mask = Entry->RegisterMask;
        uint16_t Offset = Layout.EntryOffsets[i];
        uint32_t Component;

        if (Entry->Stream || Entry->OutputSlot)
            return -1;
        if (Reg == PS4_GCN_SO_GAP_REGISTER)
            continue;
        if (Reg >= MAX_IO_REGS || (Seen[Reg] & Mask))
            return -1;
        Seen[Reg] |= (uint8_t)Mask;
        for (Component = 0; Component < 4u; ++Component)
            if (Mask & (1u << Component))
            {
                PS4_GCN_SO_COMPONENT *Store = &Decl.Components[Decl.ComponentCount++];
                Store->Register = (uint8_t)Reg;
                Store->Component = (uint8_t)Component;
                Store->OffsetDwords = Offset++;
            }
    }
    if (!Decl.ComponentCount)
        return -1;
    Decl.StrideBytes = (uint16_t)StrideBytes;
    Decl.FootprintDwords = Layout.SlotDwords[0];
    *Out = Decl;
    return 0;
}

int
Ps4GcnBuildSoDecl(const PS4_GCN_SO_ENTRY *Entries, uint32_t Count,
                  const uint32_t *StrideBytes, uint32_t StrideCount, PS4_GCN_SO_DECL *Out)
{
    PS4_GCN_SO_DECL Decl = {0};
    PS4_GCN_SO_LAYOUT Layout;
    uint8_t Seen[PS4_GCN_SO_SLOTS][MAX_IO_REGS] = {{0}};
    uint32_t i, slot;

    if (!Out || !Entries || !Count || Count > PS4_GCN_SO_MAX_ENTRIES ||
        !StrideBytes || StrideCount > PS4_GCN_SO_SLOTS ||
        Ps4GcnBuildSoLayout(Entries, Count, &Layout) != 0)
        return -1;
    for (slot = 0u; slot < PS4_GCN_SO_SLOTS; ++slot)
    {
        uint32_t Stride = slot < StrideCount ? StrideBytes[slot] : 0u;
        if (Layout.SlotDwords[slot])
        {
            if (!Stride || (Stride & 3u) || Stride > 2048u ||
                Stride < Layout.SlotDwords[slot] * 4u)
                return -1;
        }
        else
            Stride = 0u; /* No component uses the slot, so nothing reads its stride. */
        Decl.StrideBytes[slot] = (uint16_t)Stride;
        Decl.FootprintDwords[slot] = Layout.SlotDwords[slot];
        Decl.SlotStreams[slot] = Layout.SlotStreams[slot];
    }
    for (i = 0u; i < Count; ++i)
    {
        const PS4_GCN_SO_ENTRY *Entry = &Entries[i];
        uint32_t Reg = Entry->Register, Mask = Entry->RegisterMask;
        uint16_t Offset = Layout.EntryOffsets[i];
        uint32_t Component;

        if (Reg == PS4_GCN_SO_GAP_REGISTER)
            continue;
        if (Reg >= MAX_IO_REGS || (Seen[Entry->OutputSlot][Reg] & Mask))
            return -1;
        Seen[Entry->OutputSlot][Reg] |= (uint8_t)Mask;
        for (Component = 0u; Component < 4u; ++Component)
            if (Mask & (1u << Component))
            {
                PS4_GCN_SO_COMPONENT *Store = &Decl.Components[Decl.ComponentCount++];
                Store->Register = (uint8_t)Reg;
                Store->Component = (uint8_t)Component;
                Store->OutputSlot = (uint8_t)Entry->OutputSlot;
                Store->Stream = (uint8_t)Entry->Stream;
                Store->OffsetDwords = Offset++;
            }
    }
    if (!Decl.ComponentCount)
        return -1;
    *Out = Decl;
    return 0;
}

int
Ps4GcnReadAdvancedStageInfo(const uint32_t *Tokens, uint32_t Dwords, PS4_GCN_ADVANCED_STAGE_INFO *Out)
{
    enum { Gs = 2, Hs = 3, Ds = 4 };
    enum { InputRegister = 1, OutputRegister = 2, PrimitiveIdRegister = 11,
           InputControlPointRegister = 25, OutputControlPointRegister = 26, PatchConstantRegister = 27 };
    PS4_GCN_ADVANCED_STAGE_INFO Info = {0};
    uint32_t Pos, End, Version;
    int StreamTopology = 0;
    int InPointPhase = 0, InPatchPhase = 0, HasInputControlPointCount = 0, HasControlPointInput = 0;

    if (!Out || !Tokens || Dwords < 2u)
        return -1;
    End = Tokens[1];
    Info.ShaderType = Tokens[0] >> 16;
    Version = Tokens[0] & 0xffffu;
    if (End < 2u || End > Dwords || Info.ShaderType < Gs || Info.ShaderType > Ds ||
        (Version != 0x50u && (Info.ShaderType != Gs || (Version != 0x40u && Version != 0x41u))))
        return -1;

    for (Pos = 2u; Pos < End;)
    {
        uint32_t Token = Tokens[Pos];
        uint32_t Opcode = Token & 0x7ffu;
        uint32_t Length = (Token >> 24) & 0x7fu;
        uint32_t Value = (Token >> 11) & 0xffu;
        uint32_t *Field = NULL;

        if (!Length)
        {
            if (Opcode != SM4_OP_SHADER_DATA || End - Pos < 2u || Tokens[Pos + 1u] < 2u)
                return -1;
            Length = Tokens[Pos + 1u];
        }
        if (Length > End - Pos)
            return -1;
        switch (Opcode)
        {
            case SM4_OP_DCL_INPUT_PRIMITIVE:
                if (Info.ShaderType != Gs || !(Value == 1u || Value == 2u || Value == 3u || Value == 6u || Value == 7u))
                    return -1;
                Field = &Info.GsInputPrimitive;
                break;
            case SM4_OP_DCL_OUTPUT_TOPOLOGY:
                if (Info.ShaderType != Gs || !(Value == 1u || Value == 3u || Value == 5u))
                    return -1;
                /* Each stream may repeat the topology that all of them share. */
                if (StreamTopology && Info.GsOutputTopology == Value &&
                    Length == 1u && !(Token & 0x80000000u))
                {
                    StreamTopology = 0;
                    break;
                }
                StreamTopology = 0;
                Field = &Info.GsOutputTopology;
                break;
            case SM4_OP_DCL_VERTICES_OUT:
            case SM5_OP_DCL_GS_INSTANCES:
                if (Info.ShaderType != Gs || Length != 2u || (Token & 0x80000000u))
                    return -1;
                Value = Tokens[Pos + 1u];
                Field = Opcode == SM4_OP_DCL_VERTICES_OUT ? &Info.GsMaxVertices : &Info.GsInstances;
                if (*Field || !Value || Value > (Opcode == SM4_OP_DCL_VERTICES_OUT ? 1024u : 32u))
                    return -1;
                *Field = Value;
                Field = NULL;
                break;
            case SM5_OP_DCL_STREAM:
                /* DCL_STREAM has one immediate register index. */
                if (Info.ShaderType != Gs || Version != 0x50u || Length != 3u || (Token & 0x80000000u) ||
                    (Tokens[Pos + 1u] & 0xfffff000u) != 0x00110000u ||
                    Tokens[Pos + 2u] >= PS4_GCN_SO_STREAMS ||
                    (Info.GsStreamMask & (1u << Tokens[Pos + 2u])))
                    return -1;
                Info.GsStreamMask |= 1u << Tokens[Pos + 2u];
                StreamTopology = 1;
                break;
            case SM5_OP_DCL_INPUT_CONTROL_POINTS:
                if (Info.ShaderType == Gs || HasInputControlPointCount || Value > 32u ||
                    (!Value && Info.ShaderType != Ds))
                    return -1;
                HasInputControlPointCount = 1;
                Field = &Info.InputControlPoints;
                break;
            case SM5_OP_DCL_OUTPUT_CONTROL_POINTS:
                if (Info.ShaderType != Hs || !Value || Value > 32u)
                    return -1;
                Field = &Info.OutputControlPoints;
                break;
            case SM5_OP_DCL_TESS_DOMAIN:
                if (Info.ShaderType == Gs || !Value || Value > 3u)
                    return -1;
                Field = &Info.TessDomain;
                break;
            case SM5_OP_DCL_TESS_PARTITIONING:
            case SM5_OP_DCL_TESS_OUTPUT_PRIMITIVE:
                if (Info.ShaderType != Hs || !Value || Value > 4u)
                    return -1;
                Field = Opcode == SM5_OP_DCL_TESS_PARTITIONING ? &Info.TessPartitioning : &Info.TessOutputPrimitive;
                break;
            case SM5_OP_HS_CONTROL_POINT_PHASE:
            case SM5_OP_HS_FORK_PHASE:
            case SM5_OP_HS_JOIN_PHASE:
                if (Info.ShaderType == Hs)
                {
                    if (Length != 1u || (Token & 0x80000000u))
                        return -1;
                    InPointPhase = Opcode == SM5_OP_HS_CONTROL_POINT_PHASE;
                    if (InPointPhase && (Info.HasControlPointPhase || InPatchPhase))
                        return -1;
                    InPatchPhase = !InPointPhase;
                    Info.HasControlPointPhase |= (uint32_t)InPointPhase;
                }
                break;
            case SM4_OP_DCL_OUTPUT:
            case SM4_OP_DCL_OUTPUT_SGV:
            case SM4_OP_DCL_OUTPUT_SIV:
            case SM4_OP_DCL_INPUT:
            case SM4_OP_DCL_INPUT_SGV:
            case SM4_OP_DCL_INPUT_SIV:
            {
                const int IsOutput = Opcode >= SM4_OP_DCL_OUTPUT;
                const int HasSystemValue = Opcode != SM4_OP_DCL_OUTPUT && Opcode != SM4_OP_DCL_INPUT;
                uint32_t Operand, Type, Reg, Mask;

                if (IsOutput ? !(InPointPhase || InPatchPhase) : Info.ShaderType == Gs)
                    break;
                if (Length < 2u)
                    return -1;
                Operand = Tokens[Pos + 1u];
                Type = (Operand >> 12) & 0xffu;
                if (!IsOutput && Type == PrimitiveIdRegister)
                    Info.UsesPrimitiveId = 1u;
                /* FXC names the input control points v[][] in the control-point
                 * phase and vicp[][] in the other phases. */
                if (!IsOutput && (Type == InputControlPointRegister || (InPointPhase && Type == InputRegister)))
                {
                    HasControlPointInput = 1;
                    /* vcp[control point count][register].mask */
                    Mask = (Operand >> 4) & 0xfu;
                    if (Length != (HasSystemValue ? 5u : 4u) || (Token & 0x80000000u) ||
                        (Operand & 0x8000000fu) != 2u || ((Operand >> 20) & 0xffu) != 2u || !Mask ||
                        Tokens[Pos + 2u] != Info.InputControlPoints || Tokens[Pos + 3u] >= PS4_GCN_MAX_SIG_ENTRIES)
                        return -1;
                    Info.ControlPointMask[Tokens[Pos + 3u]] |= (uint8_t)Mask;
                    break;
                }
                if (!IsOutput && InPatchPhase && Type == OutputControlPointRegister)
                {
                    Mask = (Operand >> 4) & 0xfu;
                    if (Length != 4u || (Token & 0x80000000u) || (Operand & 0x8000000fu) != 2u ||
                        ((Operand >> 20) & 0xffu) != 2u || !Mask ||
                        Tokens[Pos + 2u] != Info.OutputControlPoints || Tokens[Pos + 3u] >= PS4_GCN_MAX_SIG_ENTRIES)
                        return -1;
                    Info.OutputPointReadMask[Tokens[Pos + 3u]] |= (uint8_t)Mask;
                    break;
                }
                /* A later HS phase can also read back patch constants; only the DS links on them. */
                if (Type != (IsOutput ? OutputRegister : PatchConstantRegister) ||
                    (!IsOutput && Info.ShaderType != Ds))
                    break;
                /* Patch declarations use a static 1D index and a four-component mask operand. */
                Mask = (Operand >> 4) & 0xfu;
                if (Length != (HasSystemValue ? 4u : 3u) || (Token & 0x80000000u) ||
                    (Operand & 0x8000000fu) != 2u || ((Operand >> 20) & 0x1fu) != 1u || !Mask)
                    return -1;
                Reg = Tokens[Pos + 2u];
                if (Reg >= PS4_GCN_PATCH_CONSTANT_REGISTERS)
                    return -1;
                if (InPointPhase)
                    Info.ControlPointOutputMask[Reg] |= (uint8_t)Mask;
                else
                    Info.PatchConstantMask[Reg] |= (uint8_t)Mask;
                break;
            }
        }
        if (Field != NULL)
        {
            if (*Field || Length != 1u || (Token & 0x80000000u))
                return -1;
            *Field = Value;
        }
        Pos += Length;
    }
    if (Info.ShaderType == Gs)
    {
        if (!Info.GsInputPrimitive || !Info.GsOutputTopology || !Info.GsMaxVertices)
            return -1;
        if (!Info.GsInstances)
            Info.GsInstances = 1u;
        if (!Info.GsStreamMask)
            Info.GsStreamMask = 1u;
        /* D3D11 allows several streams only as point lists. */
        if ((Info.GsStreamMask & (Info.GsStreamMask - 1u)) && Info.GsOutputTopology != 1u)
            return -1;
    }
    else if (!HasInputControlPointCount || !Info.TessDomain ||
             (HasControlPointInput && !Info.InputControlPoints) ||
             (Info.ShaderType == Hs && (!Info.OutputControlPoints || !Info.TessPartitioning ||
              !Info.TessOutputPrimitive || (Info.TessDomain == 1u ? Info.TessOutputPrimitive > 2u :
                                           Info.TessOutputPrimitive == 2u))))
        return -1;
    *Out = Info;
    return 0;
}

int
Ps4GcnTessStagesMatch(const PS4_GCN_ADVANCED_STAGE_INFO *Hs, const PS4_GCN_ADVANCED_STAGE_INFO *Ds)
{
    uint32_t Reg;

    if (!Hs || !Ds || Hs->ShaderType != 3u || Ds->ShaderType != 4u ||
        !Hs->TessDomain || Hs->TessDomain != Ds->TessDomain ||
        !Hs->OutputControlPoints || (Ds->InputControlPoints && Hs->OutputControlPoints != Ds->InputControlPoints))
        return 0;
    for (Reg = 0; Reg < PS4_GCN_PATCH_CONSTANT_REGISTERS; ++Reg)
    {
        if (Ds->PatchConstantMask[Reg] & ~Hs->PatchConstantMask[Reg])
            return 0;
    }
    return 1;
}

/* One 16-byte slot for every register in use, in register order. */
static uint32_t
plan_tess_slots(const uint8_t *Mask, uint8_t *Slot)
{
    uint32_t Reg, Slots = 0u;

    for (Reg = 0; Reg < PS4_GCN_MAX_SIG_ENTRIES; ++Reg)
        Slot[Reg] = Mask[Reg] ? (uint8_t)Slots++ : PS4_GCN_LS_UNUSED_SLOT;
    return Slots * PS4_GCN_LS_SLOT_BYTES;
}

static int
tess_slots_valid(const uint8_t *Mask, const uint8_t *Slot, uint32_t Bytes)
{
    uint8_t Expected[PS4_GCN_MAX_SIG_ENTRIES];

    return plan_tess_slots(Mask, Expected) == Bytes && !memcmp(Expected, Slot, sizeof(Expected));
}

int
Ps4GcnPlanLsLayout(const PS4_GCN_ADVANCED_STAGE_INFO *Hs, const PS4_GCN_ADVANCED_STAGE_INFO *Ds,
                   PS4_GCN_LS_LAYOUT *Out)
{
    PS4_GCN_LS_LAYOUT Layout = {0};
    uint32_t Reg;

    if (!Out || !Ps4GcnTessStagesMatch(Hs, Ds) ||
        (!Hs->HasControlPointPhase && Hs->InputControlPoints != Hs->OutputControlPoints))
        return -1;
    for (Reg = 0; Reg < PS4_GCN_MAX_SIG_ENTRIES; ++Reg)
    {
        Layout.InputMask[Reg] = Hs->ControlPointMask[Reg];
        /* Without a control-point phase the HS declares no copy. Only the DS
         * shows which outputs have to pass through. */
        if (!Hs->HasControlPointPhase)
            Layout.InputMask[Reg] |= Ds->ControlPointMask[Reg];
    }
    Layout.VertexBytes = plan_tess_slots(Layout.InputMask, Layout.Slot);
    *Out = Layout;
    return 0;
}

int
Ps4GcnPlanTessLayout(const PS4_GCN_ADVANCED_STAGE_INFO *Hs, const PS4_GCN_ADVANCED_STAGE_INFO *Ds,
                     PS4_GCN_TESS_LAYOUT *Out)
{
    PS4_GCN_TESS_LAYOUT Layout = {0};
    uint32_t Reg;

    if (!Out || Ps4GcnPlanLsLayout(Hs, Ds, &Layout.Ls))
        return -1;
    for (Reg = 0; Reg < PS4_GCN_MAX_SIG_ENTRIES; ++Reg)
    {
        Layout.PointMask[Reg] = Ds->ControlPointMask[Reg];
        if (Hs->HasControlPointPhase && (Layout.PointMask[Reg] & ~Hs->ControlPointOutputMask[Reg]))
            return -1;
        /* Without a control-point phase FXC reads the input control points instead. */
        Layout.HsPointMask[Reg] = Hs->OutputPointReadMask[Reg];
        if (Layout.HsPointMask[Reg] & ~Hs->ControlPointOutputMask[Reg])
            return -1;
        Layout.PatchMask[Reg] = Ds->PatchConstantMask[Reg]; /* Ps4GcnTessStagesMatch has checked them. */
    }
    Layout.PointBytes = plan_tess_slots(Layout.PointMask, Layout.PointSlot);
    Layout.HsPointBytes = plan_tess_slots(Layout.HsPointMask, Layout.HsPointSlot);
    Layout.PatchBytes = plan_tess_slots(Layout.PatchMask, Layout.PatchSlot);
    Layout.TessDomain = Hs->TessDomain;
    Layout.FactorDwords = Hs->TessDomain * 2u;
    Layout.LdsBytesPerPatch = Hs->InputControlPoints * Layout.Ls.VertexBytes +
                              Hs->OutputControlPoints * Layout.HsPointBytes;
    Layout.OffchipBytesPerPatch = Hs->OutputControlPoints * Layout.PointBytes + Layout.PatchBytes;
    Layout.InputControlPoints = Hs->InputControlPoints;
    Layout.OutputControlPoints = Hs->OutputControlPoints;
    Layout.UsesPrimitiveId = Hs->UsesPrimitiveId | Ds->UsesPrimitiveId;
    *Out = Layout;
    return 0;
}

static int decode_operand(const uint32_t *, uint32_t, uint32_t *, DXBC_OPERAND *, GCN_CTX *);

/* ============================================================================
 * SM4/SM5 Operand Decoder
 * ============================================================================ */

static int
decode_operand(const uint32_t *stream, uint32_t end, uint32_t *ppos,
               DXBC_OPERAND *op, GCN_CTX *c)
{
    uint32_t tok, sel_mode, comp_code, i;

    memset(op, 0, sizeof(*op));
    op->Swizzle[0] = 0u;
    op->Swizzle[1] = 1u;
    op->Swizzle[2] = 2u;
    op->Swizzle[3] = 3u;

    if (*ppos >= end)
    {
        ctx_fail(c, "Unexpected EOF decoding SM4 operand at dword %u", *ppos);
        return -1;
    }
    tok = stream[(*ppos)++];

    comp_code = tok & 0x3u;
    if (comp_code == 0u) op->NumComps = 0u;
    else if (comp_code == 1u) op->NumComps = 1u;
    else op->NumComps = 4u;

    sel_mode = (tok >> 2) & 0x3u;
    if (op->NumComps == 4u)
    {
        if (sel_mode == 0u)
        {
            op->WriteMask = (tok >> 4) & 0xFu;
        }
        else if (sel_mode == 1u)
        {
            op->WriteMask = 0xFu;
            op->Swizzle[0] = (uint8_t)((tok >> 4) & 3u);
            op->Swizzle[1] = (uint8_t)((tok >> 6) & 3u);
            op->Swizzle[2] = (uint8_t)((tok >> 8) & 3u);
            op->Swizzle[3] = (uint8_t)((tok >> 10) & 3u);
        }
        else if (sel_mode == 2u)
        {
            uint8_t s = (uint8_t)((tok >> 4) & 3u);
            op->WriteMask = 1u << s;
            op->Swizzle[0] = s;
            op->Swizzle[1] = s;
            op->Swizzle[2] = s;
            op->Swizzle[3] = s;
        }
    }
    else if (op->NumComps == 1u)
    {
        op->WriteMask = 0x1u;
        op->Swizzle[0] = 0u;
        op->Swizzle[1] = 0u;
        op->Swizzle[2] = 0u;
        op->Swizzle[3] = 0u;
    }

    op->RegType = (tok >> 12) & 0xFFu;
    op->Order   = (tok >> 20) & 0x3u;

    /* Extended operand tokens (modifiers: neg/abs) */
    if (tok & 0x80000000u)
    {
        uint32_t ext;
        do
        {
            if (*ppos >= end)
            {
                ctx_fail(c, "Unexpected EOF in extended operand token");
                return -1;
            }
            ext = stream[(*ppos)++];
            if ((ext & 0x3Fu) == 1u) /* EXTENDED_OPERAND_MODIFIER */
            {
                uint32_t mod = (ext >> 6) & 0xFFu;
                if (mod == 1u) op->Neg = 1;
                else if (mod == 2u) op->Abs = 1;
                else if (mod == 3u) { op->Abs = 1; op->Neg = 1; }
            }
        } while (ext & 0x80000000u);
    }

    /* Immediate constants */
    if (op->RegType == SM4_RT_IMMCONST)
    {
        uint32_t n = (op->NumComps == 1u) ? 1u : 4u;
        if (*ppos + n > end)
        {
            ctx_fail(c, "Unexpected EOF reading immediate constant");
            return -1;
        }
        for (i = 0u; i < n; ++i)
            op->Imm[i] = stream[(*ppos)++];
        if (n == 1u)
            op->Imm[1] = op->Imm[2] = op->Imm[3] = op->Imm[0];
        return 0;
    }
    if (op->RegType == SM4_RT_IMMCONST64)
    {
        uint32_t n = (op->NumComps == 1u) ? 2u : 4u;
        if (*ppos + n > end)
        {
            ctx_fail(c, "Unexpected EOF reading 64-bit immediate constant");
            return -1;
        }
        for (i = 0u; i < n; ++i)
            op->Imm[i] = stream[(*ppos)++];
        return 0;
    }

    /* Index dimensions */
    for (i = 0u; i < op->Order; ++i)
    {
        uint32_t rep = (tok >> (22u + i * 3u)) & 0x7u;
        op->Idx[i].Rep = rep;
        if (rep == 0u) /* IMM32 */
        {
            if (*ppos >= end) { ctx_fail(c, "EOF reading imm32 index"); return -1; }
            op->Idx[i].Imm = stream[(*ppos)++];
        }
        else if (rep == 1u) /* IMM64 */
        {
            if (*ppos + 2u > end) { ctx_fail(c, "EOF reading imm64 index"); return -1; }
            op->Idx[i].Imm = stream[(*ppos)++];
            (*ppos)++;
        }
        else if (rep == 2u || rep == 3u || rep == 4u || rep == 5u)
        {
            DXBC_OPERAND rel;
            if (rep == 3u) /* IMM32 + REL */
            {
                if (*ppos >= end) { ctx_fail(c, "EOF reading imm+rel index"); return -1; }
                op->Idx[i].Imm = stream[(*ppos)++];
            }
            else if (rep == 4u) /* IMM64 + REL */
            {
                if (*ppos + 2u > end) { ctx_fail(c, "EOF reading imm64+rel index"); return -1; }
                op->Idx[i].Imm = stream[(*ppos)++];
                (*ppos)++;
            }
            if (decode_operand(stream, end, ppos, &rel, c) != 0)
                return -1;
            op->Idx[i].HasRel = 1;
            op->Idx[i].RelRegType = rel.RegType;
            op->Idx[i].RelRegIdx  = (rel.Order >= 1u) ? rel.Idx[0].Imm : 0u;
            op->Idx[i].RelComp    = rel.Swizzle[0];
            op->Idx[i].RelNested  = rel.Idx[0].HasRel || rel.Neg || rel.Abs;
            if (rel.Order >= 2u)
            {
                op->Idx[i].RelHasSubIdx = 1;
                op->Idx[i].RelSubIdx = rel.Idx[1].Imm;
                op->Idx[i].RelSubHasRel = rel.Idx[1].HasRel;
                op->Idx[i].RelSubRegIdx = rel.Idx[1].RelRegIdx;
                op->Idx[i].RelSubComp = rel.Idx[1].RelComp & 3u;
                if (rel.Idx[1].HasRel &&
                    (rel.RegType != SM4_RT_INDEXABLE_TEMP || rel.Idx[1].RelRegType != SM4_RT_TEMP ||
                     rel.Idx[1].RelNested))
                    op->Idx[i].RelNested = 1;
            }
        }
    }

    return 0;
}

/* ============================================================================
 * Pass 1: Pre-Scan Declarations, Resource Usage, Control Flow & Signatures
 * ============================================================================ */

static int
is_descriptor_binding(uint32_t reg_type)
{
    return reg_type == SM4_RT_CONSTBUFFER || reg_type == SM4_RT_RESOURCE || reg_type == SM4_RT_SAMPLER;
}

static int
descriptor_binding_slot(GCN_CTX *c, const DXBC_OPERAND *op, int assign)
{
    uint8_t *slots;
    uint32_t logical = op->Idx[0].Imm, capacity, base, limit, order, free_slot, i;
    int graphics_texture = c->Stage != PS4_GCN_STAGE_CS && op->RegType != SM4_RT_CONSTBUFFER;
    char prefix;

    switch (op->RegType)
    {
        case SM4_RT_CONSTBUFFER:
            slots = c->CbSlots;
            capacity = MAX_CBS;
            limit = PS4_GCN_LOGICAL_CBS;
            order = 2u;
            prefix = 'b';
            break;
        case SM4_RT_SAMPLER:
            slots = c->SamplerSlots;
            capacity = MAX_SAMPLERS;
            limit = PS4_GCN_LOGICAL_SAMPLERS;
            order = 1u;
            prefix = 's';
            break;
        case SM4_RT_RESOURCE:
            slots = c->SrvSlots;
            capacity = c->VsSrvTableOffset ? PS4_GCN_BASE_SRVS : MAX_SRVS;
            limit = PS4_GCN_LOGICAL_SRVS;
            order = 1u;
            prefix = 't';
            break;
        default:
            ctx_fail(c, "Unexpected descriptor register type %#x", op->RegType);
            return -1;
    }

    base = op->RegType == SM4_RT_RESOURCE ? PS4_GCN_BASE_SRVS : capacity;
    if (op->Order != order || op->Idx[0].HasRel || logical >= limit)
    {
        ctx_fail(c, "Unsupported descriptor binding %c%u", prefix, logical);
        return -1;
    }
    if (op->RegType == SM4_RT_RESOURCE && graphics_texture && c->Stage == PS4_GCN_STAGE_VS &&
        (c->Options & PS4_GCN_COMPILE_VS_BINDING_MAP) &&
        c->VsSrvTableOffset == 0u)
    {
        uint8_t *remap = c->VsSrvRemap;
        uint32_t *count = &c->VsSrvRemapCount;
        uint32_t shift = PS4_GCN_COMPILE_VS_SRV_SHIFT;
        uint32_t bits = 3u;
        uint32_t slot = remap[logical];

        if (slot != PS4_GCN_UNUSED_BINDING)
            return (int)slot;
        if (!assign || *count >= base)
        {
            ctx_fail(c, "Missing VS binding remap for %c%u", prefix, logical);
            return -1;
        }
        slot = (uint32_t)(c->Options >> (shift + bits * (base - 1u - *count))) & (base - 1u);
        ++*count;
        remap[logical] = (uint8_t)slot;
        /* The UMD checks that aliases use the same binding; emit one representative. */
        if (slots[slot] == PS4_GCN_UNUSED_BINDING)
            slots[slot] = (uint8_t)logical;
        return (int)slot;
    }
    /* Slots past the base record need an extended record, so they come last. */
    free_slot = capacity;
    for (i = 0u; i < capacity; ++i)
    {
        if (slots[i] == logical && (op->RegType != SM4_RT_RESOURCE || !c->SrvLinked[i]))
            return (int)i;
        if (slots[i] == PS4_GCN_UNUSED_BINDING &&
            (free_slot == capacity ||
             (i < base && (!graphics_texture || c->Stage == PS4_GCN_STAGE_VS))))
            free_slot = i;
    }
    if (assign && free_slot < capacity)
    {
        /* Keep the default high-to-low VS order even with a separate SRV table. */
        if (op->RegType != SM4_RT_RESOURCE && logical < capacity &&
            slots[logical] == PS4_GCN_UNUSED_BINDING)
            free_slot = logical;
        slots[free_slot] = (uint8_t)logical;
        return (int)free_slot;
    }
    if (assign)
        ctx_fail(c, "More than %u simultaneous %c bindings (at %c%u)", capacity, prefix, prefix, logical);
    else
        ctx_fail(c, "Missing mapping for %c%u", prefix, logical);
    return -1;
}

/* Counts the uses of r# components. An inner loop runs more often. */
static void
note_temp_use(GCN_CTX *c, uint32_t reg, uint32_t mask)
{
    const uint32_t weight = 1u << (3u * (c->LoopDepth < 4u ? c->LoopDepth : 4u));
    uint32_t ch;

    if (reg + 1u > c->NumTemps)
        c->NumTemps = reg + 1u;
    if (c->Layout == GCN_LAYOUT_FIXED || reg >= MAX_TEMPS)
        return;
    if (!c->TempUse && !(c->TempUse = calloc(MAX_TEMPS * 4u, sizeof(*c->TempUse))))
    {
        ctx_fail(c, "Out of memory counting temporary registers");
        return;
    }
    for (ch = 0u; ch < 4u; ++ch)
        if ((mask & (1u << ch)) && c->TempUse[reg * 4u + ch] < UINT32_MAX - weight)
            c->TempUse[reg * 4u + ch] += weight;
}

static void
note_operand_usage(GCN_CTX *c, const DXBC_OPERAND *op, int is_src)
{
    uint32_t i;
    if (is_src && op->RegType == SM5_RT_COVERAGE && c->Stage == PS4_GCN_STAGE_PS)
        c->PsReadsCoverage = 1u;

    if (op->RegType == SM4_RT_TEMP && op->Order >= 1u)
    {
        uint32_t mask = op->WriteMask;

        if (is_src)
            for (mask = 0u, i = 0u; i < 4u; ++i)
                mask |= 1u << (op->Swizzle[i] & 3u);
        note_temp_use(c, op->Idx[0].Imm, mask);
    }
    else if (is_descriptor_binding(op->RegType))
    {
        /* The translation assigns the slots that a class instance selects. */
        if (!c->PointerData || !op->Idx[0].HasRel)
            descriptor_binding_slot(c, op, 1);
    }
    else if (op->RegType == SM5_RT_UAV && op->Order >= 1u)
    {
        uint32_t slot = op->Idx[0].Imm;
        if (slot < MAX_UAVS)
            c->UsedUavMask |= (1u << slot);
    }
    else if (op->RegType == SM5_RT_THREAD_ID_IN_GROUP_FLAT)
    {
        c->CsUsesFlattenedId = 1u;
    }
    else if (op->RegType == SM4_RT_DEPTHOUT ||
             op->RegType == SM5_RT_DEPTHOUT_GE ||
             op->RegType == SM5_RT_DEPTHOUT_LE)
    {
        c->UsesDepthOut = 1u;
    }
    else if (is_src && op->RegType == SM4_RT_INPUT && op->Order >= 1u)
    {
        uint32_t r = op->Idx[0].Imm;
        if (r < MAX_IO_REGS && c->Stage == PS4_GCN_STAGE_PS &&
            c->Inputs[r].SysVal == PS4_SV_POSITION)
        {
            for (i = 0u; i < 4u; ++i)
            {
                if (op->Swizzle[i] == 3u)
                    c->PsReadsPosW = 1u;
            }
        }
    }

    /* Check relative index register too */
    for (i = 0u; i < op->Order; ++i)
    {
        if (op->Idx[i].HasRel && op->Idx[i].RelRegType == SM4_RT_TEMP)
            note_temp_use(c, op->Idx[i].RelRegIdx, 1u << (op->Idx[i].RelComp & 3u));
        if (op->Idx[i].HasRel && op->Idx[i].RelSubHasRel)
            note_temp_use(c, op->Idx[i].RelSubRegIdx, 1u << op->Idx[i].RelSubComp);
    }
}

/* The other operands before the sources are destinations, also a u# that is written. */
static int
is_source_operand(uint32_t opcode, uint32_t index)
{
    switch (opcode)
    {
        case SM4_OP_IF:
        case SM4_OP_BREAKC:
        case SM4_OP_CONTINUEC:
        case SM4_OP_RETC:
        case SM4_OP_DISCARD:
        case SM4_OP_SWITCH:
        case SM4_OP_CASE:
        case SM4_OP_CALL:
        case SM4_OP_CALLC:
            return 1;
        case SM4_OP_IMUL:
        case SM4_OP_UMUL:
        case SM4_OP_UDIV:
        case SM4_OP_SINCOS:
        case SM4_OP_SWAPC:
        case SM4_OP_UADDC:
        case SM4_OP_USUBB:
            return index > 1u;
        default:
            return index > 0u;
    }
}

static int
ps_interp_noperspective(const IO_DECL *io)
{
    return io->InterpMode == 4u || io->InterpMode == 5u || io->InterpMode == 7u;
}

static int
ps_interp_at_sample(const GCN_CTX *c, const IO_DECL *io)
{
    return (c->Options & PS4_GCN_COMPILE_PS_MSAA_MASK) &&
           (io->InterpMode == 6u || io->InterpMode == 7u);
}

static uint32_t
ps_msaa_samples(uint64_t options)
{
    return (options & PS4_GCN_COMPILE_PS_MSAA8) ? 8u :
           (options & PS4_GCN_COMPILE_PS_MSAA4) ? 4u : 1u;
}

static int
ps_has_distinct_sample_positions(const GCN_CTX *c)
{
    return (c->Options & PS4_GCN_COMPILE_PS_MSAA_MASK) &&
           !(c->Options & PS4_GCN_COMPILE_PS_MSAA_CENTER);
}

static int
ps_interp_at_centroid(const GCN_CTX *c, const IO_DECL *io)
{
    return ps_has_distinct_sample_positions(c) &&
           (io->InterpMode == 3u || io->InterpMode == 5u);
}

static int
ps_eval_uses_sample_offset(const GCN_CTX *c, uint32_t opcode)
{
    return opcode == SM5_OP_EVAL_SAMPLE_INDEX && ps_has_distinct_sample_positions(c);
}

static void
declare_output(GCN_CTX *c, uint32_t r, uint32_t mask, uint32_t sysval)
{
    IO_DECL *out = &c->Outputs[r];

    out->Declared = 1;
    out->Mask |= mask;
    if ((c->Stage == PS4_GCN_STAGE_VS || c->Stage == PS4_GCN_STAGE_GS) &&
        sysval == PS4_SV_CLIP_DISTANCE)
        out->ClipMask |= mask;
    else if ((c->Stage == PS4_GCN_STAGE_VS || c->Stage == PS4_GCN_STAGE_GS) &&
             sysval == PS4_SV_CULL_DISTANCE)
        out->CullMask |= mask;
    else if (sysval != PS4_SV_UNDEFINED)
        out->SysVal = sysval;
}

static int
is_static_label(const DXBC_OPERAND *op)
{
    return (op->RegType == SM4_RT_LABEL || op->RegType == SM5_RT_FUNCTION_BODY) && op->NumComps == 0u && op->Order == 1u &&
           op->Idx[0].Rep == 0u && !op->Neg && !op->Abs;
}

static uint32_t
static_label_id(const DXBC_OPERAND *op)
{
    return op->Idx[0].Imm | (op->RegType == SM5_RT_FUNCTION_BODY ? FUNCTION_BODY_LABEL : 0u);
}

static int
record_static_label(GCN_CTX *c, uint32_t id, uint32_t label_pos, uint32_t begin, uint32_t end)
{
    uint32_t i;
    for (i = 0u; i < c->LabelCount; ++i)
        if (c->Labels[i].Id == id)
        {
            ctx_fail(c, "Duplicate DXBC subroutine label %u", id);
            return -1;
        }
    if (c->LabelCount == MAX_STATIC_LABELS)
    {
        ctx_fail(c, "Too many DXBC subroutine labels");
        return -1;
    }
    if (c->LabelCount == c->LabelCapacity)
    {
        uint32_t capacity = c->LabelCapacity ? 2u * c->LabelCapacity : 8u;
        DXBC_LABEL *labels = realloc(c->Labels, capacity * sizeof(*labels));
        if (!labels)
        {
            ctx_fail(c, "Cannot allocate DXBC subroutine labels");
            return -1;
        }
        c->Labels = labels;
        c->LabelCapacity = capacity;
    }
    if (c->LabelCount)
        c->Labels[c->LabelCount - 1u].End = label_pos;
    else
        c->MainEnd = label_pos;
    c->Labels[c->LabelCount++] = (DXBC_LABEL){id, begin, end};
    return 0;
}

static int
record_function_table(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t end)
{
    DXBC_FUNCTION_TABLE *table;
    uint32_t i, id, count;

    if (pos + 2u > end)
        goto invalid;
    id = stream[pos++];
    count = stream[pos++];
    if (!count || count > MAX_STATIC_LABELS || count > end - pos)
        goto invalid;
    if (c->FunctionTableCount == c->FunctionTableCapacity)
    {
        uint32_t capacity = c->FunctionTableCapacity ?
            2u * c->FunctionTableCapacity : 8u;
        DXBC_FUNCTION_TABLE *tables =
            realloc(c->FunctionTables, capacity * sizeof(*tables));
        if (!tables)
        {
            ctx_fail(c, "Out of memory recording DXBC function tables");
            return -1;
        }
        c->FunctionTables = tables;
        c->FunctionTableCapacity = capacity;
    }
    for (i = 0u; i < c->FunctionTableCount; ++i)
        if (c->FunctionTables[i].Id == id)
            goto invalid;
    table = &c->FunctionTables[c->FunctionTableCount++];
    memset(table, 0, sizeof(*table));
    table->Id = id;
    table->BodyCount = count;
    table->BodyIds = malloc((size_t)count * sizeof(uint32_t));
    if (!table->BodyIds)
    {
        --c->FunctionTableCount;
        ctx_fail(c, "Out of memory recording DXBC function table bodies");
        return -1;
    }
    memcpy(table->BodyIds, &stream[pos], (size_t)count * sizeof(uint32_t));
    if (pos + count != end)
        goto invalid;
    return 0;
invalid:
    ctx_fail(c, "Invalid SM5 function table declaration");
    return -1;
}

static int
record_interface(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t end)
{
    DXBC_INTERFACE *iface;
    uint32_t id, call_sites, packed, array_size, table_count, i;

    if (pos + 3u > end)
        goto invalid;
    id = stream[pos++];
    call_sites = stream[pos++];
    packed = stream[pos++];
    array_size = packed >> 16;
    table_count = packed & 0xFFFFu;
    if (!array_size || array_size > PS4_GCN_MAX_INTERFACE_SLOTS ||
        c->InterfaceSlotCount > PS4_GCN_MAX_INTERFACE_SLOTS - array_size ||
        !call_sites || !table_count || table_count > end - pos)
        goto invalid;
    if (pos + table_count != end)
        goto invalid;
    if (c->InterfaceCount == c->InterfaceCapacity)
    {
        uint32_t capacity = c->InterfaceCapacity ? 2u * c->InterfaceCapacity : 8u;
        DXBC_INTERFACE *interfaces =
            realloc(c->Interfaces, capacity * sizeof(*interfaces));
        if (!interfaces)
        {
            ctx_fail(c, "Out of memory recording DXBC interfaces");
            return -1;
        }
        c->Interfaces = interfaces;
        c->InterfaceCapacity = capacity;
    }
    for (i = 0u; i < c->InterfaceCount; ++i)
        if (id < c->Interfaces[i].Id + c->Interfaces[i].ArraySize &&
            c->Interfaces[i].Id < id + array_size)
            goto invalid;
    iface = &c->Interfaces[c->InterfaceCount++];
    memset(iface, 0, sizeof(*iface));
    iface->Id = id;
    iface->ArraySize = array_size;
    iface->CallSiteCount = call_sites;
    iface->TableCount = table_count;
    iface->TableIds = malloc((size_t)table_count * sizeof(uint32_t));
    if (!iface->TableIds)
    {
        --c->InterfaceCount;
        ctx_fail(c, "Out of memory recording DXBC interface tables");
        return -1;
    }
    memcpy(iface->TableIds, &stream[pos],
           (size_t)table_count * sizeof(uint32_t));
    c->InterfaceSlotCount += array_size;
    return 0;
invalid:
    ctx_fail(c, "Invalid SM5 interface declaration");
    return -1;
}

static int
is_domain_shader(const GCN_CTX *c)
{
    return c->TessLayout && c->Stage == PS4_GCN_STAGE_VS;
}

static int
hs_in_patch_phase(const GCN_CTX *c)
{
    return c->HsPhase == HS_PHASE_FORK || c->HsPhase == HS_PHASE_JOIN;
}

/* Declarations of an input register type that belongs to tessellation. NULL: the
 * current phase has no such input. */
static IO_DECL *
tess_input_decls(GCN_CTX *c, uint32_t reg_type)
{
    if ((c->HsPhase != HS_PHASE_NONE || is_domain_shader(c)) && reg_type == SM5_RT_INPUT_CONTROL_POINT)
        return c->TessInputs[TESS_INPUT_POINTS];
    if (c->HsPhase == HS_PHASE_CONTROL_POINT && reg_type == SM4_RT_INPUT)
        return c->TessInputs[TESS_INPUT_POINTS];
    if (hs_in_patch_phase(c) && reg_type == SM5_RT_OUTPUT_CONTROL_POINT)
        return c->TessInputs[TESS_INPUT_OUTPUT_POINTS];
    if ((hs_in_patch_phase(c) || is_domain_shader(c)) && reg_type == SM5_RT_INPUT_PATCH_CONSTANT)
        return c->TessInputs[TESS_INPUT_PATCH];
    return NULL;
}

/* The first index of these inputs is the control point. */
static int
tess_input_is_point(const GCN_CTX *c, const IO_DECL *io)
{
    return io != c->TessInputs[TESS_INPUT_PATCH];
}

static int
declare_tess_input(GCN_CTX *c, const DXBC_OPERAND *op)
{
    IO_DECL *io = tess_input_decls(c, op->RegType);

    if (io)
    {
        const uint32_t point = (uint32_t)tess_input_is_point(c, io);
        const uint32_t reg = op->Idx[point].Imm;

        if (op->Order != point + 1u || op->Idx[0].HasRel || op->Idx[1].HasRel || reg >= MAX_IO_REGS ||
            !op->WriteMask || (point && op->Idx[0].Imm !=
                (io == c->TessInputs[TESS_INPUT_POINTS] && !is_domain_shader(c) ? c->TessLayout->InputControlPoints :
                                                          c->TessLayout->OutputControlPoints)))
        {
            ctx_fail(c, "Malformed tessellation input declaration of register %u", reg);
            return -1;
        }
        io[reg].Declared = 1;
        io[reg].Mask |= op->WriteMask;
        return 0;
    }
    if (op->RegType == SM4_RT_PRIMID && (c->HsPhase != HS_PHASE_NONE || is_domain_shader(c)) && op->Order == 0u)
        c->TessReadsPrimitiveId = 1u;
    else if (is_domain_shader(c) && op->RegType == SM5_RT_INPUT_DOMAIN_POINT && op->Order == 0u &&
             op->WriteMask && !(op->WriteMask & (c->TessLayout->TessDomain == 2u ? 8u : 12u)))
        c->DsDomainMask |= op->WriteMask;
    else if (op->RegType == SM5_RT_OUTPUT_CONTROL_POINT_ID && c->HsPhase == HS_PHASE_CONTROL_POINT &&
             op->Order == 0u)
        c->HsReadsPointId = 1u;
    else if (hs_in_patch_phase(c) && op->Order == 0u &&
             op->RegType == (c->HsPhase == HS_PHASE_FORK ? SM5_RT_FORK_INSTANCE_ID : SM5_RT_JOIN_INSTANCE_ID))
        c->HsReadsInstanceId = 1u;
    else
    {
        ctx_fail(c, "Unsupported input register type 0x%x in this tessellation phase", op->RegType);
        return -1;
    }
    return 0;
}

static int
declare_hs_output(GCN_CTX *c, const DXBC_OPERAND *op, uint32_t sysval)
{
    const uint32_t domain = c->TessLayout->TessDomain;
    const uint32_t first = domain == 1u ? 21u : domain == 2u ? 17u : 11u;
    uint32_t location, comp;

    if (c->HsPhase == HS_PHASE_NONE || op->RegType != SM4_RT_OUTPUT || op->Order != 1u || op->Idx[0].HasRel ||
        op->Idx[0].Imm >= MAX_IO_REGS || !op->WriteMask)
    {
        ctx_fail(c, "Malformed hull shader output declaration");
        return -1;
    }
    /* Other system values matter only to the stage that exports them. */
    declare_output(c, op->Idx[0].Imm, op->WriteMask, PS4_SV_UNDEFINED);
    if (!hs_in_patch_phase(c) || sysval < 11u || sysval > 22u)
        return 0;
    for (comp = 0u; !((op->WriteMask >> comp) & 1u); ++comp);
    location = 1u + op->Idx[0].Imm * 4u + comp;
    if (sysval < first || sysval - first >= c->TessLayout->FactorDwords || op->WriteMask != 1u << comp ||
        (c->HsFactor[sysval - first] && c->HsFactor[sysval - first] != location))
    {
        ctx_fail(c, "Unexpected tess factor declaration of system value %u", sysval);
        return -1;
    }
    c->HsFactor[sysval - first] = location;
    return 0;
}

static int
prescan_shader(GCN_CTX *c, const uint32_t *stream, uint32_t begin, uint32_t total_dwords,
               const PS4_GCN_SIG_ENTRY *in_sig, uint32_t in_sig_cnt,
               const PS4_GCN_SIG_ENTRY *out_sig, uint32_t out_sig_cnt)
{
    uint32_t i, pos = begin;
    uint32_t cf_depth = 0u, cf_sgprs = 0u;
    uint32_t last_inst_pos = begin;
    uint32_t previous = UINT32_MAX;
    uint32_t output_stream = 0u;

    c->MainEnd = total_dwords;

    /* Seed declarations from input/output signatures first */
    for (i = 0u; i < in_sig_cnt; ++i)
    {
        uint32_t r = in_sig[i].Register;
        if (r < MAX_IO_REGS)
        {
            c->Inputs[r].Declared = 1;
            c->Inputs[r].Mask |= (in_sig[i].Mask & 0xFu);
            if (c->Stage == PS4_GCN_STAGE_PS && in_sig[i].SystemValue == PS4_SV_SAMPLE_INDEX)
            {
                c->Inputs[r].SampleIndexMask |= in_sig[i].Mask & 0xFu;
                continue;
            }
            if (c->Stage == PS4_GCN_STAGE_PS && in_sig[i].SystemValue == PS4_SV_PRIMITIVE_ID)
            {
                c->Inputs[r].PrimitiveIdMask |= in_sig[i].Mask & 0xFu;
                c->PsReadsPrimitiveId = 1u;
                continue;
            }
            if (in_sig[i].SystemValue != PS4_SV_UNDEFINED)
                c->Inputs[r].SysVal = in_sig[i].SystemValue;
            if (in_sig[i].InterpolationMode != 0u)
                c->Inputs[r].InterpMode = in_sig[i].InterpolationMode;
        }
    }
    for (i = 0u; i < out_sig_cnt; ++i)
    {
        uint32_t r = out_sig[i].Register;
        if (r < MAX_IO_REGS)
            declare_output(c, r, out_sig[i].Mask & 0xFu, out_sig[i].SystemValue);
    }

    /* Find position of final instruction for early-ret detection */
    while (pos < total_dwords)
    {
        uint32_t tok = stream[pos];
        uint32_t len = (tok >> 24) & 0x7Fu;
        if (len == 0u)
        {
            if (pos + 1u >= total_dwords)
                break;
            len = stream[pos + 1u];
        }
        if (len == 0u || pos + len > total_dwords)
            break;
        last_inst_pos = pos;
        pos += len;
    }

    /* Full pre-scan pass */
    pos = begin;
    while (pos < total_dwords)
    {
        uint32_t inst_start = pos;
        uint32_t tok = stream[pos++];
        uint32_t opcode = tok & 0x7FFu;
        uint32_t len = (tok >> 24) & 0x7Fu;
        uint32_t inst_end;

        if (len == 0u)
        {
            if (pos >= total_dwords)
            {
                ctx_fail(c, "Truncated extended-length SM4 instruction");
                return -1;
            }
            len = stream[pos++];
        }
        if (len == 0u || len > total_dwords - inst_start)
        {
            ctx_fail(c, "Invalid SM4 instruction length %u at dword %u", len, inst_start);
            return -1;
        }
        inst_end = inst_start + len;

        /* Skip extended opcode tokens during pre-scan */
        if (tok & 0x80000000u)
        {
            uint32_t ext;
            do
            {
                if (pos >= inst_end)
                {
                    ctx_fail(c, "Truncated extended opcode token");
                    return -1;
                }
                ext = stream[pos++];
            } while (ext & 0x80000000u);
        }

        switch (opcode)
        {
            case SM4_OP_LABEL:
            {
                DXBC_OPERAND op;
                if (cf_depth || previous != SM4_OP_RET ||
                    decode_operand(stream, inst_end, &pos, &op, c) != 0 ||
                    pos != inst_end || !is_static_label(&op))
                {
                    ctx_fail(c, "Invalid DXBC subroutine label at dword %u", inst_start);
                    return -1;
                }
                if (record_static_label(c, static_label_id(&op), inst_start, inst_end, total_dwords) != 0)
                    return -1;
                break;
            }
            case SM4_OP_DCL_GLOBAL_FLAGS:
                c->ForceEarlyDepthStencil |= (tok & SM4_GLOBAL_FORCE_EARLY_DEPTH_STENCIL) != 0u;
                break;

            case SM5_OP_DCL_FUNCTION_BODY:
                /* Only announces fb#; its code follows a label. */
                break;

            case SM5_OP_DCL_FUNCTION_TABLE:
                if (record_function_table(c, stream, pos, inst_end) != 0)
                    return -1;
                break;

            case SM5_OP_DCL_INTERFACE:
                if (record_interface(c, stream, pos, inst_end) != 0)
                    return -1;
                break;

            case SM4_OP_DCL_TEMPS:
                if (pos < inst_end && stream[pos] > c->NumTemps)
                    c->NumTemps = stream[pos];
                break;

            case SM4_OP_DCL_INDEXABLE_TEMP:
                if (pos + 3u <= inst_end)
                {
                    uint32_t idx   = stream[pos + 0u];
                    uint32_t count = stream[pos + 1u];
                    uint32_t comps = stream[pos + 2u];
                    if (idx >= MAX_TEMPS || !count || count > MAX_TEMPS)
                    {
                        ctx_fail(c, "Indexable temp x%u[%u] exceeds max %u registers", idx, count, MAX_TEMPS);
                        return -1;
                    }
                    if (idx >= c->IdxTempCount)
                    {
                        uint32_t new_count = (idx + 8u) & ~7u;
                        IDX_TEMP_DECL *decls = realloc(c->IdxTemps, new_count * sizeof(*decls));

                        if (!decls)
                        {
                            ctx_fail(c, "Out of memory declaring indexable temps");
                            return -1;
                        }
                        memset(decls + c->IdxTempCount, 0, (new_count - c->IdxTempCount) * sizeof(*decls));
                        c->IdxTemps = decls;
                        c->IdxTempCount = new_count;
                    }
                    c->IdxTemps[idx].Declared = 1;
                    c->IdxTemps[idx].Count    = count;
                    c->IdxTemps[idx].Comps    = (comps >= 1u && comps <= 4u) ? comps : 4u;
                }
                break;

            case SM4_OP_DCL_INDEX_RANGE:
            {
                DXBC_OPERAND op;
                IO_DECL *io;
                uint32_t first, count, ch, r;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                /* A GS or HS input range spans registers; its first index is the vertex count. */
                io = tess_input_decls(c, op.RegType);
                r = io ? tess_input_is_point(c, io) : c->Stage == PS4_GCN_STAGE_GS && op.RegType == SM4_RT_INPUT;
                if (c->Stage == PS4_GCN_STAGE_CS ||
                    (!io && (op.RegType != SM4_RT_INPUT || c->TessLayout) &&
                     !(op.RegType == SM4_RT_OUTPUT &&
                       (c->Stage == PS4_GCN_STAGE_VS || c->Stage == PS4_GCN_STAGE_GS ||
                        c->Stage == PS4_GCN_STAGE_HS))) ||
                    op.Order != r + 1u || op.Idx[0].HasRel || op.Idx[r].HasRel ||
                    !op.WriteMask || inst_end - pos != 1u)
                {
                    ctx_fail(c, "Malformed dcl_indexRange");
                    return -1;
                }
                first = op.Idx[r].Imm;
                count = stream[pos];
                if (first >= MAX_IO_REGS || !count || count > MAX_IO_REGS - first)
                {
                    ctx_fail(c, "dcl_indexRange base %u count %u is out of bounds", first, count);
                    return -1;
                }
                if (!io)
                    io = (op.RegType == SM4_RT_INPUT) ? c->Inputs : c->Outputs;
                for (ch = 0u; ch < 4u; ++ch)
                {
                    uint32_t end = first + count;
                    if (!(op.WriteMask & (1u << ch)))
                        continue;
                    if (io[first].IndexEnd[ch] > end)
                        end = io[first].IndexEnd[ch];
                    for (r = first; r < end; ++r)
                    {
                        if (io[r].IndexEnd[ch] && io[r].IndexFirst[ch] != first)
                        {
                            ctx_fail(c, "Overlapping dcl_indexRange at register %u component %u", r, ch);
                            return -1;
                        }
                        io[r].IndexFirst[ch] = (uint8_t)first;
                        io[r].IndexEnd[ch] = (uint8_t)end;
                    }
                }
                c->HasIoIndexRange = 1u;
                break;
            }

            case SM4_OP_SHADER_DATA:
            {
                uint32_t dtype = (tok >> 11) & 0xFu;
                if (dtype == 3u) /* IMMEDIATE_CONSTANT_BUFFER */
                {
                    uint32_t data_dwords = inst_end - pos;
                    uint32_t vec4s = data_dwords / 4u;
                    if (vec4s > MAX_ICB_VEC4S)
                    {
                        ctx_fail(c, "ICB too large (%u vec4s)", vec4s);
                        return -1;
                    }
                    if (vec4s > 0u)
                    {
                        free(c->IcbData);
                        c->IcbData = (uint32_t *)malloc((size_t)vec4s * 4u * sizeof(uint32_t));
                        if (!c->IcbData)
                        {
                            ctx_fail(c, "Out of memory allocating ICB");
                            return -1;
                        }
                        memcpy(c->IcbData, &stream[pos], (size_t)vec4s * 4u * sizeof(uint32_t));
                        c->IcbVec4Count = vec4s;
                    }
                }
                break;
            }

            case SM4_OP_DCL_CONSTANT_BUFFER:
            case SM4_OP_DCL_SAMPLER:
            {
                DXBC_OPERAND op;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                if (op.RegType != (opcode == SM4_OP_DCL_SAMPLER ? SM4_RT_SAMPLER : SM4_RT_CONSTBUFFER))
                {
                    ctx_fail(c, "Invalid descriptor declaration 0x%x", opcode);
                    return -1;
                }
                if (descriptor_binding_slot(c, &op, 1) < 0)
                    return -1;
                break;
            }

            case SM4_OP_DCL_RESOURCE:
            case SM5_OP_DCL_RESOURCE_RAW:
            case SM5_OP_DCL_RESOURCE_STRUCTURED:
            {
                DXBC_OPERAND op;
                int slot;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                if (op.RegType != SM4_RT_RESOURCE)
                {
                    ctx_fail(c, "Invalid resource declaration 0x%x", opcode);
                    return -1;
                }
                slot = descriptor_binding_slot(c, &op, 1);
                if (slot < 0)
                    return -1;
                if (opcode == SM4_OP_DCL_RESOURCE &&
                    ((tok >> 11) & 0x1Fu) == SM4_RES_DIM_TEXTURE3D &&
                    slot >= 8)
                {
                    uint8_t logical = c->SrvSlots[slot];
                    uint32_t volume_slot;
                    for (volume_slot = 0u; volume_slot < 8u; ++volume_slot)
                        if (c->SrvSlots[volume_slot] == PS4_GCN_UNUSED_BINDING)
                            break;
                    if (volume_slot == 8u)
                    {
                        for (volume_slot = 0u; volume_slot < 8u; ++volume_slot)
                            if (c->ResDim[volume_slot] != SM4_RES_DIM_TEXTURE3D)
                                break;
                        if (volume_slot == 8u)
                        {
                            ctx_fail(c, "More than 8 simultaneous volume SRV bindings");
                            return -1;
                        }
                        c->SrvSlots[slot] = c->SrvSlots[volume_slot];
                        c->ResDim[slot] = c->ResDim[volume_slot];
                        c->SrvKind[slot] = c->SrvKind[volume_slot];
                        c->SrvStride[slot] = c->SrvStride[volume_slot];
                    }
                    else
                        c->SrvSlots[slot] = PS4_GCN_UNUSED_BINDING;
                    c->SrvSlots[volume_slot] = logical;
                    slot = (int)volume_slot;
                }
                if (c->SrvSlots[slot] != op.Idx[0].Imm)
                {
                    uint32_t dim = (tok >> 11) & 0x1Fu;
                    if (opcode != SM4_OP_DCL_RESOURCE || dim <= SM4_RES_DIM_BUFFER ||
                        c->ResDim[slot] != dim || c->SrvKind[slot] != RES_KIND_TYPED)
                    {
                        ctx_fail(c, "Incompatible resource declarations sharing VS t%u", slot);
                        return -1;
                    }
                    break;
                }
                if (opcode == SM4_OP_DCL_RESOURCE)
                {
                    c->ResDim[slot] = (tok >> 11) & 0x1Fu;
                    c->SrvKind[slot] = RES_KIND_TYPED;
                }
                else
                {
                    int structured = opcode == SM5_OP_DCL_RESOURCE_STRUCTURED;
                    if (structured && pos == inst_end)
                    {
                        ctx_fail(c, "Missing structured resource stride");
                        return -1;
                    }
                    c->ResDim[slot] = SM4_RES_DIM_BUFFER;
                    c->SrvKind[slot] = structured ? RES_KIND_STRUCTURED : RES_KIND_RAW;
                    c->SrvStride[slot] = structured ? stream[pos] : 0u;
                }
                break;
            }

            case SM5_OP_DCL_HS_FORK_INSTANCES:
            case SM5_OP_DCL_HS_JOIN_INSTANCES:
            {
                if (c->HsPhase != (opcode == SM5_OP_DCL_HS_FORK_INSTANCES ? HS_PHASE_FORK : HS_PHASE_JOIN) ||
                    inst_end - pos != 1u || !stream[pos] || stream[pos] > MAX_HS_PHASE_INSTANCES)
                {
                    ctx_fail(c, "Invalid hull shader phase instance count");
                    return -1;
                }
                c->HsInstanceCount = stream[pos];
                break;
            }

            case SM5_OP_DCL_THREAD_GROUP:
            {
                if (pos + 3u > inst_end)
                {
                    ctx_fail(c, "Truncated dcl_thread_group");
                    return -1;
                }
                c->ThreadGroupSize[0] = stream[pos + 0u];
                c->ThreadGroupSize[1] = stream[pos + 1u];
                c->ThreadGroupSize[2] = stream[pos + 2u];
                if (c->ThreadGroupSize[0] == 0u || c->ThreadGroupSize[1] == 0u ||
                    c->ThreadGroupSize[2] == 0u ||
                    (uint64_t)c->ThreadGroupSize[0] * c->ThreadGroupSize[1] * c->ThreadGroupSize[2] > 1024u)
                {
                    ctx_fail(c, "Invalid dcl_thread_group (%u,%u,%u)",
                             c->ThreadGroupSize[0], c->ThreadGroupSize[1], c->ThreadGroupSize[2]);
                    return -1;
                }
                break;
            }

            case SM5_OP_DCL_UAV_TYPED:
            case SM5_OP_DCL_UAV_RAW:
            case SM5_OP_DCL_UAV_STRUCTURED:
            {
                DXBC_OPERAND op;
                uint32_t kind = opcode == SM5_OP_DCL_UAV_TYPED ? RES_KIND_TYPED :
                                opcode == SM5_OP_DCL_UAV_RAW ? RES_KIND_RAW : RES_KIND_STRUCTURED;
                uint32_t dim = kind == RES_KIND_TYPED ? (tok >> 11) & 0x1fu : SM4_RES_DIM_BUFFER;
                uint32_t stride, slot;

                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                slot = op.Idx[0].Imm;
                stride = kind == RES_KIND_STRUCTURED && pos < inst_end ? stream[pos] : 0u;
                if (c->Stage == PS4_GCN_STAGE_VS || c->Stage == PS4_GCN_STAGE_GS || c->Stage == PS4_GCN_STAGE_HS)
                {
                    ctx_fail(c, "Unsupported vertex, hull or geometry UAV declaration");
                    return -1;
                }
                if (c->Stage == PS4_GCN_STAGE_PS)
                {
                    uint32_t type = kind == RES_KIND_TYPED && pos < inst_end ? stream[pos] & 0xfu :
                                    kind == RES_KIND_RAW ? PS4_GCN_PS_UAV_RAW : PS4_GCN_PS_UAV_STRUCTURED;

                    if ((stream[0] & 0xffu) != 0x50u || op.RegType != SM5_RT_UAV || op.Order != 1u ||
                        op.Idx[0].HasRel || slot >= MAX_UAVS || c->PsUavs[slot].Type ||
                        !((PS_UAV_DIMS >> dim) & 1u) || (tok & 0x00020000u) || /* ROV */
                        (kind != RES_KIND_STRUCTURED && (tok & 0x00800000u)) || /* Counter */
                        (kind == RES_KIND_STRUCTURED && (stride < 4u || stride > 2048u || (stride & 3u))) ||
                        (kind == RES_KIND_TYPED && (type < PS4_GCN_PS_UAV_UNORM || type > PS4_GCN_PS_UAV_FLOAT)))
                    {
                        ctx_fail(c, "Unsupported pixel UAV declaration for u%u", slot);
                        return -1;
                    }
                    c->PsUavs[slot].Dim = (uint8_t)dim;
                    c->PsUavs[slot].Type = (uint8_t)type;
                    c->PsUavs[slot].Stride = (uint16_t)stride;
                }
                if (op.Order >= 1u && slot < MAX_UAVS && (kind != RES_KIND_STRUCTURED || pos < inst_end))
                {
                    c->UsedUavMask |= 1u << slot;
                    c->UavDim[slot] = dim;
                    c->UavKind[slot] = kind;
                    c->UavStride[slot] = stride;
                }
                break;
            }

            case SM5_OP_DCL_TGSM_RAW:
            {
                DXBC_OPERAND op;
                uint32_t g_id, byte_cnt, aligned;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                if (op.Order < 1u || pos >= inst_end)
                {
                    ctx_fail(c, "Malformed dcl_tgsm_raw");
                    return -1;
                }
                g_id = op.Idx[0].Imm;
                byte_cnt = stream[pos];
                if (g_id >= MAX_TGSMS)
                {
                    ctx_fail(c, "TGSM g%u exceeds max %u", g_id, MAX_TGSMS);
                    return -1;
                }
                aligned = (byte_cnt + 3u) & ~3u;
                if (c->LdsBytes + aligned > MAX_LDS_BYTES)
                {
                    ctx_fail(c, "TGSM LDS budget exceeded (%u + %u > %u)",
                             c->LdsBytes, aligned, MAX_LDS_BYTES);
                    return -1;
                }
                c->TgsmDeclared[g_id] = 1;
                c->TgsmOffset[g_id]   = c->LdsBytes;
                c->TgsmStride[g_id]   = 0u;
                c->TgsmSize[g_id]     = aligned;
                c->LdsBytes          += aligned;
                break;
            }

            case SM5_OP_DCL_TGSM_STRUCTURED:
            {
                DXBC_OPERAND op;
                uint32_t g_id, stride, count, aligned;
                uint64_t total;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                if (op.Order < 1u || pos + 2u > inst_end)
                {
                    ctx_fail(c, "Malformed dcl_tgsm_structured");
                    return -1;
                }
                g_id   = op.Idx[0].Imm;
                stride = stream[pos + 0u];
                count  = stream[pos + 1u];
                if (g_id >= MAX_TGSMS)
                {
                    ctx_fail(c, "TGSM g%u exceeds max %u", g_id, MAX_TGSMS);
                    return -1;
                }
                total = (uint64_t)stride * (uint64_t)count;
                if (total > MAX_LDS_BYTES)
                {
                    ctx_fail(c, "TGSM g%u size %llu exceeds LDS max %u",
                             g_id, (unsigned long long)total, MAX_LDS_BYTES);
                    return -1;
                }
                aligned = ((uint32_t)total + 3u) & ~3u;
                if (c->LdsBytes + aligned > MAX_LDS_BYTES)
                {
                    ctx_fail(c, "TGSM LDS budget exceeded (%u + %u > %u)",
                             c->LdsBytes, aligned, MAX_LDS_BYTES);
                    return -1;
                }
                c->TgsmDeclared[g_id] = 1;
                c->TgsmOffset[g_id]   = c->LdsBytes;
                c->TgsmStride[g_id]   = stride;
                c->TgsmSize[g_id]     = aligned;
                c->LdsBytes          += aligned;
                break;
            }

            case SM4_OP_DCL_INPUT:
            case SM4_OP_DCL_INPUT_SGV:
            case SM4_OP_DCL_INPUT_SIV:
            case SM4_OP_DCL_INPUT_PS:
            case SM4_OP_DCL_INPUT_PS_SGV:
            case SM4_OP_DCL_INPUT_PS_SIV:
            {
                DXBC_OPERAND op;
                uint32_t interp = (tok >> 11) & 0xFu;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                if (c->TessLayout)
                {
                    if (declare_tess_input(c, &op) != 0)
                        return -1;
                }
                else if (op.RegType == SM5_RT_THREAD_ID_IN_GROUP_FLAT)
                {
                    c->CsUsesFlattenedId = 1u;
                }
                else if (op.RegType == SM4_RT_PRIMID && c->Stage == PS4_GCN_STAGE_PS)
                {
                    c->PsReadsPrimitiveId = 1u;
                }
                else if (op.RegType == SM4_RT_INPUT && op.Order >= 1u)
                {
                    /* GS inputs are v[vertex count][register]. */
                    uint32_t r = op.Idx[c->Stage == PS4_GCN_STAGE_GS && op.Order > 1u].Imm;
                    if (r < MAX_IO_REGS)
                    {
                        int has_sysval = (opcode == SM4_OP_DCL_INPUT_SGV ||
                                          opcode == SM4_OP_DCL_INPUT_SIV ||
                                          opcode == SM4_OP_DCL_INPUT_PS_SGV ||
                                          opcode == SM4_OP_DCL_INPUT_PS_SIV) && pos < inst_end;
                        uint32_t sysval = has_sysval ? stream[pos] & 0xFFFFu : PS4_SV_UNDEFINED;
                        /* These are what the VS passed on, so they arrive like any other input. */
                        if (c->Stage == PS4_GCN_STAGE_GS &&
                            (sysval == PS4_SV_VERTEX_ID || sysval == PS4_SV_INSTANCE_ID))
                            has_sysval = 0;
                        c->Inputs[r].Declared = 1;
                        c->Inputs[r].Mask |= (op.WriteMask & 0xFu);
                        if (c->Stage == PS4_GCN_STAGE_PS && sysval == PS4_SV_SAMPLE_INDEX)
                        {
                            c->Inputs[r].SampleIndexMask |= op.WriteMask & 0xFu;
                            break;
                        }
                        if (c->Stage == PS4_GCN_STAGE_PS && sysval == PS4_SV_PRIMITIVE_ID)
                        {
                            c->Inputs[r].PrimitiveIdMask |= op.WriteMask & 0xFu;
                            c->PsReadsPrimitiveId = 1u;
                            break;
                        }
                        if (opcode == SM4_OP_DCL_INPUT_PS ||
                            opcode == SM4_OP_DCL_INPUT_PS_SGV ||
                            opcode == SM4_OP_DCL_INPUT_PS_SIV)
                        {
                            c->Inputs[r].InterpMode = interp;
                        }
                        if (has_sysval)
                            c->Inputs[r].SysVal = sysval;
                    }
                }
                break;
            }

            case SM5_OP_DCL_STREAM:
                output_stream = stream[inst_end - 1u];
                break;

            case SM4_OP_DCL_OUTPUT:
            case SM4_OP_DCL_OUTPUT_SGV:
            case SM4_OP_DCL_OUTPUT_SIV:
            {
                DXBC_OPERAND op;
                if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                    return -1;
                if (c->Stage == PS4_GCN_STAGE_HS)
                {
                    const uint32_t sysval = opcode != SM4_OP_DCL_OUTPUT && pos < inst_end ? stream[pos] : PS4_SV_UNDEFINED;

                    if (declare_hs_output(c, &op, sysval) != 0)
                        return -1;
                }
                else if (op.RegType == SM4_RT_OUTPUT && op.Order >= 1u)
                {
                    uint32_t r = op.Idx[0].Imm;
                    if (r < MAX_IO_REGS)
                    {
                        uint32_t sysval = PS4_SV_UNDEFINED;
                        if ((opcode == SM4_OP_DCL_OUTPUT_SGV ||
                             opcode == SM4_OP_DCL_OUTPUT_SIV) && pos < inst_end &&
                            (c->Stage != PS4_GCN_STAGE_GS || output_stream == c->GsExportStream))
                            sysval = stream[pos] & 0xFFFFu;
                        declare_output(c, r, op.WriteMask & 0xFu, sysval);
                    }
                }
                else if (op.RegType == SM5_RT_DEPTHOUT_GE || op.RegType == SM5_RT_DEPTHOUT_LE)
                {
                    if (c->Stage != PS4_GCN_STAGE_PS || (stream[0] & 0xffu) < 0x50u ||
                        op.Order != 0u || op.NumComps != 1u)
                    {
                        ctx_fail(c, "Conservative depth requires a scalar pixel shader model 5 output");
                        return -1;
                    }
                    c->UsesDepthOut = 1u;
                }
                else if (op.RegType == SM4_RT_DEPTHOUT)
                {
                    c->UsesDepthOut = 1u;
                }
                else if (op.RegType == SM4_RT_COVERAGEOUT)
                {
                    if (c->Stage != PS4_GCN_STAGE_PS || (stream[0] & 0xffu) < 0x41u || op.Order != 0u)
                    {
                        ctx_fail(c, "oMask requires pixel shader model 4.1 or higher");
                        return -1;
                    }
                    c->UsesCoverageOut = 1u;
                }
                break;
            }

            default:
            {
                /* Executable instruction: track CF and operand usage */
                uint32_t op_idx = 0u;
                if (opcode == SM4_OP_DISCARD)
                    c->UsesKill = 1u;
                else if (opcode == SM4_OP_IF || opcode == SM4_OP_LOOP || opcode == SM4_OP_SWITCH)
                {
                    uint32_t sgprs = opcode == SM4_OP_SWITCH ? 8u : 4u;
                    cf_depth++;
                    if (opcode == SM4_OP_LOOP)
                        c->LoopDepth++;
                    cf_sgprs += sgprs;
                    if (cf_sgprs > c->MaxCfSgprs)
                        c->MaxCfSgprs = cf_sgprs;
                }
                else if (opcode == SM4_OP_ENDIF || opcode == SM4_OP_ENDLOOP || opcode == SM4_OP_ENDSWITCH)
                {
                    if (opcode == SM4_OP_ENDLOOP && c->LoopDepth > 0u)
                        c->LoopDepth--;
                    if (cf_depth > 0u)
                    {
                        cf_sgprs -= (opcode == SM4_OP_ENDSWITCH) ? 8u : 4u;
                        cf_depth--;
                    }
                }
                else if (opcode == SM4_OP_CONTINUE || opcode == SM4_OP_CONTINUEC)
                    c->UsesLoopContinue = 1u;
                else if (!c->LabelCount && (opcode == SM4_OP_RETC ||
                         (opcode == SM4_OP_RET && (cf_depth > 0u || inst_start != last_inst_pos))))
                    c->UsesEarlyRet = 1u;

                if (c->Stage == PS4_GCN_STAGE_PS &&
                    (opcode == SM4_OP_DERIV_RTX || opcode == SM4_OP_DERIV_RTY ||
                     opcode == SM4_OP_DERIV_RTX_COARSE || opcode == SM4_OP_DERIV_RTX_FINE ||
                     opcode == SM4_OP_DERIV_RTY_COARSE || opcode == SM4_OP_DERIV_RTY_FINE ||
                     opcode == SM4_OP_SAMPLE || opcode == SM4_OP_SAMPLE_B ||
                     opcode == SM4_OP_SAMPLE_C || opcode == SM4_OP_LOD))
                {
                    c->NeedsWqm = 1u;
                }

                if (opcode == SM5_OP_FCALL)
                {
                    DXBC_OPERAND op;
                    if (pos + 1u > inst_end)
                    {
                        ctx_fail(c, "Malformed SM5 interface function call");
                        return -1;
                    }
                    ++pos; /* Call-site index is part of the opcode payload. */
                    if (decode_operand(stream, inst_end, &pos, &op, c) != 0 ||
                        pos != inst_end || op.RegType != SM5_RT_FUNCTION_POINTER ||
                        op.Order < 1u)
                    {
                        ctx_fail(c, "Invalid SM5 interface function pointer operand");
                        return -1;
                    }
                    note_operand_usage(c, &op, 1);
                    break;
                }

                while (pos < inst_end)
                {
                    DXBC_OPERAND op;
                    if (decode_operand(stream, inst_end, &pos, &op, c) != 0)
                        return -1;
                    note_operand_usage(c, &op, is_source_operand(opcode, op_idx));
                    if (c->Failed)
                        return -1;
                    if ((opcode == SM5_OP_EVAL_SNAPPED || ps_eval_uses_sample_offset(c, opcode)) &&
                        op_idx == 1u &&
                        op.RegType == SM4_RT_INPUT && op.Order == 1u && op.Idx[0].Imm < MAX_IO_REGS)
                        c->PsSnappedInputs |= 1u << op.Idx[0].Imm;
                    if (opcode == SM5_OP_EVAL_CENTROID && ps_has_distinct_sample_positions(c) &&
                        op_idx == 1u && op.RegType == SM4_RT_INPUT && op.Order == 1u &&
                        op.Idx[0].Imm < MAX_IO_REGS)
                        c->PsCentroidInputs |= 1u << op.Idx[0].Imm;
                    op_idx++;
                }
                break;
            }
        }

        previous = opcode;
        pos = inst_end;
    }

    if (c->LabelCount && (cf_depth || previous != SM4_OP_RET))
    {
        ctx_fail(c, "Unterminated DXBC subroutine");
        return -1;
    }

    if (c->ForceEarlyDepthStencil)
    {
        if (c->Stage != PS4_GCN_STAGE_PS)
        {
            ctx_fail(c, "Forced early depth/stencil requires a pixel shader");
            return -1;
        }
        /* D3D11.3 section 16.12.1: raster depth has already been tested and written. */
        c->UsesDepthOut = 0u;
    }

    /* Check VS InputLayout usage */
    if (c->Stage == PS4_GCN_STAGE_VS && c->InputLayout && c->InputElementCount > 0u)
    {
        for (i = 0u; i < c->InputElementCount; ++i)
        {
            const PS4_GCN_INPUT_ELEMENT *el = &c->InputLayout[i];
            if (el->InputSlot < PS4_3D_MAX_WDDM_VBS)
                c->UsedVbMask |= (1u << el->InputSlot);
            if (el->InputSlotClass != 0u)
                c->UsesInstanceId = 1u;
            if (el->InputRegister < MAX_IO_REGS)
                c->Inputs[el->InputRegister].Declared = 1;
        }
    }

    /* Inspect system values & PS interpolation modes */
    for (i = 0u; i < MAX_IO_REGS; ++i)
    {
        if (!c->Inputs[i].Declared)
            continue;
        if (c->Stage == PS4_GCN_STAGE_VS)
        {
            if (c->Inputs[i].SysVal == PS4_SV_VERTEX_ID)
                c->UsesVertexId = 1u;
            else if (c->Inputs[i].SysVal == PS4_SV_INSTANCE_ID)
                c->UsesInstanceId = 1u;
        }
        else if (c->Stage == PS4_GCN_STAGE_PS)
        {
            if (c->Inputs[i].SysVal == PS4_SV_POSITION)
                c->PsReadsPos = 1u;
            else if (c->Inputs[i].SysVal == PS4_SV_IS_FRONT_FACE)
                c->PsReadsFrontFace = 1u;
            else
            {
                int linear = ps_interp_noperspective(&c->Inputs[i]);
                int centroid = ps_interp_at_centroid(c, &c->Inputs[i]) ||
                               (c->Inputs[i].InterpMode != 1u && (c->PsCentroidInputs & (1u << i)));

                if (ps_interp_at_sample(c, &c->Inputs[i]))
                {
                    if (linear)
                        c->PsNeedsLinearSample = 1u;
                    else
                        c->PsNeedsPerspSample = 1u;
                }
                if (centroid)
                {
                    if (linear)
                        c->PsNeedsLinearCentroid = 1u;
                    else
                        c->PsNeedsPerspCentroid = 1u;
                }
                if (linear && (!ps_interp_at_sample(c, &c->Inputs[i]) || centroid ||
                               (c->PsSnappedInputs & (1u << i))))
                    c->PsNeedsLinearInterp = 1u;
            }

            if ((c->PsSnappedInputs & (1u << i)) && c->Inputs[i].InterpMode != 1u)
            {
                if (ps_interp_noperspective(&c->Inputs[i]))
                    c->PsSnappedLinear = 1u;
                else
                    c->PsSnappedPersp = 1u;
                c->NeedsWqm = 1u;
            }
        }
    }

    if (c->Stage == PS4_GCN_STAGE_CS &&
        (c->ThreadGroupSize[0] == 0u || c->ThreadGroupSize[1] == 0u || c->ThreadGroupSize[2] == 0u))
    {
        c->ThreadGroupSize[0] = 1u;
        c->ThreadGroupSize[1] = 1u;
        c->ThreadGroupSize[2] = 1u;
    }

    if (c->NumTemps > (c->Layout == GCN_LAYOUT_FIXED ? MAX_FIXED_TEMPS : MAX_TEMPS))
    {
        if (c->NumTemps <= MAX_TEMPS)
            note_over_budget(c);
        ctx_fail(c, "Shader requires %u temp registers (max %u)", c->NumTemps,
                 c->Layout == GCN_LAYOUT_FIXED ? MAX_FIXED_TEMPS : MAX_TEMPS);
        return -1;
    }

    return 0;
}

/* ============================================================================
 * VGPR & SGPR Layout Allocation
 * ============================================================================ */

/* GFX6-8 legacy GS input VGPRs (Mesa radeonsi si_shader.c): vertex offsets 0
 * and 1, primitive ID, vertex offsets 2..5, then the GS instance ID. */
#define GS_PRIMITIVE_ID_VGPR    2u
#define DS_PRIMITIVE_ID_VGPR    3u
#define GS_INSTANCE_ID_VGPR     7u

static uint32_t
gs_vertex_offset_vgpr(uint32_t vertex)
{
    return vertex < 2u ? vertex : vertex + 1u;
}

static int
ds_loads_primitive_id(const GCN_CTX *c)
{
    return c->TessReadsPrimitiveId || (c->Options & PS4_GCN_COMPILE_VS_PRIMITIVE_ID);
}

/*
 * Places what does not fit into the VGPRs in scratch memory: first the largest
 * indexable arrays, which need a single access there instead of a select per
 * element, then the r# components with the fewest uses. The arrays of a hull
 * shader differ between its phases, so there they all go to scratch memory.
 */
static int
allocate_scratch_temps(GCN_CTX *c, uint32_t first_vgpr, uint32_t other_vgprs)
{
    const uint32_t components = c->NumTemps * 4u, limit = vgpr_limit(c);
    uint32_t budget, temps = 0u, needed, i;

    if (first_vgpr + other_vgprs > limit)
    {
        ctx_fail(c, "VGPR budget exceeded (%u > %u) without temporary registers", first_vgpr + other_vgprs, limit);
        return -1;
    }
    budget = limit - first_vgpr - other_vgprs;
    if (budget > GCN_SCRATCH_LAYOUT_VGPRS)
        budget = GCN_SCRATCH_LAYOUT_VGPRS;
    for (i = 0u; c->TempUse && i < components; ++i)
        temps += c->TempUse[i] != 0u;
    needed = temps;
    for (i = 0u; i < c->IdxTempCount; ++i)
        if (c->IdxTemps[i].Declared)
            needed += c->IdxTemps[i].Count * c->IdxTemps[i].Comps;
    while (needed > budget)
    {
        IDX_TEMP_DECL *largest = NULL;

        for (i = 0u; i < c->IdxTempCount; ++i)
        {
            IDX_TEMP_DECL *xt = &c->IdxTemps[i];

            if (xt->Declared && !xt->InScratch &&
                (!largest || xt->Count * xt->Comps > largest->Count * largest->Comps))
                largest = xt;
        }
        if (!largest)
            break;
        largest->InScratch = 1;
        largest->ScratchOffset = c->ScratchDwords * 4u;
        c->ScratchDwords += (largest->Count + 1u) * largest->Comps;
        needed -= largest->Count * largest->Comps;
    }
    if (needed > budget)
    {
        /* The highest use count of which some components have to go. */
        uint32_t spill = needed - budget, low = 1u, high = UINT32_MAX;

        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2u;
            uint32_t count = 0u;

            for (i = 0u; i < components; ++i)
                count += c->TempUse[i] && c->TempUse[i] <= middle;
            if (count >= spill)
                high = middle;
            else
                low = middle + 1u;
        }
        for (i = 0u; i < components; ++i)
            if (c->TempUse[i] && c->TempUse[i] < low)
            {
                c->TempLoc[i] = TEMP_IN_SCRATCH | (c->ScratchDwords++ * 4u);
                --spill;
            }
        for (i = components; spill && i-- > 0u;)
            if (c->TempUse[i] == low)
            {
                c->TempLoc[i] = TEMP_IN_SCRATCH | (c->ScratchDwords++ * 4u);
                --spill;
            }
    }
    if (c->HsIdxTempVgprs)
    {
        c->HsIdxTempBase = c->ScratchDwords * 4u;
        c->ScratchDwords += c->HsIdxTempVgprs;
        c->HsIdxTempVgprs = 0u;
    }
    if (c->ScratchDwords > MAX_SCRATCH_DWORDS)
    {
        ctx_fail(c, "Shader requires %u scratch DWORDs per lane (max %u)", c->ScratchDwords, MAX_SCRATCH_DWORDS);
        return -1;
    }
    return 0;
}

/* Gives every used r# component its own VGPR, in register order. */
static int
allocate_compact_temps(GCN_CTX *c, uint32_t *next_v, uint32_t other_vgprs)
{
    uint32_t i;

    if (c->NumTemps && !(c->TempLoc = malloc(c->NumTemps * 4u * sizeof(*c->TempLoc))))
    {
        ctx_fail(c, "Out of memory placing temporary registers");
        return -1;
    }
    for (i = 0u; i < c->NumTemps * 4u; ++i)
        c->TempLoc[i] = TEMP_UNUSED;
    if (c->Layout == GCN_LAYOUT_SCRATCH && allocate_scratch_temps(c, *next_v, other_vgprs) != 0)
        return -1;
    for (i = 0u; i < c->NumTemps * 4u; ++i)
        if (c->TempUse && c->TempUse[i] && c->TempLoc[i] == TEMP_UNUSED)
            c->TempLoc[i] = (*next_v)++;
    return 0;
}

static int
allocate_registers(GCN_CTX *c)
{
    uint32_t next_v = 0u;
    uint32_t i;

    for (i = 0u; i < MAX_IO_REGS; ++i)
    {
        c->Inputs[i].AttrIdx = -1;
        c->Inputs[i].VgprBase = -1;
        memset(c->Inputs[i].GsVgprBase, 0xff, sizeof(c->Inputs[i].GsVgprBase));
        c->Outputs[i].AttrIdx = -1;
        c->Outputs[i].VgprBase = -1;
    }

    if (c->Stage == PS4_GCN_STAGE_VS)
    {
        c->MaxSgprUsed = 15u; /* s[0..15] USER_DATA */
        c->VsVertexIdVgpr = 0u;
        c->VsInstanceIdVgpr = 3u;
        next_v = c->UsesInstanceId ? 4u : (c->Options & PS4_GCN_COMPILE_VS_PRIMITIVE_ID) ? 3u :
                 c->LsLayout ? 2u : 1u;
        if (is_domain_shader(c))
        {
            c->MaxSgprUsed = c->DsAsEs ? SGPR_DS_ES_RING_OFFSET : c->DsOffchipSgpr;
            c->TessPatchVgpr = 2u;
            next_v = ds_loads_primitive_id(c) ? DS_PRIMITIVE_ID_VGPR + 1u : 3u;
            c->DsPointBaseVgpr = next_v++;
            c->DsPatchBaseVgpr = next_v++;
            c->DsDomainWVgpr = next_v++;
        }
        touch_vgpr(c, next_v - 1u);

        /* Allocate VGPRs for declared VS inputs */
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Inputs[i].Declared)
                continue;
            c->Inputs[i].VgprBase = (int)next_v;
            next_v += 4u;
        }

        /* Assign VS outputs: SV_Position -> pos0, others -> param0..N-1 */
        c->ParamCount = 0u;
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Outputs[i].Declared)
                continue;
            c->Outputs[i].VgprBase = (int)next_v;
            next_v += 4u;
            if (c->Outputs[i].SysVal != PS4_SV_POSITION && !(c->NoParamMask & (1u << i)))
            {
                uint32_t slot;
                if (c->ParamCount >= PS4_GCN_MAX_INTERP_PARAMS)
                {
                    ctx_fail(c, "VS exports more than %u parameters", PS4_GCN_MAX_INTERP_PARAMS);
                    return -1;
                }
                slot = c->ParamCount++;
                c->Outputs[i].AttrIdx = (int)slot;
                c->ParamRegMap[slot] = (uint8_t)i;
            }
        }
        if (c->Options & PS4_GCN_COMPILE_VS_PRIMITIVE_ID)
        {
            if (c->ParamCount >= PS4_GCN_MAX_INTERP_PARAMS)
            {
                ctx_fail(c, "No VS parameter slot for primitive ID");
                return -1;
            }
            c->ParamRegMap[c->ParamCount++] = PS4_GCN_PARAM_PRIMITIVE_ID;
        }
        else if (c->GsPrimitiveIdOut)
        {
            /* The PS interpolates a scalar primitive ID from its own slot. */
            if (c->ParamCount >= PS4_GCN_MAX_INTERP_PARAMS)
            {
                ctx_fail(c, "No copy VS parameter slot for primitive ID");
                return -1;
            }
            c->ParamRegMap[c->ParamCount++] = PS4_GCN_PARAM_PRIMITIVE_ID;
        }
    }
    else if (c->Stage == PS4_GCN_STAGE_PS)
    {
        c->MaxSgprUsed = 16u; /* s[0..15] USER_DATA + s16 SPI prim_mask */

        /* AMD GFX7 SPI_PS_INPUT_ENA: enabled I/J pairs pack in bit order. */
        c->PsInputEna = PS4_PS_IN_PERSP_CENTER;
        next_v = 0u;
        if (c->PsNeedsPerspSample)
        {
            c->PsInputEna |= PS4_PS_IN_PERSP_SAMPLE;
            c->PsPerspSampleVgpr = next_v;
            next_v += 2u;
        }
        c->PsPerspIVgpr = next_v++;
        c->PsPerspJVgpr = next_v++;
        if (c->PsNeedsPerspCentroid)
        {
            c->PsInputEna |= PS4_PS_IN_PERSP_CENTROID;
            c->PsPerspCentroidVgpr = next_v;
            next_v += 2u;
        }

        if (c->PsNeedsLinearSample)
        {
            c->PsInputEna |= PS4_PS_IN_LINEAR_SAMPLE;
            c->PsLinSampleVgpr = next_v;
            next_v += 2u;
        }
        if (c->PsNeedsLinearInterp)
        {
            c->PsInputEna |= PS4_PS_IN_LINEAR_CENTER;
            c->PsLinIVgpr = next_v;
            c->PsLinJVgpr = next_v + 1u;
            next_v += 2u;
        }
        if (c->PsNeedsLinearCentroid)
        {
            c->PsInputEna |= PS4_PS_IN_LINEAR_CENTROID;
            c->PsLinCentroidVgpr = next_v;
            next_v += 2u;
        }
        if (c->PsReadsPos)
        {
            c->PsInputEna |= PS4_PS_IN_POS_X | PS4_PS_IN_POS_Y |
                             PS4_PS_IN_POS_Z | PS4_PS_IN_POS_W;
            c->PsPosVgprBase = next_v;
            c->PsPosWVgpr = next_v + 3u;
            next_v += 4u;
        }
        else if (c->PsSnappedPersp)
        {
            c->PsInputEna |= PS4_PS_IN_POS_W;
            c->PsPosWVgpr = next_v++;
        }
        if (c->PsReadsFrontFace)
        {
            c->PsInputEna |= PS4_PS_IN_FRONT_FACE;
            c->PsFrontFaceVgpr = next_v;
            next_v += 1u;
        }
        if (c->Options & PS4_GCN_COMPILE_PS_MSAA_MASK)
        {
            for (i = 0u; i < MAX_IO_REGS; ++i)
                if (c->Inputs[i].SampleIndexMask)
                {
                    c->PsInputEna |= PS4_PS_IN_ANCILLARY;
                    c->PsAncillaryVgpr = next_v++;
                    break;
                }
        }
        if (c->PsReadsCoverage)
        {
            c->PsInputEna |= PS4_PS_IN_SAMPLE_COVERAGE;
            c->PsCoverageVgpr = next_v++;
        }
        touch_vgpr(c, next_v - 1u);

        /* Map PS inputs: SV_Position aliases PsPosVgprBase; non-sysvals get param0..N-1 */
        c->ParamCount = 0u;
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Inputs[i].Declared)
                continue;
            if (c->Inputs[i].SysVal == PS4_SV_POSITION)
            {
                c->Inputs[i].VgprBase = (int)c->PsPosVgprBase;
            }
            else if (c->Inputs[i].SysVal == PS4_SV_IS_FRONT_FACE ||
                     (c->Inputs[i].Mask && !(c->Inputs[i].Mask &
                       ~(c->Inputs[i].SampleIndexMask | c->Inputs[i].PrimitiveIdMask))))
            {
                c->Inputs[i].VgprBase = (int)next_v;
                next_v += 4u;
            }
            else
            {
                uint32_t attr;
                int is_flat = (c->Inputs[i].InterpMode == 1u);
                if (c->ParamCount >= PS4_GCN_MAX_INTERP_PARAMS)
                {
                    ctx_fail(c, "PS reads more than %u interpolated parameters",
                             PS4_GCN_MAX_INTERP_PARAMS);
                    return -1;
                }
                attr = c->ParamCount++;
                c->Inputs[i].AttrIdx = (int)attr;
                c->Inputs[i].VgprBase = (int)next_v;
                next_v += 4u;
                c->PsInputCntl[attr] = attr | (is_flat ? PS4_PS_CNTL_FLAT_SHADE : 0u);
                c->ParamRegMap[attr] = (uint8_t)i;
            }
        }
        if (c->PsReadsPrimitiveId)
        {
            uint32_t attr = c->ParamCount;
            if (attr >= PS4_GCN_MAX_INTERP_PARAMS)
            {
                ctx_fail(c, "No PS parameter slot for primitive ID");
                return -1;
            }
            c->PsPrimitiveIdVgpr = next_v++;
            c->PsPrimitiveIdAttr = attr;
            c->PsInputCntl[attr] = attr | PS4_PS_CNTL_FLAT_SHADE;
            c->ParamRegMap[attr] = PS4_GCN_PARAM_PRIMITIVE_ID;
            ++c->ParamCount;
        }

        /* Allocate PS outputs (o0..o7 MRT targets) */
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Outputs[i].Declared)
                continue;
            c->Outputs[i].VgprBase = (int)next_v;
            next_v += 4u;
        }
        if (c->UsesDepthOut)
        {
            c->DepthOutVgpr = next_v;
            next_v += 1u;
        }
        if (c->UsesCoverageOut)
            c->CoverageOutVgpr = next_v++;
    }
    else if (c->Stage == PS4_GCN_STAGE_HS)
    {
        c->MaxSgprUsed = SGPR_HS_FACTOR_OFFSET;
        next_v = 2u; /* v0 = patch primitive ID, v1 = packed IDs. */
        c->HsPointIdVgpr = next_v++;
        c->TessPatchVgpr = next_v++;
        c->HsInputBaseVgpr = next_v++;
        c->HsOutputBaseVgpr = next_v++;
        c->HsOutputVgprBase = next_v;
        next_v += c->HsOutputRegisters * 4u;
    }
    else if (c->Stage == PS4_GCN_STAGE_GS)
    {
        uint32_t input_vertices = c->GsInputVertices ? c->GsInputVertices : 1u;
        uint32_t vertex;
        /* Keep the preloaded VGPRs this shader reads. */
        next_v = gs_vertex_offset_vgpr(input_vertices - 1u) + 1u;
        if (c->GsReadsPrimitiveId && next_v <= GS_PRIMITIVE_ID_VGPR)
            next_v = GS_PRIMITIVE_ID_VGPR + 1u;
        if (c->GsReadsInstanceId)
            next_v = GS_INSTANCE_ID_VGPR + 1u;
        touch_vgpr(c, next_v - 1u);
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (c->Inputs[i].Declared && c->Layout == GCN_LAYOUT_FIXED)
            {
                for (vertex = 0u; vertex < input_vertices; ++vertex)
                {
                    c->Inputs[i].GsVgprBase[vertex] = (int)next_v;
                    next_v += 4u;
                }
                c->Inputs[i].VgprBase = c->Inputs[i].GsVgprBase[0];
            }
            if (c->Outputs[i].Declared)
            {
                c->Outputs[i].VgprBase = (int)next_v;
                next_v += 4u;
            }
        }
        /* Reserved for static emits too: the miniport's point probe embeds this allocation. */
        c->GsEmitOrdinalVgpr = next_v++;
        for (i = 0u; i < PS4_GCN_SO_STREAMS; ++i)
            if (c->GsStreams & (1u << i))
                c->GsStreamEmitVgpr[i] = c->GsStreams & (c->GsStreams - 1u) ?
                    next_v++ : c->GsEmitOrdinalVgpr;
    }
    else
    {
        /* Compute Shader (CS 5.0): s[0..15] USER_DATA + s[16..18] TGID.xyz;
         * v0=GTid.x, v1=GTid.y, v2=GTid.z (TIDIG_COMP_CNT = 2). */
        c->MaxSgprUsed = 18u;
        next_v = 3u;
        touch_vgpr(c, 2u);
        if (c->CsUsesFlattenedId)
            c->CsFlatIdVgpr = next_v++;
    }

    /* Allocate DXBC temp registers r0..r(NumTemps-1) */
    c->TempVgprBase = next_v;
    if (c->Layout == GCN_LAYOUT_FIXED)
        next_v += c->NumTemps * 4u;
    else
    {
        /* The VGPRs that are allocated below, and at most one for ScratchVgpr. */
        const uint32_t others = 24u + (c->HasIoIndexRange != 0u) + (c->Stage == PS4_GCN_STAGE_GS) +
                                (c->PsSnappedPersp ? 9u : 0u) + (c->PsSnappedLinear ? 6u : 0u) + c->FlowVgprs + 1u;

        if (allocate_compact_temps(c, &next_v, others) != 0)
            return -1;
    }

    /* Allocate indexable temps */
    for (i = 0u; i < c->IdxTempCount; ++i)
    {
        if (!c->IdxTemps[i].Declared || c->IdxTemps[i].InScratch)
            continue;
        c->IdxTemps[i].VgprBase = next_v;
        next_v += c->IdxTemps[i].Count * c->IdxTemps[i].Comps;
    }
    if (c->Layout != GCN_LAYOUT_SCRATCH)
    {
        c->HsIdxTempBase = next_v;
        next_v += c->HsIdxTempVgprs;
    }

    /* Allocate the fixed scratch VGPR pool before the switch selectors. */
    for (i = 0u; i < 4u; ++i)  c->ScratchRes[i]  = next_v++;
    for (i = 0u; i < 4u; ++i)  c->ScratchSrc[i]  = next_v++;
    for (i = 0u; i < 12u; ++i) c->ScratchAddr[i] = next_v++;
    for (i = 0u; i < 4u; ++i)  c->ScratchAux[i]  = next_v++;
    if (c->HasIoIndexRange)
        c->IoIndexVgpr = next_v++;
    if (c->Stage == PS4_GCN_STAGE_GS && c->Layout != GCN_LAYOUT_FIXED)
        c->GsRingVgpr = next_v++;
    if (c->ScratchDwords)
    {
        c->ScratchVgpr = next_v++;
        touch_sgpr(c, SGPR_SCRATCH_WAVE_OFFSET);
    }
    if (c->PsSnappedPersp)
    {
        c->PsSnapPerspBase = next_v;
        next_v += 9u;
    }
    if (c->PsSnappedLinear)
    {
        c->PsSnapLinearBase = next_v;
        next_v += 6u;
    }
    c->FlowVgprCursor = next_v;
    next_v += c->FlowVgprs;
    c->FlowVgprEnd = c->Layout == GCN_LAYOUT_FIXED ? vgpr_limit(c) : next_v;

    if (next_v > vgpr_limit(c))
    {
        note_over_budget(c);
        ctx_fail(c, "VGPR budget exceeded (%u > %u)", next_v, vgpr_limit(c));
        return -1;
    }

    /* Allocate global CF SGPR pairs starting at SGPR_CF_BASE (2-aligned) */
    c->SgprCfCursor = SGPR_CF_BASE;
    if (c->NeedsWqm || c->UsesKill || c->UsesEarlyRet)
    {
        c->SgprLiveMask = c->SgprCfCursor;
        c->SgprCfCursor += 2u;
    }
    if (c->UsesEarlyRet)
    {
        c->SgprNotRetMask = c->SgprCfCursor;
        c->SgprCfCursor += 2u;
    }
    if (c->CbSlots[4] == 4u && c->Layout != GCN_LAYOUT_SCRATCH &&
        c->SgprCfCursor + c->MaxCfSgprs <= SGPR_PERSISTENT_CB4 &&
        c->LabelCount == 0u)
    {
        c->PersistentCb4Sgpr = SGPR_PERSISTENT_CB4;
        touch_sgpr_range(c, c->PersistentCb4Sgpr, 4u);
    }

    return 0;
}

/* ============================================================================
 * Descriptor Helpers (4-SGPR Aligned Access for CB / VB / SRV / Sampler)
 * ============================================================================ */

/* GS keeps its ring descriptors in s[0:7], ahead of the table pointer. */
static uint32_t
table_ptr_sgpr(const GCN_CTX *c)
{
    return c->Stage == PS4_GCN_STAGE_GS ? SGPR_GS_TBL_PTR : SGPR_TBL_PTR;
}

static void
load_srv_table(GCN_CTX *c, uint32_t op, uint32_t dst, uint32_t byte_offset);

static uint32_t
get_cb_sgpr(GCN_CTX *c, uint32_t slot)
{
    if (slot == 0u)
        return SGPR_CB0_ALIGNED;
    if (slot < MAX_CBS)
    {
        uint32_t dst = slot == 4u && c->PersistentCb4Sgpr
            ? c->PersistentCb4Sgpr
            : (c->Stage == PS4_GCN_STAGE_VS) ? SGPR_TMP_DESC4 : SGPR_TMP_DESC8;
        uint32_t byte_offset;
        if (slot == 4u && c->PersistentCb4Sgpr)
            return c->PersistentCb4Sgpr;
        if (c->CachedCbSlot == slot)
            return dst;
        if (slot < 4u)
            byte_offset = slot * 16u;
        else if (c->Stage == PS4_GCN_STAGE_VS)
            byte_offset = PS4_VS_TBL_CB_EXT_BYTES + (slot - 4u) * 16u;
        else if (c->Stage == PS4_GCN_STAGE_CS)
            byte_offset = PS4_CS_TBL_CB_EXT_BYTES + (slot - 4u) * 16u;
        else
            byte_offset = PS4_PS_TBL_CB_EXT_BYTES + (slot - 4u) * 16u;
        load_srv_table(c, SMRD_LOAD_DWORDX4, dst, byte_offset);
        c->CachedCbSlot = slot;
        return dst;
    }
    return SGPR_CB0_ALIGNED;
}

static uint32_t srv_desc_offset(const GCN_CTX *c, uint32_t slot);
static uint32_t srv_dim_offset(const GCN_CTX *c, uint32_t slot);

/* Table offset of the stride of a vertex buffer that has no SGPR for it. */
static uint32_t
vb_stride_offset(const GCN_CTX *c, uint32_t slot)
{
    return slot < PS4_3D_MAX_WDDM_VBS ? PS4_VS_TBL_VB_STRIDE_BYTES(slot) : srv_dim_offset(c, slot);
}

static uint32_t
get_vb_sgpr(GCN_CTX *c, uint32_t slot)
{
    if (slot == 0u)
        return SGPR_VB0_ALIGNED;
    if (slot < PS4_3D_MAX_VBS)
    {
        c->CachedCbSlot = UINT32_MAX;
        emit_smrd(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC4, table_ptr_sgpr(c), 1u,
                  PS4_VS_TBL_VB_BYTES(slot) / 4u);
        emit_waitcnt(c, WAITCNT_LGKM0);
        return SGPR_TMP_DESC4;
    }
    if (slot < PS4_3D_MAX_WDDM_VBS)
    {
        c->CachedCbSlot = UINT32_MAX;
        load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC4,
                       PS4_VS_TBL_VB_BYTES(slot));
        return SGPR_TMP_DESC4;
    }
    if (slot >= PS4_GCN_FIRST_VB_SRV && slot < PS4_3D_SRV_SLOTS)
    {
        c->CachedCbSlot = UINT32_MAX;
        load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC4, srv_desc_offset(c, slot));
        return SGPR_TMP_DESC4;
    }
    return SGPR_VB0_ALIGNED;
}

static uint32_t
srv_table_bias(const GCN_CTX *c)
{
    return c->Stage == PS4_GCN_STAGE_VS ? PS4_VS_TO_PS_TBL_BYTES : 0u;
}

/* Block of slots 16..127, from the table pointer of the stage. */
static uint32_t
srv_block_offset(const GCN_CTX *c)
{
    switch (c->Stage)
    {
        case PS4_GCN_STAGE_VS: return PS4_3D_VS_TBL_SRV_BLOCK;
        case PS4_GCN_STAGE_CS: return PS4_3D_CS_TBL_SRV_BLOCK;
        case PS4_GCN_STAGE_GS: return PS4_3D_GS_TBL_SRV_BLOCK;
        case PS4_GCN_STAGE_HS: return PS4_3D_HS_TBL_SRV_BLOCK;
        default:               return PS4_3D_PS_TBL_SRV_BLOCK;
    }
}

static uint32_t
srv_desc_offset(const GCN_CTX *c, uint32_t slot)
{
    if (c->VsSrvTableOffset)
        return c->VsSrvTableOffset + slot * 32u;
    if (slot >= PS4_GCN_BASE_SRVS)
        return PS4_3D_SRV_BLOCK_DESC(srv_block_offset(c), slot);
    if (slot < 8u)
        return srv_table_bias(c) + PS4_PS_TBL_SRV_DW(slot) * 4u;
    return (c->Stage == PS4_GCN_STAGE_CS ? PS4_CS_TBL_SRV_EXT_BYTES
                                           : srv_table_bias(c) + PS4_PS_TBL_SRV_EXT_BYTES) +
           (slot - 8u) * 32u;
}

static uint32_t
srv_dim_offset(const GCN_CTX *c, uint32_t slot)
{
    if (c->VsSrvTableOffset)
        return c->VsSrvTableOffset + PS4_VS_SRV_DIM_OFFSET + slot * 16u;
    if (slot >= PS4_GCN_BASE_SRVS)
        return PS4_3D_SRV_BLOCK_DIM(srv_block_offset(c), slot);
    if (slot < 8u)
        return srv_table_bias(c) + PS4_PS_TBL_DIM_DW(slot) * 4u;
    return (c->Stage == PS4_GCN_STAGE_CS ? PS4_CS_TBL_DIM_EXT_BYTES
                                           : srv_table_bias(c) + PS4_PS_TBL_DIM_EXT_BYTES) +
           (slot - 8u) * 16u;
}

static void
load_srv_table(GCN_CTX *c, uint32_t op, uint32_t dst, uint32_t byte_offset)
{
    if (byte_offset / 4u <= 0xffu)
        emit_smrd(c, op, dst, table_ptr_sgpr(c), 1u, byte_offset / 4u);
    else
    {
        /* SMRD immediate offsets are dwords; register offsets are bytes. */
        emit_sop1_lit(c, SOP1_MOV_B32, SGPR_SCRATCH0, byte_offset);
        emit_smrd(c, op, dst, table_ptr_sgpr(c), 0u, SGPR_SCRATCH0);
    }
    emit_waitcnt(c, WAITCNT_LGKM0);
}

/* An image instruction with an all-zero descriptor, that of an unbound slot, can hang GFX7. Any
 * image type prevents that (null_texture_descriptor in si_descriptors.c of Mesa), and all of
 * them have bit 31 of the fourth word set. */
static void
emit_image_type(GCN_CTX *c, uint32_t desc)
{
    emit_sop1(c, SOP1_BITSET1_B32, desc + 3u, GCN_SRC_ZERO + 31u);
}

/* An fcall body that is not selected may have parts in front of the call, where they read
 * through the instance of another class. Their result is unused, but a buffer descriptor in an
 * image instruction or the reverse could fault: replace it with the null descriptor. */
static void
emit_linked_srv_guard(GCN_CTX *c, uint32_t desc, int image)
{
    uint32_t i;

    if (!c->PointerData)
        return;
    /* SCC: the type of an image, see emit_image_type(). */
    emit_sop2(c, SOP2_LSHR_B32, SGPR_SCRATCH0, desc + 3u, GCN_SRC_ZERO + 31u);
    for (i = 0u; i < (image ? 8u : 4u); i += 2u)
        emit_sop2(c, SOP2_CSELECT_B64, desc + i, image ? desc + i : GCN_SRC_ZERO, image ? GCN_SRC_ZERO : desc + i);
}

static int
is_image_srv(const GCN_CTX *c, uint32_t slot)
{
    return c->SrvKind[slot] == RES_KIND_TYPED && c->ResDim[slot] > SM4_RES_DIM_BUFFER;
}

static uint32_t
get_srv_sgpr(GCN_CTX *c, uint32_t slot)
{
    if (c->Stage == PS4_GCN_STAGE_PS && slot == 0u)
        return SGPR_SRV0_ALIGNED;
    if (slot < MAX_SRVS)
    {
        c->CachedCbSlot = UINT32_MAX;
        load_srv_table(c, SMRD_LOAD_DWORDX8, SGPR_TMP_DESC8, srv_desc_offset(c, slot));
        emit_linked_srv_guard(c, SGPR_TMP_DESC8, is_image_srv(c, slot));
        if (is_image_srv(c, slot))
            emit_image_type(c, SGPR_TMP_DESC8);
        return SGPR_TMP_DESC8;
    }
    return SGPR_SRV0_ALIGNED;
}

static uint32_t
get_uav_sgpr(GCN_CTX *c, uint32_t slot, int is_buf)
{
    if (c->Stage == PS4_GCN_STAGE_PS)
    {
        if (slot >= MAX_UAVS || !c->PsUavs[slot].Type || is_buf != (c->UavDim[slot] == SM4_RES_DIM_BUFFER))
        {
            ctx_fail(c, "Pixel UAV u%u requires a matching declaration", slot);
            return SGPR_TMP_DESC8;
        }
        c->CachedCbSlot = UINT32_MAX;
        load_srv_table(c, is_buf ? SMRD_LOAD_DWORDX4 : SMRD_LOAD_DWORDX8, SGPR_TMP_DESC8,
                       PS4_PS_TBL_UAV_BYTES(slot));
        return SGPR_TMP_DESC8;
    }
    if (c->Stage == PS4_GCN_STAGE_CS && slot == 0u && is_buf)
        return SGPR_UAV0_ALIGNED;
    if (slot < MAX_UAVS)
    {
        c->CachedCbSlot = UINT32_MAX;
        emit_smrd(c, is_buf ? SMRD_LOAD_DWORDX4 : SMRD_LOAD_DWORDX8,
                  SGPR_TMP_DESC8, table_ptr_sgpr(c), 1u, PS4_CS_TBL_UAV_DW(slot));
        emit_waitcnt(c, WAITCNT_LGKM0);
        if (!is_buf)
            emit_image_type(c, SGPR_TMP_DESC8);
        return SGPR_TMP_DESC8;
    }
    return SGPR_UAV0_ALIGNED;
}

/* Offset of Width, Height, DepthOrArray and MipLevels; a buffer has its elements in the first. */
static uint32_t
uav_dim_offset(const GCN_CTX *c, uint32_t slot)
{
    return c->Stage == PS4_GCN_STAGE_PS ? PS4_PS_TBL_UAV_DIM_BYTES(slot) : PS4_CS_TBL_UAV_DIM_DW(slot) * 4u;
}

static int
valid_ps_uav_operand(GCN_CTX *c, const DXBC_OPERAND *op, uint32_t kind)
{
    const uint32_t slot = op->Idx[0].Imm;

    if (op->RegType == SM5_RT_UAV && op->Order == 1u && !op->Idx[0].HasRel &&
        slot < MAX_UAVS && c->PsUavs[slot].Type && c->UavKind[slot] == kind)
        return 1;
    ctx_fail(c, "Invalid pixel UAV operand u%u", slot);
    return 0;
}

/* Helper and discarded pixels run a shader that needs whole quads, but must not write memory.
 * Only the write itself stands between the two functions, and its operands come before. */
static void
begin_memory_write(GCN_CTX *c)
{
    if (c->NeedsWqm)
        emit_sop1(c, SOP1_AND_SAVEEXEC_B64, SGPR_SCRATCH0, c->SgprLiveMask);
}

/* If returned is not UINT32_MAX, that VGPR gets the value of helper there. D3D leaves the result
 * of an atomic in a helper pixel undefined, but a loop that waits for one has to end there, too. */
static void
end_memory_write(GCN_CTX *c, uint32_t returned, uint32_t helper)
{
    if (!c->NeedsWqm)
        return;
    if (returned != UINT32_MAX)
    {
        emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, SGPR_SCRATCH0, c->SgprLiveMask);
        emit_vop1(c, VOP1_MOV_B32, returned, helper);
    }
    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, SGPR_SCRATCH0);
}

static uint32_t
get_samp_sgpr(GCN_CTX *c, uint32_t slot)
{
    if (c->Stage != PS4_GCN_STAGE_VS && slot == 0u)
        return SGPR_SAMP0_ALIGNED;
    if (slot < MAX_SAMPLERS)
    {
        uint32_t byte_offset;
        if (c->Stage == PS4_GCN_STAGE_VS)
            byte_offset = PS4_VS_TBL_SAMP_BYTES + slot * 16u;
        else if (slot < 4u)
            byte_offset = PS4_PS_TBL_SAMP_DW(slot) * 4u;
        else if (c->Stage == PS4_GCN_STAGE_CS)
            byte_offset = PS4_CS_TBL_SAMP_EXT_BYTES + (slot - 4u) * 16u;
        else
            byte_offset = PS4_PS_TBL_SAMP_EXT_BYTES + (slot - 4u) * 16u;
        load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_SAMP4, byte_offset);
        return SGPR_TMP_SAMP4;
    }
    return SGPR_SAMP0_ALIGNED;
}

/* ============================================================================
 * Prologue Generation (Descriptor Alignment, VS Vertex Fetch, PS Interpolation)
 * ============================================================================ */

static void
emit_udiv_scalar_by_const(GCN_CTX *c, uint32_t vdst, uint32_t vsrc, uint32_t divisor)
{
    uint32_t va = c->ScratchAux[1];
    uint32_t vb = c->ScratchAux[2];
    if (divisor <= 1u)
    {
        emit_vop1(c, VOP1_MOV_B32, vdst, GCN_VSRC(vsrc));
        return;
    }
    if ((divisor & (divisor - 1u)) == 0u)
    {
        uint32_t shift = 0u;
        uint32_t d = divisor;
        while (d > 1u) { d >>= 1u; shift++; }
        emit_vop2_imm(c, VOP2_LSHRREV_B32, vdst, shift, vsrc);
        return;
    }
    /* Using floor(2^32/divisor) underestimates the quotient by at most one. */
    emit_v_mov_imm(c, va, (uint32_t)((UINT64_C(1) << 32u) / divisor));
    emit_vop3(c, VOP3_MUL_HI_U32, vdst, GCN_VSRC(vsrc), GCN_VSRC(va), 0u, 0u, 0u, 0u);
    emit_v_mov_imm(c, vb, divisor);
    emit_vop3(c, VOP3_MUL_LO_U32, va, GCN_VSRC(vdst), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_SUB_I32, va, GCN_VSRC(vsrc), va);
    emit_vop3(c, VOP3_CMP_GE_U32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, va, GCN_SRC_ZERO, GCN_SRC_ONE_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop2(c, VOP2_ADD_I32, vdst, GCN_VSRC(va), vdst);
}

static void
emit_vs_vertex_fetch(GCN_CTX *c, const PS4_GCN_INPUT_ELEMENT *el)
{
    uint32_t reg = el->InputRegister;
    uint32_t slot = el->InputSlot;
    uint32_t dst_base, vb_srsrc, voff, mubuf_off;
    uint32_t t0 = c->ScratchAddr[0];
    uint32_t t1 = c->ScratchAddr[1];
    uint32_t i;

    if (reg >= MAX_IO_REGS || c->Inputs[reg].VgprBase < 0 ||
        (slot >= PS4_3D_MAX_WDDM_VBS && slot < PS4_GCN_FIRST_VB_SRV) || slot >= PS4_3D_SRV_SLOTS)
        return;
    if (c->Inputs[reg].SysVal == PS4_SV_VERTEX_ID ||
        c->Inputs[reg].SysVal == PS4_SV_INSTANCE_ID)
        return;

    dst_base = (uint32_t)c->Inputs[reg].VgprBase;
    vb_srsrc = get_vb_sgpr(c, slot);
    voff = c->ScratchAux[0];

    /* Compute byte offset = idx * VbStride[slot] + AlignedByteOffset */
    if (el->InputSlotClass == 0u)
    {
        /* Fix 4 ABI v3: KMD sets VGT_INDX_OFFSET = 0 so v0 is raw vertex/index ID;
         * add BaseVertexLocation/StartVertexLocation (s10) for VB fetch only. */
        uint32_t vidx = c->ScratchAux[3];
        emit_vop2(c, VOP2_ADD_I32, vidx, SGPR_VS_BASE_VERTEX, c->VsVertexIdVgpr);
        if (slot >= PS4_3D_MAX_VBS)
            load_srv_table(c, SMRD_LOAD_DWORD, SGPR_TMP_SAMP4, vb_stride_offset(c, slot));
        emit_vop3(c, VOP3_MUL_LO_U32, voff,
                  slot < PS4_3D_MAX_VBS ? SGPR_VS_VB_STRIDE0 + slot : SGPR_TMP_SAMP4,
                  GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
    }
    else
    {
        uint32_t vidx = c->ScratchAux[3];
        if (el->InstanceStepRate == 0u)
        {
            emit_vop1(c, VOP1_MOV_B32, vidx, SGPR_VS_START_INSTANCE);
        }
        else
        {
            emit_udiv_scalar_by_const(c, vidx, c->VsInstanceIdVgpr, el->InstanceStepRate);
            emit_vop2(c, VOP2_ADD_I32, vidx, SGPR_VS_START_INSTANCE, vidx);
        }
        if (slot >= PS4_3D_MAX_VBS)
            load_srv_table(c, SMRD_LOAD_DWORD, SGPR_TMP_SAMP4, vb_stride_offset(c, slot));
        emit_vop3(c, VOP3_MUL_LO_U32, voff,
                  slot < PS4_3D_MAX_VBS ? SGPR_VS_VB_STRIDE0 + slot : SGPR_TMP_SAMP4,
                  GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
    }

    if (el->AlignedByteOffset <= 4095u)
    {
        mubuf_off = el->AlignedByteOffset;
    }
    else
    {
        emit_vop2_imm(c, VOP2_ADD_I32, voff, el->AlignedByteOffset, voff);
        mubuf_off = 0u;
    }

    /* Emit MUBUF load + DXGI format unpacking (D3D11 default unused: 0, 0, 0, 1) */
    switch (el->DxgiFormat)
    {
        case DXGI_FMT_R32G32B32A32_FLOAT:
        case DXGI_FMT_R32G32B32A32_UINT:
        case DXGI_FMT_R32G32B32A32_SINT:
            emit_mubuf(c, MUBUF_LOAD_DWORDX4, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            break;

        case DXGI_FMT_R32G32B32_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_DWORDX3, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R32G32B32_UINT:
        case DXGI_FMT_R32G32B32_SINT:
            emit_mubuf(c, MUBUF_LOAD_DWORDX3, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_v_mov_imm(c, dst_base + 3u, 1u);
            break;

        case DXGI_FMT_R32G32_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_DWORDX2, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R32G32_UINT:
        case DXGI_FMT_R32G32_SINT:
            emit_mubuf(c, MUBUF_LOAD_DWORDX2, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 1u);
            break;

        case DXGI_FMT_R32_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_DWORD, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_v_mov_imm(c, dst_base + 1u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R32_UINT:
        case DXGI_FMT_R32_SINT:
            emit_mubuf(c, MUBUF_LOAD_DWORD, dst_base, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_v_mov_imm(c, dst_base + 1u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 1u);
            break;

        case DXGI_FMT_R8G8B8A8_UNORM:
        case DXGI_FMT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FMT_B8G8R8A8_UNORM:
        case DXGI_FMT_B8G8R8X8_UNORM:
        case DXGI_FMT_B8G8R8A8_UNORM_SRGB:
        {
            static const uint32_t rgba_bits[4] = { 0u, 8u, 16u, 24u };
            static const uint32_t bgra_bits[4] = { 16u, 8u, 0u, 24u };
            int is_bgra = (el->DxgiFormat == DXGI_FMT_B8G8R8A8_UNORM ||
                           el->DxgiFormat == DXGI_FMT_B8G8R8X8_UNORM ||
                           el->DxgiFormat == DXGI_FMT_B8G8R8A8_UNORM_SRGB);
            const uint32_t *bits = is_bgra ? bgra_bits : rgba_bits;
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 4u; ++i)
            {
                if (i == 3u && el->DxgiFormat == DXGI_FMT_B8G8R8X8_UNORM)
                {
                    emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
                }
                else
                {
                    emit_vop3(c, VOP3_BFE_U32, dst_base + i, GCN_VSRC(t0),
                              0x80u + bits[i], 0x80u + 8u, 0u, 0u, 0u);
                    emit_vop1(c, VOP1_CVT_F32_U32, dst_base + i, GCN_VSRC(dst_base + i));
                    emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x3B808081u, dst_base + i); /* 1/255 */
                }
            }
            break;
        }

        case DXGI_FMT_R8G8B8A8_UINT:
        case DXGI_FMT_R8G8B8A8_SINT:
        {
            uint32_t bfe_op = (el->DxgiFormat == DXGI_FMT_R8G8B8A8_SINT) ? VOP3_BFE_I32 : VOP3_BFE_U32;
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 4u; ++i)
                emit_vop3(c, bfe_op, dst_base + i, GCN_VSRC(t0), 0x80u + i * 8u, 0x80u + 8u, 0u, 0u, 0u);
            break;
        }

        case DXGI_FMT_R8G8B8A8_SNORM:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 4u; ++i)
            {
                emit_vop3(c, VOP3_BFE_I32, dst_base + i, GCN_VSRC(t0), 0x80u + i * 8u, 0x80u + 8u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_I32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x3C010204u, dst_base + i); /* 1/127 */
                emit_vop2(c, VOP2_MAX_F32, dst_base + i, GCN_SRC_NEG_ONE_F32, dst_base + i);
            }
            break;

        case DXGI_FMT_R16G16_UNORM:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 2u; ++i)
            {
                emit_vop3(c, VOP3_BFE_U32, dst_base + i, GCN_VSRC(t0), 0x80u + i * 16u, 0x80u + 16u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_U32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x37800080u, dst_base + i); /* 1/65535 */
            }
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R16G16_SNORM:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 2u; ++i)
            {
                emit_vop3(c, VOP3_BFE_I32, dst_base + i, GCN_VSRC(t0), 0x80u + i * 16u, 0x80u + 16u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_I32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x38000100u, dst_base + i); /* 1/32767 */
                emit_vop2(c, VOP2_MAX_F32, dst_base + i, GCN_SRC_NEG_ONE_F32, dst_base + i);
            }
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R16G16_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 0u, GCN_VSRC(t0));
            emit_vop2_imm(c, VOP2_LSHRREV_B32, t1, 16u, t0);
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 1u, GCN_VSRC(t1));
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R16G16_UINT:
        case DXGI_FMT_R16G16_SINT:
        {
            uint32_t bfe_op = (el->DxgiFormat == DXGI_FMT_R16G16_SINT) ? VOP3_BFE_I32 : VOP3_BFE_U32;
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_vop3(c, bfe_op, dst_base + 0u, GCN_VSRC(t0), 0x80u, 0x80u + 16u, 0u, 0u, 0u);
            emit_vop3(c, bfe_op, dst_base + 1u, GCN_VSRC(t0), 0x80u + 16u, 0x80u + 16u, 0u, 0u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 1u);
            break;
        }

        case DXGI_FMT_R16G16B16A16_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_DWORDX2, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 0u, GCN_VSRC(t0));
            emit_vop2_imm(c, VOP2_LSHRREV_B32, dst_base + 1u, 16u, t0);
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 1u, GCN_VSRC(dst_base + 1u));
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 2u, GCN_VSRC(t1));
            emit_vop2_imm(c, VOP2_LSHRREV_B32, dst_base + 3u, 16u, t1);
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 3u, GCN_VSRC(dst_base + 3u));
            break;

        case DXGI_FMT_R16G16B16A16_UNORM:
            emit_mubuf(c, MUBUF_LOAD_DWORDX2, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 4u; ++i)
            {
                uint32_t src_v = (i < 2u) ? t0 : t1;
                uint32_t bit = (i & 1u) * 16u;
                emit_vop3(c, VOP3_BFE_U32, dst_base + i, GCN_VSRC(src_v), 0x80u + bit, 0x80u + 16u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_U32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x37800080u, dst_base + i); /* 1/65535 */
            }
            break;

        case DXGI_FMT_R16G16B16A16_SNORM:
            emit_mubuf(c, MUBUF_LOAD_DWORDX2, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 4u; ++i)
            {
                uint32_t src_v = (i < 2u) ? t0 : t1;
                uint32_t bit = (i & 1u) * 16u;
                emit_vop3(c, VOP3_BFE_I32, dst_base + i, GCN_VSRC(src_v), 0x80u + bit, 0x80u + 16u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_I32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x38000100u, dst_base + i); /* 1/32767 */
                emit_vop2(c, VOP2_MAX_F32, dst_base + i, GCN_SRC_NEG_ONE_F32, dst_base + i);
            }
            break;

        case DXGI_FMT_R16G16B16A16_UINT:
        case DXGI_FMT_R16G16B16A16_SINT:
        {
            uint32_t bfe_op = (el->DxgiFormat == DXGI_FMT_R16G16B16A16_SINT) ? VOP3_BFE_I32 : VOP3_BFE_U32;
            emit_mubuf(c, MUBUF_LOAD_DWORDX2, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 4u; ++i)
            {
                uint32_t src_v = (i < 2u) ? t0 : t1;
                uint32_t bit = (i & 1u) * 16u;
                emit_vop3(c, bfe_op, dst_base + i, GCN_VSRC(src_v), 0x80u + bit, 0x80u + 16u, 0u, 0u, 0u);
            }
            break;
        }

        case DXGI_FMT_R10G10B10A2_UNORM:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 3u; ++i)
            {
                emit_vop3(c, VOP3_BFE_U32, dst_base + i, GCN_VSRC(t0), 0x80u + i * 10u, 0x80u + 10u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_U32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x3A802008u, dst_base + i); /* 1/1023 */
            }
            emit_vop3(c, VOP3_BFE_U32, dst_base + 3u, GCN_VSRC(t0), 0x80u + 30u, 0x80u + 2u, 0u, 0u, 0u);
            emit_vop1(c, VOP1_CVT_F32_U32, dst_base + 3u, GCN_VSRC(dst_base + 3u));
            emit_vop2_imm(c, VOP2_MUL_F32, dst_base + 3u, 0x3EAAAAABu, dst_base + 3u); /* 1/3 */
            break;

        case DXGI_FMT_R10G10B10A2_UINT:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 3u; ++i)
                emit_vop3(c, VOP3_BFE_U32, dst_base + i, GCN_VSRC(t0), 0x80u + i * 10u, 0x80u + 10u, 0u, 0u, 0u);
            emit_vop3(c, VOP3_BFE_U32, dst_base + 3u, GCN_VSRC(t0), 0x80u + 30u, 0x80u + 2u, 0u, 0u, 0u);
            break;

        case DXGI_FMT_R11G11B10_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_DWORD, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 3u; ++i)
            {
                uint32_t dst = dst_base + i;
                uint32_t width = i == 2u ? 10u : 11u;

                /* The exponent matches binary16; zero-fill the sign and low mantissa bits. */
                emit_vop3(c, VOP3_BFE_U32, dst, GCN_VSRC(t0), 0x80u + i * 11u, 0x80u + width, 0u, 0u, 0u);
                emit_vop2_imm(c, VOP2_LSHLREV_B32, dst, 15u - width, dst);
                emit_vop1(c, VOP1_CVT_F32_F16, dst, GCN_VSRC(dst));
            }
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R8G8_UNORM:
            emit_mubuf(c, MUBUF_LOAD_USHORT, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < 2u; ++i)
            {
                emit_vop3(c, VOP3_BFE_U32, dst_base + i, GCN_VSRC(t0), 0x80u + i * 8u, 0x80u + 8u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_CVT_F32_U32, dst_base + i, GCN_VSRC(dst_base + i));
                emit_vop2_imm(c, VOP2_MUL_F32, dst_base + i, 0x3B808081u, dst_base + i);
            }
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R8_UNORM:
            emit_mubuf(c, MUBUF_LOAD_UBYTE, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_vop1(c, VOP1_CVT_F32_U32, dst_base + 0u, GCN_VSRC(t0));
            emit_vop2_imm(c, VOP2_MUL_F32, dst_base + 0u, 0x3B808081u, dst_base + 0u);
            emit_v_mov_imm(c, dst_base + 1u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R16_FLOAT:
            emit_mubuf(c, MUBUF_LOAD_USHORT, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_vop1(c, VOP1_CVT_F32_F16, dst_base + 0u, GCN_VSRC(t0));
            emit_v_mov_imm(c, dst_base + 1u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R16_UNORM:
            emit_mubuf(c, MUBUF_LOAD_USHORT, t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            emit_vop1(c, VOP1_CVT_F32_U32, dst_base + 0u, GCN_VSRC(t0));
            emit_vop2_imm(c, VOP2_MUL_F32, dst_base + 0u, 0x37800080u, dst_base + 0u);
            emit_v_mov_imm(c, dst_base + 1u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, 0x3F800000u);
            break;

        case DXGI_FMT_R8_UINT:
        case DXGI_FMT_R8_SINT:
        case DXGI_FMT_R8_SNORM:
        case DXGI_FMT_R8G8_UINT:
        case DXGI_FMT_R8G8_SINT:
        case DXGI_FMT_R8G8_SNORM:
        case DXGI_FMT_R16_UINT:
        case DXGI_FMT_R16_SINT:
        case DXGI_FMT_R16_SNORM:
        {
            uint32_t fmt = el->DxgiFormat;
            uint32_t width = (fmt == DXGI_FMT_R16_UINT || fmt == DXGI_FMT_R16_SINT ||
                              fmt == DXGI_FMT_R16_SNORM) ? 16u : 8u;
            uint32_t count = (fmt == DXGI_FMT_R8G8_UINT || fmt == DXGI_FMT_R8G8_SINT ||
                              fmt == DXGI_FMT_R8G8_SNORM) ? 2u : 1u;
            int snorm = fmt == DXGI_FMT_R8_SNORM || fmt == DXGI_FMT_R8G8_SNORM || fmt == DXGI_FMT_R16_SNORM;
            uint32_t bfe = (fmt == DXGI_FMT_R8_UINT || fmt == DXGI_FMT_R8G8_UINT || fmt == DXGI_FMT_R16_UINT)
                           ? VOP3_BFE_U32 : VOP3_BFE_I32;

            emit_mubuf(c, width * count == 8u ? MUBUF_LOAD_UBYTE : MUBUF_LOAD_USHORT,
                       t0, voff, vb_srsrc, GCN_SRC_ZERO, 1u, mubuf_off);
            emit_waitcnt(c, WAITCNT_VM0);
            for (i = 0u; i < count; ++i)
            {
                uint32_t dst = dst_base + i;
                emit_vop3(c, bfe, dst, GCN_VSRC(t0), 0x80u + i * width, 0x80u + width, 0u, 0u, 0u);
                if (snorm)
                {
                    emit_vop1(c, VOP1_CVT_F32_I32, dst, GCN_VSRC(dst));
                    emit_vop2_imm(c, VOP2_MUL_F32, dst, width == 8u ? 0x3C010204u : 0x38000100u, dst);
                    emit_vop2(c, VOP2_MAX_F32, dst, GCN_SRC_NEG_ONE_F32, dst);
                }
            }
            if (count == 1u)
                emit_v_mov_imm(c, dst_base + 1u, 0u);
            emit_v_mov_imm(c, dst_base + 2u, 0u);
            emit_v_mov_imm(c, dst_base + 3u, snorm ? 0x3F800000u : 1u);
            break;
        }

        default:
            ctx_fail(c, "Unsupported vertex DXGI_FORMAT %u", el->DxgiFormat);
            break;
    }
}

static void
emit_quad_derivative(GCN_CTX *c, uint32_t dst, uint32_t src, int is_x, int is_fine)
{
    /* Quad lane order [0,1; 2,3]. The bit 15 form selects four lanes directly. */
    uint16_t first = is_x ? (is_fine ? 0x80a0u : 0x8000u) : (is_fine ? 0x8044u : 0x8000u);
    uint16_t last = is_x ? (is_fine ? 0x80f5u : 0x8055u) : (is_fine ? 0x80eeu : 0x80aau);
    emit_ds_swizzle(c, c->ScratchAux[0], src, first);
    emit_ds_swizzle(c, c->ScratchAux[1], src, last);
    emit_waitcnt(c, WAITCNT_LGKM0);
    emit_vop2(c, VOP2_SUB_F32, dst, GCN_VSRC(c->ScratchAux[1]), c->ScratchAux[0]);
}

static void
emit_ps_snap_gradients(GCN_CTX *c, uint32_t base, uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count; ++i, base += 3u)
    {
        emit_quad_derivative(c, base + 1u, base, 1, 0);
        emit_quad_derivative(c, base + 2u, base, 0, 0);
    }
}

static void
emit_ps_interp_ch(GCN_CTX *c, uint32_t dst, uint32_t vi, uint32_t vj, uint32_t attr, uint32_t ch)
{
    emit_vinterp(c, VINTRP_P1_F32, dst, vi, attr, ch);
    emit_vinterp(c, VINTRP_P2_F32, dst, vj, attr, ch);
}

static void
export_binding_slots(const GCN_CTX *c, PS4_GCN_PROGRAM *out)
{
    uint32_t pos;

    memcpy(out->CbSlots, c->CbSlots, sizeof(out->CbSlots));
    memcpy(out->SrvSlots, c->SrvSlots, sizeof(out->SrvSlots));
    memcpy(out->SamplerSlots, c->SamplerSlots, sizeof(out->SamplerSlots));
    for (pos = 0u; pos < MAX_SRVS; ++pos)
        if (c->SrvKind[pos] == RES_KIND_TYPED && c->ResDim[pos] > SM4_RES_DIM_BUFFER)
            out->TextureSrvDims[pos] = (uint8_t)c->ResDim[pos];
}

/* Slot 0 of cb# and s# has registers that the prologue loads, before the translation finds
 * out what the class instances select. */
static int
preloads_slot0(const GCN_CTX *c, const uint8_t *slots)
{
    return c->PointerData || slots[0] != PS4_GCN_UNUSED_BINDING;
}

static void
emit_ps_centroid_fallback(GCN_CTX *c, uint32_t centroid, uint32_t center)
{
    uint32_t ch;
    for (ch = 0; ch < 2u; ++ch)
        emit_vop3(c, VOP3_CNDMASK_B32, centroid + ch, GCN_VSRC(centroid + ch),
                  GCN_VSRC(center + ch), GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

/* vdst = patches per group * group_bytes + patch * patch_bytes. */
static void
emit_tess_patch_address(GCN_CTX *c, uint32_t vdst, uint32_t group_bytes, uint32_t patch_bytes)
{
    const uint32_t tmp = c->ScratchAux[0];

    emit_vop1(c, VOP1_MOV_B32, tmp, is_domain_shader(c) ? SGPR_DS_PATCHES : SGPR_HS_PATCHES);
    emit_vop2_imm(c, VOP2_MUL_I32_I24, tmp, group_bytes, tmp);
    emit_vop2_imm(c, VOP2_MUL_I32_I24, vdst, patch_bytes, c->TessPatchVgpr);
    emit_vop2(c, VOP2_ADD_I32, vdst, GCN_VSRC(tmp), vdst);
}

/* HS and DS: the off-chip ring descriptor. */
static void
emit_offchip_copy(GCN_CTX *c)
{
    emit_sop1(c, SOP1_MOV_B64, SGPR_OFFCHIP_ALIGNED + 0u, SGPR_TESS_OFFCHIP_V + 0u);
    emit_sop1(c, SOP1_MOV_B64, SGPR_OFFCHIP_ALIGNED + 2u, SGPR_TESS_OFFCHIP_V + 2u);
}

static void
emit_ds_prologue(GCN_CTX *c)
{
    const PS4_GCN_TESS_LAYOUT *layout = c->TessLayout;
    const uint32_t points_bytes = layout->OutputControlPoints * layout->PointBytes;

    if (layout->PointBytes || layout->PatchBytes)
        emit_offchip_copy(c);
    if (layout->PointBytes)
        emit_vop2_imm(c, VOP2_MUL_I32_I24, c->DsPointBaseVgpr, points_bytes, c->TessPatchVgpr);
    if (layout->PatchBytes)
        emit_tess_patch_address(c, c->DsPatchBaseVgpr, points_bytes, layout->PatchBytes);
    if (c->DsDomainMask & 4u) /* W = 1 - (U + V), as Mesa does it. */
    {
        emit_vop2(c, VOP2_ADD_F32, c->DsDomainWVgpr, GCN_VSRC(0u), 1u);
        emit_vop2(c, VOP2_SUB_F32, c->DsDomainWVgpr, GCN_SRC_ONE_F32, c->DsDomainWVgpr);
    }
}

/* The system SGPRs behind the user data reach into the aligned copy of CB0. */
/*
 * Registers of the scratch ring, at the start of the program because the copy
 * of CB0 overwrites some of the system SGPRs. Every stage finds the swizzled V#
 * behind the slots of its table. The hardware adds the byte offset of the wave
 * as the last system SGPR when SCRATCH_EN is set in PGM_RSRC2.
 */
static void
emit_scratch_prologue(GCN_CTX *c)
{
    if (!c->ScratchDwords)
        return;
    emit_sop1(c, SOP1_MOV_B32, SGPR_SCRATCH_WAVE_OFFSET, c->ScratchWaveSgpr);
    load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_SCRATCH_DESC,
                   c->Stage == PS4_GCN_STAGE_VS ? PS4_3D_VS_TBL_SCRATCH :
                   c->Stage == PS4_GCN_STAGE_CS ? PS4_3D_CS_TBL_SCRATCH : PS4_3D_PS_TBL_SCRATCH);
}

static int
vs_saves_so_offsets(const GCN_CTX *c)
{
    return c->CbSlots[0] != PS4_GCN_UNUSED_BINDING && c->SoDecl && c->SoSlotCount > 2u;
}

static uint32_t
so_offset_sgpr(const GCN_CTX *c, uint32_t slot)
{
    return slot >= 2u && vs_saves_so_offsets(c) ? SGPR_VS_SO_SAVED + slot - 2u : c->SoSgpr + 2u + slot;
}

static int
ds_saves_offchip_offset(const GCN_CTX *c)
{
    return is_domain_shader(c) && vs_saves_so_offsets(c);
}

static void
emit_prologue(GCN_CTX *c)
{
    uint32_t i, ch;

    emit_scratch_prologue(c);

    /* Copy inline CB0 (s[2:5]) -> 4-aligned s[20:23] if CB0 is used */
    /* Save exact entry EXEC mask (and enter Whole Quad Mode for PS derivatives /
     * implicit-LOD sampling) at the very start of prologue before any v_interp_*. */
    if (c->NeedsWqm || c->UsesKill || c->UsesEarlyRet)
        emit_sop1(c, SOP1_MOV_B64, c->SgprLiveMask, GCN_SRC_EXEC_LO);
    if (c->NeedsWqm)
        emit_sop1(c, SOP1_WQM_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO);
    if (c->UsesEarlyRet)
        emit_sop1(c, SOP1_MOV_B64, c->SgprNotRetMask, GCN_SRC_EXEC_LO);

    /* Copy inline CB0 (s[2:5]) -> 4-aligned s[20:23] if CB0 is used */
    if (vs_saves_so_offsets(c))
    {
        emit_sop1(c, SOP1_MOV_B64, SGPR_VS_SO_SAVED, c->SoSgpr + 4u);
        touch_sgpr_range(c, SGPR_VS_SO_SAVED, 2u);
    }
    if (ds_saves_offchip_offset(c))
    {
        emit_sop1(c, SOP1_MOV_B32, SGPR_DS_OFFCHIP_SAVED, c->DsOffchipSgpr);
        touch_sgpr_range(c, SGPR_DS_OFFCHIP_SAVED, 1u);
    }
    if (preloads_slot0(c, c->CbSlots))
    {
        emit_sop1(c, SOP1_MOV_B64, SGPR_CB0_ALIGNED + 0u, SGPR_INLINE_CB0 + 0u);
        emit_sop1(c, SOP1_MOV_B64, SGPR_CB0_ALIGNED + 2u, SGPR_INLINE_CB0 + 2u);
    }
    if (c->PersistentCb4Sgpr)
    {
        uint32_t byte_offset = c->Stage == PS4_GCN_STAGE_VS
            ? PS4_VS_TBL_CB_EXT_BYTES
            : c->Stage == PS4_GCN_STAGE_CS
                ? PS4_CS_TBL_CB_EXT_BYTES
                : PS4_PS_TBL_CB_EXT_BYTES;
        load_srv_table(c, SMRD_LOAD_DWORDX4, c->PersistentCb4Sgpr, byte_offset);
    }

    if (c->Stage == PS4_GCN_STAGE_VS)
    {
        /* Copy inline VB0 (s[6:9]) -> 4-aligned s[24:27] if VB0 is used */
        if (c->UsedVbMask & 1u)
        {
            emit_sop1(c, SOP1_MOV_B64, SGPR_VB0_ALIGNED + 0u, SGPR_INLINE_VB0 + 0u);
            emit_sop1(c, SOP1_MOV_B64, SGPR_VB0_ALIGNED + 2u, SGPR_INLINE_VB0 + 2u);
        }

        if (is_domain_shader(c))
            emit_ds_prologue(c);

        /* Populate VS system-value inputs (SV_VertexID / SV_InstanceID) */
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Inputs[i].Declared || c->Inputs[i].VgprBase < 0)
                continue;
            if (c->Inputs[i].SysVal == PS4_SV_VERTEX_ID)
            {
                emit_vop1(c, VOP1_MOV_B32, (uint32_t)c->Inputs[i].VgprBase, GCN_VSRC(c->VsVertexIdVgpr));
            }
            else if (c->Inputs[i].SysVal == PS4_SV_INSTANCE_ID)
            {
                /* D3D11 SV_InstanceID is always 0-based (0..InstanceCount-1);
                 * StartInstanceLocation (s11) applies only to per-instance VB fetches. */
                emit_vop1(c, VOP1_MOV_B32, (uint32_t)c->Inputs[i].VgprBase, GCN_VSRC(c->VsInstanceIdVgpr));
            }
        }

        /* Fetch vertex attributes according to InputLayout */
        if (c->InputLayout && c->InputElementCount > 0u)
        {
            for (i = 0u; i < c->InputElementCount; ++i)
                emit_vs_vertex_fetch(c, &c->InputLayout[i]);
        }

        /* Zero-initialize VS output registers (w=1.0f for SV_Position fallback) */
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Outputs[i].Declared || c->Outputs[i].VgprBase < 0)
                continue;
            for (ch = 0u; ch < 4u; ++ch)
            {
                uint32_t init = (c->Outputs[i].SysVal == PS4_SV_POSITION && ch == 3u)
                                ? 0x3F800000u : 0u;
                emit_v_mov_imm(c, (uint32_t)c->Outputs[i].VgprBase + ch, init);
            }
        }
    }
    else if (c->Stage == PS4_GCN_STAGE_PS)
    {
        /* PS ALWAYS sets m0 = s16 (SPI prim_mask) before interpolation */
        emit_sop1(c, SOP1_MOV_B32, GCN_SRC_M0, SGPR_PS_PRIM_MASK);

        /* Copy inline SRV0 (s[6:13]) -> 4-aligned s[24:31] if SRV0 is used */
        if (c->SrvSlots[0] != PS4_GCN_UNUSED_BINDING)
        {
            emit_sop1(c, SOP1_MOV_B64, SGPR_SRV0_ALIGNED + 0u, SGPR_INLINE_SRV0 + 0u);
            emit_sop1(c, SOP1_MOV_B64, SGPR_SRV0_ALIGNED + 2u, SGPR_INLINE_SRV0 + 2u);
            emit_sop1(c, SOP1_MOV_B64, SGPR_SRV0_ALIGNED + 4u, SGPR_INLINE_SRV0 + 4u);
            emit_sop1(c, SOP1_MOV_B64, SGPR_SRV0_ALIGNED + 6u, SGPR_INLINE_SRV0 + 6u);
            emit_linked_srv_guard(c, SGPR_SRV0_ALIGNED, is_image_srv(c, 0u));
            if (is_image_srv(c, 0u))
                emit_image_type(c, SGPR_SRV0_ALIGNED);
        }

        /* Preload SAMP0 from PS descriptor table (+0x140 = DWORD 0x50) if used */
        if (preloads_slot0(c, c->SamplerSlots))
        {
            emit_smrd(c, SMRD_LOAD_DWORDX4, SGPR_SAMP0_ALIGNED, table_ptr_sgpr(c),
                      1u, PS4_PS_TBL_SAMP_DW(0u));
            emit_waitcnt(c, WAITCNT_LGKM0);
        }

        /* SPI can omit centroid I/J for fully covered waves (PRIM_MASK[31]). */
        if (c->PsNeedsPerspCentroid || c->PsNeedsLinearCentroid)
        {
            emit_vop3(c, VOP3_CMP_LT_I32, GCN_SRC_VCC_LO, SGPR_PS_PRIM_MASK,
                      GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
            if (c->PsNeedsPerspCentroid)
                emit_ps_centroid_fallback(c, c->PsPerspCentroidVgpr, c->PsPerspIVgpr);
            if (c->PsNeedsLinearCentroid)
                emit_ps_centroid_fallback(c, c->PsLinCentroidVgpr, c->PsLinIVgpr);
        }

        /* Build affine planes in WQM before a shader can mask off quad lanes. */
        if (c->PsSnappedLinear)
        {
            uint32_t base = c->PsSnapLinearBase;
            emit_vop1(c, VOP1_MOV_B32, base, GCN_VSRC(c->PsLinIVgpr));
            emit_vop1(c, VOP1_MOV_B32, base + 3u, GCN_VSRC(c->PsLinJVgpr));
            emit_ps_snap_gradients(c, base, 2u);
        }
        if (c->PsSnappedPersp)
        {
            uint32_t base = c->PsSnapPerspBase;
            /* CIK supplies interpolated clip W. Its reciprocal makes I and J affine. */
            emit_vop1(c, VOP1_RCP_F32, base, GCN_VSRC(c->PsPosWVgpr));
            emit_vop2(c, VOP2_MUL_F32, base + 3u, GCN_VSRC(base), c->PsPerspIVgpr);
            emit_vop2(c, VOP2_MUL_F32, base + 6u, GCN_VSRC(base), c->PsPerspJVgpr);
            emit_ps_snap_gradients(c, base, 3u);
        }

        /* D3D SV_Position.w is the reciprocal of the interpolated clip W. */
        if (c->PsReadsPos && c->PsReadsPosW)
        {
            if (c->PsSnappedPersp)
                emit_vop1(c, VOP1_MOV_B32, c->PsPosWVgpr, GCN_VSRC(c->PsSnapPerspBase));
            else
                emit_vop1(c, VOP1_RCP_F32, c->PsPosWVgpr, GCN_VSRC(c->PsPosWVgpr));
        }

        if (c->PsReadsPrimitiveId)
            emit_vinterp(c, VINTRP_MOV_F32, c->PsPrimitiveIdVgpr, 2u, c->PsPrimitiveIdAttr, 0u);

        /* Interpolate PS inputs */
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            const IO_DECL *io = &c->Inputs[i];
            if (!io->Declared || io->VgprBase < 0)
                continue;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (io->SampleIndexMask & (1u << ch))
                {
                    if (c->PsInputEna & PS4_PS_IN_ANCILLARY)
                        emit_vop3(c, VOP3_BFE_U32, (uint32_t)io->VgprBase + ch, GCN_VSRC(c->PsAncillaryVgpr),
                                  GCN_SRC_ZERO + 8u, GCN_SRC_ZERO + 4u, 0u, 0u, 0u);
                    else
                        emit_v_mov_imm(c, (uint32_t)io->VgprBase + ch, 0u);
                }
                else if (io->PrimitiveIdMask & (1u << ch))
                    emit_vop1(c, VOP1_MOV_B32, (uint32_t)io->VgprBase + ch,
                              GCN_VSRC(c->PsPrimitiveIdVgpr));
            }
            if (io->SysVal == PS4_SV_POSITION)
                continue;
            if (io->SysVal == PS4_SV_IS_FRONT_FACE)
            {
                uint32_t face_mask = io->Mask & ~(io->SampleIndexMask | io->PrimitiveIdMask);
                emit_vop3(c, VOP3_CMP_NE_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                          GCN_VSRC(c->PsFrontFaceVgpr), 0u, 0u, 0u, 0u);
                for (ch = 0u; ch < 4u; ++ch)
                {
                    if (face_mask & (1u << ch))
                        emit_vop3(c, VOP3_CNDMASK_B32, (uint32_t)io->VgprBase + ch, GCN_SRC_ZERO,
                                  GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
                }
                continue;
            }
            if (io->AttrIdx >= 0)
            {
                uint32_t attr = (uint32_t)io->AttrIdx;
                uint32_t dst_base = (uint32_t)io->VgprBase;
                uint32_t mask = io->Mask ? io->Mask : 0xFu;
                int is_flat = (io->InterpMode == 1u);
                int is_lin  = ps_interp_noperspective(io);
                uint32_t vi = is_lin ? c->PsLinIVgpr : c->PsPerspIVgpr;
                uint32_t vj = is_lin ? c->PsLinJVgpr : c->PsPerspJVgpr;

                if (ps_interp_at_sample(c, io))
                {
                    vi = is_lin ? c->PsLinSampleVgpr : c->PsPerspSampleVgpr;
                    vj = vi + 1u;
                }
                else if (ps_interp_at_centroid(c, io))
                {
                    vi = is_lin ? c->PsLinCentroidVgpr : c->PsPerspCentroidVgpr;
                    vj = vi + 1u;
                }

                for (ch = 0u; ch < 4u; ++ch)
                {
                    if ((io->SampleIndexMask | io->PrimitiveIdMask) & (1u << ch))
                        continue;
                    if (!(mask & (1u << ch)))
                    {
                        emit_v_mov_imm(c, dst_base + ch, (ch == 3u) ? 0x3F800000u : 0u);
                    }
                    else if (is_flat)
                    {
                        emit_vinterp(c, VINTRP_MOV_F32, dst_base + ch, 2u, attr, ch);
                    }
                    else
                        emit_ps_interp_ch(c, dst_base + ch, vi, vj, attr, ch);
                }
            }
        }

        /* Zero-initialize PS output registers */
        if (c->UsesCoverageOut)
            emit_v_mov_imm(c, c->CoverageOutVgpr, 0u);
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Outputs[i].Declared || c->Outputs[i].VgprBase < 0)
                continue;
            for (ch = 0u; ch < 4u; ++ch)
                emit_v_mov_imm(c, (uint32_t)c->Outputs[i].VgprBase + ch, 0u);
        }
    }
    else
    {
        /* Compute Shader (CS 5.0) prologue */
        if (c->LdsBytes > 0u)
        {
            /* CIK hardware bounds-checks ds_* addresses against m0[15:0]. */
            emit_sop1(c, SOP1_MOV_B32, GCN_SRC_M0, GCN_SRC_NEG1_INT);
        }

        /* Copy inline buffer UAV0 (s[6:9]) -> 4-aligned s[24:27] if buffer UAV0 is used */
        if ((c->UsedUavMask & 1u) && c->UavDim[0] == SM4_RES_DIM_BUFFER)
        {
            emit_sop1(c, SOP1_MOV_B64, SGPR_UAV0_ALIGNED + 0u, SGPR_INLINE_UAV0 + 0u);
            emit_sop1(c, SOP1_MOV_B64, SGPR_UAV0_ALIGNED + 2u, SGPR_INLINE_UAV0 + 2u);
        }

        /* Preload SAMP0 from CS descriptor table (+0x140 = DWORD 0x50) if used */
        if (preloads_slot0(c, c->SamplerSlots))
        {
            emit_smrd(c, SMRD_LOAD_DWORDX4, SGPR_SAMP0_ALIGNED, table_ptr_sgpr(c),
                      1u, PS4_PS_TBL_SAMP_DW(0u));
            emit_waitcnt(c, WAITCNT_LGKM0);
        }

        /* Precompute SV_GroupIndex = (v2 * TGSize.y + v1) * TGSize.x + v0 */
        if (c->CsUsesFlattenedId)
        {
            uint32_t vf = c->CsFlatIdVgpr;
            emit_vop3(c, VOP3_MUL_LO_U32, vf, SGPR_CS_TG_SIZE0 + 1u, GCN_VSRC(2u), 0u, 0u, 0u, 0u);
            emit_vop2(c, VOP2_ADD_I32, vf, GCN_VSRC(1u), vf);
            emit_vop3(c, VOP3_MUL_LO_U32, vf, SGPR_CS_TG_SIZE0 + 0u, GCN_VSRC(vf), 0u, 0u, 0u, 0u);
            emit_vop2(c, VOP2_ADD_I32, vf, GCN_VSRC(0u), vf);
        }
    }
}

/* ============================================================================
 * Epilogue Generation (VS pos0 + param0..N-1 / PS mrt0..N done vm / CS endpgm)
 * ============================================================================ */

static void
emit_vs_stream_output(GCN_CTX *c)
{
    const uint32_t config = c->SoSgpr, write_index = config + 1u;
    uint32_t i, slot, skip, addr = c->ScratchAddr[0], tmp = c->ScratchAddr[1];
    const uint32_t save_exec = SGPR_SCRATCH0;

    /* VGT supplies the valid-lane count, global write index and DWORD offset. */
    emit_vop3(c, VOP3_MBCNT_LO_U32_B32, addr, GCN_SRC_NEG1_INT, GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_MBCNT_HI_U32_B32, addr, GCN_SRC_NEG1_INT, GCN_VSRC(addr), 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_BFE_U32, tmp, config, 0x80u + 16u, 0x80u + 7u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CMP_GT_U32, GCN_SRC_VCC_LO, GCN_VSRC(tmp), GCN_VSRC(addr), 0u, 0u, 0u, 0u);
    emit_sop1(c, SOP1_AND_SAVEEXEC_B64, save_exec, GCN_SRC_VCC_LO);
    skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);

    if (c->SoSlotCount == 1u)
    {
        emit_smrd(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC4, c->SoTableSgpr, 1u,
                  PS4_GCN_VS_SO_DESC_OFFSET / 4u);
        emit_vop2(c, VOP2_ADD_I32, addr, write_index, addr);
        emit_v_mov_imm(c, tmp, c->SoDecl->StrideBytes[0]);
        emit_vop3(c, VOP3_MUL_LO_U32, addr, GCN_VSRC(addr), GCN_VSRC(tmp), 0u, 0u, 0u, 0u);
        emit_vop1(c, VOP1_MOV_B32, tmp, so_offset_sgpr(c, 0u));
        emit_vop2(c, VOP2_LSHLREV_B32, tmp, 0x80u + 2u, tmp);
        emit_vop2(c, VOP2_ADD_I32, addr, GCN_VSRC(tmp), addr);
        emit_waitcnt(c, WAITCNT_LGKM0);
        for (i = 0; i < c->SoDecl->ComponentCount; ++i)
        {
            const PS4_GCN_SO_COMPONENT *store = &c->SoDecl->Components[i];
            emit_mubuf_ex(c, MUBUF_STORE_DWORD,
                          (uint32_t)c->Outputs[store->Register].VgprBase + store->Component,
                          addr, SGPR_TMP_DESC4, GCN_SRC_ZERO, 1u, 0u, 1u,
                          store->OffsetDwords * 4u, 1u);
        }
        goto done;
    }

    for (slot = 0u; slot < c->SoSlotCount; ++slot)
    {
        uint32_t slot_addr = c->ScratchAddr[2], lane_offset = c->ScratchAddr[0];
        if (!c->SoDecl->FootprintDwords[slot] || c->SoDecl->SlotStreams[slot] != c->SoStream)
            continue;
        emit_smrd(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC4, c->SoTableSgpr, 1u,
                  (c->SoDescOffset / 4u) + slot * 4u);
        emit_vop2(c, VOP2_ADD_I32, slot_addr, write_index, lane_offset);
        emit_v_mov_imm(c, tmp, c->SoDecl->StrideBytes[slot]);
        emit_vop3(c, VOP3_MUL_LO_U32, slot_addr, GCN_VSRC(slot_addr), GCN_VSRC(tmp), 0u, 0u, 0u, 0u);
        emit_vop1(c, VOP1_MOV_B32, tmp, so_offset_sgpr(c, slot));
        emit_vop2(c, VOP2_LSHLREV_B32, tmp, 0x80u + 2u, tmp);
        emit_vop2(c, VOP2_ADD_I32, slot_addr, GCN_VSRC(tmp), slot_addr);
        emit_waitcnt(c, WAITCNT_LGKM0);
        for (i = 0; i < c->SoDecl->ComponentCount; ++i)
        {
            const PS4_GCN_SO_COMPONENT *store = &c->SoDecl->Components[i];
            if (store->OutputSlot != slot)
                continue;
            emit_mubuf_ex(c, MUBUF_STORE_DWORD,
                          (uint32_t)c->Outputs[store->Register].VgprBase + store->Component,
                          slot_addr, SGPR_TMP_DESC4, GCN_SRC_ZERO, 1u, 0u, 1u,
                          store->OffsetDwords * 4u, 1u);
        }
    }
done:
    patch_branch(c, skip, c->CodeLen);
    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, save_exec);
    emit_waitcnt(c, WAITCNT_VM0);
}

static void
emit_point_es_ring(GCN_CTX *c, const PS4_GCN_POINT_GS_LAYOUT *layout, uint32_t desc_offset)
{
    const uint32_t ring_offset = is_domain_shader(c) ? SGPR_DS_ES_RING_OFFSET : SGPR_ES_RING_OFFSET;
    const uint32_t zero = c->ScratchAddr[0];
    uint32_t r, ch, item = 0u;
    int has_zero = 0;

    load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC4, desc_offset);
    for (r = 0u; r < MAX_IO_REGS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
        {
            /* Direct3D leaves an input that no output supplies undefined; the GS reads zero. */
            const int supplied = (c->Outputs[r].Mask & (1u << ch)) != 0u;

            if (!(layout->InputMask[r] & (1u << ch)))
                continue;
            if (!supplied && !has_zero)
            {
                emit_v_mov_imm(c, zero, 0u);
                has_zero = 1;
            }
            emit_mubuf_flags(c, MUBUF_STORE_DWORD, supplied ? (uint32_t)c->Outputs[r].VgprBase + ch : zero,
                             0u, SGPR_TMP_DESC4, ring_offset, 0u, 0u, 1u, 1u, item++ * 4u, 1u);
        }
    emit_waitcnt(c, WAITCNT_VM0);
    emit_sopp(c, SOPP_ENDPGM, 0);
}

static void
emit_ls_outputs(GCN_CTX *c, const PS4_GCN_LS_LAYOUT *layout)
{
    const uint32_t addr = c->ScratchAddr[0];
    uint32_t r, ch;

    if (layout->VertexBytes)
    {
        emit_vop2_imm(c, VOP2_MUL_I32_I24, addr, layout->VertexBytes, 1u);
        emit_sop1(c, SOP1_MOV_B32, GCN_SRC_M0, GCN_SRC_NEG1_INT); /* No LDS clamp. */
    }
    for (r = 0u; r < MAX_IO_REGS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
            if (layout->InputMask[r] & (1u << ch))
                emit_ds(c, DS_WRITE_B32, 0u, addr, (uint32_t)c->Outputs[r].VgprBase + ch, 0u,
                        (uint16_t)(layout->Slot[r] * PS4_GCN_LS_SLOT_BYTES + ch * 4u), 0, 1, 0);
    emit_waitcnt(c, WAITCNT_LGKM0);
    emit_sopp(c, SOPP_ENDPGM, 0);
}

/* Store the components in mask of four consecutive VGPRs in a tessellation ring. */
static void
emit_tess_ring_store(GCN_CTX *c, uint32_t mask, uint32_t vdata, uint32_t addr, uint32_t srsrc,
                     uint32_t soffset, uint32_t offset)
{
    static const uint32_t ops[] = {0u, MUBUF_STORE_DWORD, MUBUF_STORE_DWORDX2,
                                   MUBUF_STORE_DWORDX3, MUBUF_STORE_DWORDX4};
    uint32_t ch = 0u, count;

    while (mask >> ch)
    {
        if (!((mask >> ch) & 1u))
        {
            ++ch;
            continue;
        }
        for (count = 1u; (mask >> (ch + count)) & 1u; ++count);
        emit_mubuf_ex(c, ops[count], vdata + ch, addr, srsrc, soffset, 1u, 0u, 1u, offset + ch * 4u, count);
        ch += count;
    }
}

static void
emit_hs_prologue(GCN_CTX *c)
{
    const PS4_GCN_TESS_LAYOUT *layout = c->TessLayout;

    emit_scratch_prologue(c);
    emit_sop1(c, SOP1_MOV_B32, GCN_SRC_M0, GCN_SRC_NEG1_INT); /* No LDS clamp. */
    /* The inline slots and the table follow the pixel shader, except that SRV0 and
     * SAMP0 have no inline copy. */
    if (c->CbSlots[0] != PS4_GCN_UNUSED_BINDING)
    {
        emit_sop1(c, SOP1_MOV_B64, SGPR_CB0_ALIGNED + 0u, SGPR_INLINE_CB0 + 0u);
        emit_sop1(c, SOP1_MOV_B64, SGPR_CB0_ALIGNED + 2u, SGPR_INLINE_CB0 + 2u);
    }
    emit_offchip_copy(c);
    emit_sop1(c, SOP1_MOV_B64, SGPR_HS_FACTOR_ALIGNED + 0u, SGPR_HS_FACTOR_V + 0u);
    emit_sop1(c, SOP1_MOV_B64, SGPR_HS_FACTOR_ALIGNED + 2u, SGPR_HS_FACTOR_V + 2u);
    touch_sgpr_range(c, SGPR_HS_FACTOR_ALIGNED, 4u);
    if (c->PersistentCb4Sgpr)
        load_srv_table(c, SMRD_LOAD_DWORDX4, c->PersistentCb4Sgpr, PS4_PS_TBL_CB_EXT_BYTES);
    if (c->SamplerSlots[0] != PS4_GCN_UNUSED_BINDING)
        load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_SAMP0_ALIGNED, PS4_PS_TBL_SAMP_DW(0u) * 4u);

    emit_vop3(c, VOP3_BFE_U32, c->HsPointIdVgpr, GCN_VSRC(1u), GCN_SRC_ZERO + 8u, GCN_SRC_ZERO + 5u, 0u, 0u, 0u);
    emit_vop2_imm(c, VOP2_AND_B32, c->TessPatchVgpr, 0xffu, 1u);
    emit_vop2_imm(c, VOP2_MUL_I32_I24, c->HsInputBaseVgpr,
                  layout->InputControlPoints * layout->Ls.VertexBytes, c->TessPatchVgpr);
    if (layout->HsPointBytes)
        emit_tess_patch_address(c, c->HsOutputBaseVgpr, layout->InputControlPoints * layout->Ls.VertexBytes,
                                layout->OutputControlPoints * layout->HsPointBytes);
}

/* Write the output control point of each lane for the domain shader. Without a
 * control-point phase it is the input control point with the same index. */
static void
emit_hs_point_outputs(GCN_CTX *c, int copy_input)
{
    const PS4_GCN_TESS_LAYOUT *layout = c->TessLayout;
    const uint32_t addr = c->ScratchAddr[0], input = c->ScratchAddr[1];
    uint32_t r, ch;

    if (!layout->PointBytes)
        return;
    emit_vop2_imm(c, VOP2_MUL_I32_I24, addr, layout->OutputControlPoints, c->TessPatchVgpr);
    emit_vop2(c, VOP2_ADD_I32, addr, GCN_VSRC(c->HsPointIdVgpr), addr);
    emit_vop2_imm(c, VOP2_MUL_I32_I24, addr, layout->PointBytes, addr);
    if (copy_input)
    {
        emit_vop2_imm(c, VOP2_MUL_I32_I24, input, layout->Ls.VertexBytes, c->HsPointIdVgpr);
        emit_vop2(c, VOP2_ADD_I32, input, GCN_VSRC(c->HsInputBaseVgpr), input);
    }
    for (r = 0u; r < MAX_IO_REGS; ++r)
    {
        uint32_t vdata = c->ScratchRes[0];

        if (!layout->PointMask[r])
            continue;
        if (copy_input)
        {
            emit_waitcnt(c, WAITCNT_VM0); /* The previous store has read the registers. */
            for (ch = 0u; ch < 4u; ++ch)
                if (layout->PointMask[r] & (1u << ch))
                    emit_ds(c, DS_READ_B32, vdata + ch, input, 0u, 0u,
                            (uint16_t)(layout->Ls.Slot[r] * PS4_GCN_LS_SLOT_BYTES + ch * 4u), 1, 0, 0);
            emit_waitcnt(c, WAITCNT_LGKM0);
        }
        else
            vdata = (uint32_t)c->Outputs[r].VgprBase;
        emit_tess_ring_store(c, layout->PointMask[r], vdata, addr, SGPR_OFFCHIP_ALIGNED,
                             SGPR_HS_OFFCHIP_OFFSET, layout->PointSlot[r] * PS4_GCN_LS_SLOT_BYTES);
    }
    emit_waitcnt(c, WAITCNT_VM0);
}

/* Write the output control points that the fork and join phases read, and wait
 * until every wave of the thread group has done so. */
static void
emit_hs_point_lds(GCN_CTX *c)
{
    const PS4_GCN_TESS_LAYOUT *layout = c->TessLayout;
    const uint32_t addr = c->ScratchAddr[0];
    uint32_t r, ch;

    if (!layout->HsPointBytes)
        return;
    emit_vop2_imm(c, VOP2_MUL_I32_I24, addr, layout->HsPointBytes, c->HsPointIdVgpr);
    emit_vop2(c, VOP2_ADD_I32, addr, GCN_VSRC(c->HsOutputBaseVgpr), addr);
    for (r = 0u; r < MAX_IO_REGS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
            if (layout->HsPointMask[r] & (1u << ch))
                emit_ds(c, DS_WRITE_B32, 0u, addr, (uint32_t)c->Outputs[r].VgprBase + ch, 0u,
                        (uint16_t)(layout->HsPointSlot[r] * PS4_GCN_LS_SLOT_BYTES + ch * 4u), 0, 1, 0);
    emit_waitcnt(c, WAITCNT_LGKM0);
    emit_sopp(c, SOPP_BARRIER, 0);
}

/* VGPRs of an HS output register. The registers in mask are dense. */
static uint32_t
hs_output_vgpr(const GCN_CTX *c, const uint8_t *mask, uint32_t reg)
{
    uint32_t r, vgpr = c->HsOutputVgprBase;

    for (r = 0u; r < reg; ++r)
        if (mask[r])
            vgpr += 4u;
    return vgpr;
}

/* Runs in the lanes of control point 0, after the last fork or join phase. */
static void
emit_hs_patch_outputs(GCN_CTX *c, const uint8_t *patch_registers)
{
    const PS4_GCN_TESS_LAYOUT *layout = c->TessLayout;
    const uint32_t addr = c->ScratchAux[1], value = c->ScratchAddr[0];
    uint32_t i, r;

    /* The control word goes in front of the factors of patch 0. */
    emit_v_mov_imm(c, value, 0x80000000u);
    emit_vop2_imm(c, VOP2_MUL_I32_I24, addr, layout->FactorDwords * 4u, c->TessPatchVgpr);
    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(c->TessPatchVgpr), 0u, 0u, 0u, 0u);
    emit_sop1(c, SOP1_AND_SAVEEXEC_B64, SGPR_SCRATCH0, GCN_SRC_VCC_LO);
    emit_tess_ring_store(c, 1u, value, addr, SGPR_HS_FACTOR_ALIGNED, SGPR_HS_FACTOR_OFFSET, 0u);
    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, SGPR_SCRATCH0);
    for (i = 0u; i < layout->FactorDwords; ++i)
    {
        const uint32_t location = c->HsFactor[i] - 1u;

        emit_vop1(c, VOP1_MOV_B32, value + 1u + i,
                  GCN_VSRC(hs_output_vgpr(c, patch_registers, location / 4u) + location % 4u));
    }
    emit_tess_ring_store(c, layout->FactorDwords > 2u ? 15u : 3u, value + 1u, addr, SGPR_HS_FACTOR_ALIGNED,
                         SGPR_HS_FACTOR_OFFSET, 4u);
    if (layout->FactorDwords > 4u)
        emit_tess_ring_store(c, 3u, value + 5u, addr, SGPR_HS_FACTOR_ALIGNED, SGPR_HS_FACTOR_OFFSET, 20u);

    if (layout->PatchBytes)
    {
        const uint32_t patch_addr = c->ScratchAux[2]; /* The factor stores still use addr. */

        emit_tess_patch_address(c, patch_addr, layout->OutputControlPoints * layout->PointBytes, layout->PatchBytes);
        for (r = 0u; r < PS4_GCN_PATCH_CONSTANT_REGISTERS; ++r)
            if (layout->PatchMask[r])
                emit_tess_ring_store(c, layout->PatchMask[r], hs_output_vgpr(c, patch_registers, r), patch_addr,
                                     SGPR_OFFCHIP_ALIGNED, SGPR_HS_OFFCHIP_OFFSET,
                                     layout->PatchSlot[r] * PS4_GCN_LS_SLOT_BYTES);
    }
}

static uint32_t
gs_output_vgpr(const GCN_CTX *c, uint32_t output)
{
    return (uint32_t)c->Outputs[(output - 1u) / 4u].VgprBase + (output - 1u) % 4u;
}

static void
emit_epilogue(GCN_CTX *c)
{
    uint32_t i;

    if (c->Stage == PS4_GCN_STAGE_CS)
    {
        emit_waitcnt(c, WAITCNT_VM_LGKM);
        emit_sopp(c, SOPP_ENDPGM, 0);
        return;
    }

    /* Restore exact live coverage EXEC mask right before exports so helper lanes
     * and discarded pixels are masked out while early-returned lanes still export. */
    if (c->UsesEarlyRet)
        emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, c->SgprLiveMask);
    else if (c->NeedsWqm)
        emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->SgprLiveMask);
    else if (c->UsesKill)
        emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, c->SgprLiveMask);

    if (c->Stage == PS4_GCN_STAGE_VS)
    {
        int pos_reg = -1;
        uint32_t distances[8] = {0};
        uint32_t distance_count = 0u;
        const uint32_t misc = c->GsLayerOut || c->GsViewportOut;

        if (c->SoDecl)
            emit_vs_stream_output(c);

        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            const IO_DECL *out = &c->Outputs[i];
            uint32_t comp;

            if (pos_reg < 0 && out->SysVal == PS4_SV_POSITION)
                pos_reg = (int)i;
            if (out->ClipMask & out->CullMask)
            {
                ctx_fail(c, "VS output %u overlaps clip and cull distances", i);
                return;
            }
            /* Planes have no hardware ordering requirement. Pack live components
             * together, including clip and cull semantics sharing one register. */
            for (comp = 0u; comp < 4u; ++comp)
            {
                uint32_t bit = 1u << comp;
                if (!((out->ClipMask | out->CullMask) & bit))
                    continue;
                if (distance_count >= 8u)
                {
                    ctx_fail(c, "VS exports more than eight clip/cull distances");
                    return;
                }
                distances[distance_count] = (uint32_t)out->VgprBase + comp;
                c->VsDistanceMasks |= 1u << (distance_count +
                                             ((out->CullMask & bit) ? 8u : 0u));
                ++distance_count;
            }
        }

        /*
         * Liverpool's point primitive path does not produce D3D-compatible
         * user clip/cull behavior through PA_CL_VS_OUT_CNTL. Cull a point by
         * moving it outside clip space when any exported distance is negative.
         * Triangle/line paths keep the hardware clip/cull masks.
         */
        if ((c->Options & PS4_GCN_COMPILE_VS_POINT_CLIP) && distance_count && pos_reg >= 0)
        {
            uint32_t w = (uint32_t)c->Outputs[pos_reg].VgprBase + 3u;
            for (i = 0u; i < distance_count; ++i)
            {
                uint32_t outside = distances[i];
                emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO,
                          GCN_VSRC(outside), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
                emit_vop1(c, VOP1_MOV_B32, outside, GCN_VSRC(w));
                emit_vop2_imm(c, VOP2_AND_B32, outside, 0x7fffffffu, outside);
                emit_vop2(c, VOP2_ADD_F32, outside, GCN_VSRC(outside), outside);
                emit_vop2(c, VOP2_ADD_F32, outside, GCN_SRC_ONE_F32, outside);
                emit_vop3(c, VOP3_CNDMASK_B32,
                          (uint32_t)c->Outputs[pos_reg].VgprBase,
                          GCN_VSRC((uint32_t)c->Outputs[pos_reg].VgprBase),
                          GCN_VSRC(outside), GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
        }

        /* CIK requires DONE on the last position export, never on PARAM. */
        if (pos_reg >= 0 && c->Outputs[pos_reg].VgprBase >= 0)
        {
            uint32_t vb = (uint32_t)c->Outputs[pos_reg].VgprBase;
            emit_exp(c, EXP_POS0, vb + 0u, vb + 1u, vb + 2u, vb + 3u,
                     0xFu, distance_count == 0u && !misc, 0u);
        }
        else
        {
            uint32_t z = c->ScratchRes[0];
            emit_v_mov_imm(c, z, 0u);
            emit_exp(c, EXP_POS0, z, z, z, z, 0xFu, distance_count == 0u && !misc, 0u);
        }

        /* The misc vector precedes the distances: Z = render target array index,
         * W = viewport array index. */
        if (c->GsLayerOut && c->GsOneLayer)
        {
            const uint32_t slot = c->ScratchRes[0];

            /* The scissor of the last viewport is empty, which drops the other layers. */
            emit_vop2_imm(c, VOP2_XOR_B32, slot, c->GsOneLayer - 1u, gs_output_vgpr(c, c->GsLayerOut));
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(slot), 0u, 0u, 0u, 0u);
            emit_vop3(c, VOP3_CNDMASK_B32, slot, GCN_SRC_ZERO + PS4_GCN_GS_EMPTY_VIEWPORT,
                      c->GsViewportOut ? GCN_VSRC(gs_output_vgpr(c, c->GsViewportOut)) : GCN_SRC_ZERO,
                      GCN_SRC_VCC_LO, 0u, 0u, 0u);
            emit_exp(c, EXP_POS0 + 1u, 0u, 0u, 0u, slot, 8u, distance_count == 0u, 0u);
        }
        else if (misc)
            emit_exp(c, EXP_POS0 + 1u, 0u, 0u,
                     c->GsLayerOut ? gs_output_vgpr(c, c->GsLayerOut) : 0u,
                     c->GsViewportOut ? gs_output_vgpr(c, c->GsViewportOut) : 0u,
                     (c->GsLayerOut ? 4u : 0u) | (c->GsViewportOut ? 8u : 0u),
                     distance_count == 0u, 0u);

        for (i = 0u; i < distance_count; i += 4u)
        {
            uint32_t live = distance_count - i;
            emit_exp(c, EXP_POS0 + 1u + misc + i / 4u,
                     distances[i], distances[i + 1u], distances[i + 2u], distances[i + 3u],
                     live >= 4u ? 0xFu : (1u << live) - 1u, live <= 4u, 0u);
        }

        /* Export param0..param(ParamCount-1), always with DONE=0 */
        for (i = 0u; i < MAX_IO_REGS; ++i)
        {
            if (!c->Outputs[i].Declared || c->Outputs[i].AttrIdx < 0 || c->Outputs[i].VgprBase < 0)
                continue;
            {
                uint32_t vb = (uint32_t)c->Outputs[i].VgprBase;
                emit_exp(c, EXP_PARAM0 + (uint32_t)c->Outputs[i].AttrIdx,
                         vb + 0u, vb + 1u, vb + 2u, vb + 3u, 0xFu, 0u, 0u);
            }
        }
        if (c->Options & PS4_GCN_COMPILE_VS_PRIMITIVE_ID)
            emit_exp(c, EXP_PARAM0 + c->ParamCount - 1u, is_domain_shader(c) ? DS_PRIMITIVE_ID_VGPR : 2u, 0u, 0u, 0u, 1u, 0u, 0u);
        else if (c->GsPrimitiveIdOut)
            emit_exp(c, EXP_PARAM0 + c->ParamCount - 1u,
                     gs_output_vgpr(c, c->GsPrimitiveIdOut), 0u, 0u, 0u, 1u, 0u, 0u);
    }
    else
    {
        /* PS exports: optional mrtz, then enabled MRT outputs (last has DONE=1). */
        uint32_t mrt_regs[8];
        uint32_t mrt_cnt = 0u;
        uint32_t mask = (c->Options & PS4_GCN_COMPILE_MRT0_ONLY) ? 1u : 0xffu;

        if (c->Options & PS4_GCN_COMPILE_MRT)
            mask = (c->Options & PS4_GCN_COMPILE_MRT_MASK) >> PS4_GCN_COMPILE_MRT_SHIFT;
        for (i = 0u; i < 8u; ++i)
        {
            if ((mask & (1u << i)) && c->Outputs[i].Declared && c->Outputs[i].VgprBase >= 0)
                mrt_regs[mrt_cnt++] = i;
        }

        int export_mask = c->UsesCoverageOut && (c->Options & PS4_GCN_COMPILE_PS_MSAA_MASK);
        if (c->UsesCoverageOut && !export_mask)
        {
            /* In the 1x rasterizer only bit 0 changes the final sample coverage. */
            uint32_t sample = c->ScratchRes[0];
            emit_vop2(c, VOP2_AND_B32, sample, GCN_SRC_ONE_INT, c->CoverageOutVgpr);
            emit_vop3(c, VOP3_CMP_NE_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(sample), 0u, 0u, 0u, 0u);
            emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
        }

        if (export_mask && c->UsesDepthOut)
            emit_exp(c, EXP_MRTZ, c->DepthOutVgpr, 0u, c->CoverageOutVgpr, 0u, 0x5u, !mrt_cnt, 1u);
        else if (export_mask)
        {
            /* CIK UINT16_ABGR compressed MRTZ: sample mask in Y[15:0]. */
            touch_vgpr(c, c->CoverageOutVgpr);
            emit_dw(c, 0xF8000000u | (1u << 12) | ((!mrt_cnt) << 11) | (1u << 10) | (EXP_MRTZ << 4) | 0xCu);
            emit_dw(c, c->CoverageOutVgpr << 8);
        }
        else if (c->UsesDepthOut)
        {
            emit_exp(c, EXP_MRTZ, c->DepthOutVgpr, 0u, 0u, 0u, 0x1u,
                     (mrt_cnt == 0u) ? 1u : 0u, 1u);
        }

        if (mrt_cnt == 0u && !export_mask)
        {
            if (!c->UsesDepthOut && ((c->Options & PS4_GCN_COMPILE_MRT) || c->UsesCoverageOut))
                emit_exp(c, EXP_NULL, 0u, 0u, 0u, 0u, 0u, 1u, 1u);
            else if (!c->UsesDepthOut)
            {
                uint32_t z = c->ScratchRes[0];
                emit_v_mov_imm(c, z, 0u);
                emit_exp(c, EXP_MRT0, z, z, z, z, 0xFu, 1u, 1u);
            }
        }
        else
        {
            for (i = 0u; i < mrt_cnt; ++i)
            {
                uint32_t r = mrt_regs[i];
                uint32_t vb = (uint32_t)c->Outputs[r].VgprBase;
                uint32_t done = (i + 1u == mrt_cnt) ? 1u : 0u;
                uint32_t target = (c->Options & PS4_GCN_COMPILE_MRT) ? i : r;
                uint32_t integer = integer_export_mode(c->Options, r);
                if (integer)
                    emit_integer_color(c, EXP_MRT0 + target, vb, done, integer);
                else if (c->Options & (1u << r))
                    emit_packed_color(c, EXP_MRT0 + target, vb, done, VOP3_CVT_PKRTZ_F16_F32);
                else
                    emit_exp(c, EXP_MRT0 + target, vb + 0u, vb + 1u, vb + 2u, vb + 3u,
                             0xFu, done, 1u);
            }
        }
    }

    emit_sopp(c, SOPP_ENDPGM, 0);
}

/* ============================================================================
 * Operand Load & Store Helpers (Full Dynamic CB / ICB / x# Indexing Support!)
 * ============================================================================ */

/* Load a scalar tessellation input. Zero: the current phase does not declare it. */
static int
load_tess_scalar(GCN_CTX *c, uint32_t reg_type, uint32_t dst_v)
{
    if (reg_type == SM4_RT_PRIMID && c->TessReadsPrimitiveId)
        emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(is_domain_shader(c) ? DS_PRIMITIVE_ID_VGPR : 0u));
    else if (reg_type == SM5_RT_OUTPUT_CONTROL_POINT_ID && c->HsReadsPointId)
        emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(c->HsPointIdVgpr));
    else if (c->HsReadsInstanceId &&
             reg_type == (c->HsPhase == HS_PHASE_FORK ? SM5_RT_FORK_INSTANCE_ID : SM5_RT_JOIN_INSTANCE_ID))
        emit_v_mov_imm(c, dst_v, c->HsInstanceId);
    else
        return 0;
    return 1;
}

/* Loads or stores one DWORD of each lane's scratch memory, at offset or, unless addr_v is
 * UINT32_MAX, at addr_v + offset. A load may use one VGPR for the address and the result. */
static void
emit_scratch_access(GCN_CTX *c, uint32_t op, uint32_t data_v, uint32_t addr_v, uint32_t offset)
{
    const int relative = addr_v != UINT32_MAX;

    if (offset > MUBUF_MAX_OFFSET)
    {
        const uint32_t high_v = op == MUBUF_LOAD_DWORD ? data_v : c->ScratchVgpr;

        if (relative)
            emit_vop2_imm(c, VOP2_ADD_I32, high_v, offset & ~MUBUF_MAX_OFFSET, addr_v);
        else
            emit_v_mov_imm(c, high_v, offset & ~MUBUF_MAX_OFFSET);
        addr_v = high_v;
        offset &= MUBUF_MAX_OFFSET;
    }
    emit_mubuf(c, op, data_v, addr_v == UINT32_MAX ? 0u : addr_v, SGPR_SCRATCH_DESC,
               SGPR_SCRATCH_WAVE_OFFSET, addr_v != UINT32_MAX, offset);
    if (op == MUBUF_LOAD_DWORD)
        emit_waitcnt(c, WAITCNT_VM0);
}

/* The same for component comp of the element that vidx selects. Clobbers vidx. */
static void
emit_scratch_element(GCN_CTX *c, uint32_t op, const IDX_TEMP_DECL *xt, uint32_t vidx, uint32_t comp, uint32_t data_v)
{
    emit_vop2_imm(c, VOP2_MIN_U32, vidx, xt->Count, vidx);
    emit_vop2_imm(c, VOP2_MUL_I32_I24, vidx, xt->Comps * 4u, vidx);
    emit_scratch_access(c, op, data_v, vidx, xt->ScratchOffset + comp * 4u);
}

/* The VGPR of an r# component. The caller has checked the register number. */
static uint32_t
temp_vgpr(GCN_CTX *c, uint32_t reg, uint32_t comp)
{
    uint32_t loc;

    if (c->Layout == GCN_LAYOUT_FIXED)
        return c->TempVgprBase + reg * 4u + comp;
    loc = c->TempLoc[reg * 4u + comp];
    if (loc == TEMP_UNUSED)
    {
        ctx_fail(c, "The scan missed a use of temp r%u component %u", reg, comp);
        return 0u;
    }
    return loc;
}

static void
emit_point_ring_read(GCN_CTX *c, uint32_t dst, uint32_t base, uint32_t addr,
                     uint32_t component_offset, uint32_t slc)
{
    if (component_offset > 0xfffu)
    {
        emit_vop2_imm(c, VOP2_ADD_I32, addr, component_offset & ~0xfffu, base);
        base = addr;
    }
    emit_mubuf_flags(c, MUBUF_LOAD_DWORD, dst, base, 0u, GCN_SRC_ZERO,
                     1u, 0u, 1u, slc, component_offset & 0xfffu, 1u);
}

/* Input component of one GS vertex, straight from the ESGS ring. The prologue
 * has turned the vertex offsets into bytes. */
static void
emit_gs_input_read(GCN_CTX *c, uint32_t dst, uint32_t base, uint32_t reg, uint32_t comp)
{
    uint32_t r, ch, item = 0u;

    if (!(c->Inputs[reg].Mask & (1u << comp)))
    {
        emit_v_mov_imm(c, dst, 0u);
        return;
    }
    for (r = 0u; r <= reg; ++r)
        for (ch = 0u; ch < (r < reg ? 4u : comp); ++ch)
            item += (c->Inputs[r].Mask >> ch) & 1u;
    emit_point_ring_read(c, dst, base, dst, item * 64u * 4u, 0u);
    emit_waitcnt(c, WAITCNT_VM0);
}

/* The VGPR of an r# component, which is load_v if a load from scratch memory is needed. */
static uint32_t
read_temp_vgpr(GCN_CTX *c, uint32_t reg, uint32_t comp, uint32_t load_v)
{
    const uint32_t v = temp_vgpr(c, reg, comp);

    if (!(v & TEMP_IN_SCRATCH))
        return v;
    emit_scratch_access(c, MUBUF_LOAD_DWORD, load_v, UINT32_MAX, v & ~TEMP_IN_SCRATCH);
    return load_v;
}

/* The same for an element of an indexable array. */
static uint32_t
read_idx_temp_vgpr(GCN_CTX *c, const IDX_TEMP_DECL *xt, uint32_t element, uint32_t comp, uint32_t load_v)
{
    if (!xt->InScratch)
        return xt->VgprBase + element * xt->Comps + comp;
    emit_scratch_access(c, MUBUF_LOAD_DWORD, load_v, UINT32_MAX,
                        xt->ScratchOffset + (element * xt->Comps + comp) * 4u);
    return load_v;
}

/* Reads component comp of the element of x# that vidx selects. An index out of range
 * gives the first element, or in scratch memory an extra one. Clobbers vidx and vk. */
static void
emit_idx_temp_select(GCN_CTX *c, const IDX_TEMP_DECL *xt, uint32_t vidx, uint32_t vk, uint32_t comp, uint32_t dst_v)
{
    uint32_t k;

    if (xt->InScratch)
    {
        emit_scratch_element(c, MUBUF_LOAD_DWORD, xt, vidx, comp, dst_v);
        return;
    }
    emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(xt->VgprBase + comp));
    for (k = 1u; k < xt->Count; ++k)
    {
        if (k <= 64u)
        {
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                      0x80u + k, GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
        }
        else
        {
            emit_v_mov_imm(c, vk, k);
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                      GCN_VSRC(vk), GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
        }
        emit_vop3(c, VOP3_CNDMASK_B32, dst_v, GCN_VSRC(dst_v),
                  GCN_VSRC(xt->VgprBase + k * xt->Comps + comp),
                  GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }
}

static uint32_t
resolve_rel_index_vgpr(GCN_CTX *c, const DXBC_INDEX *idx, uint32_t dst_v)
{
    uint32_t base_v = c->TempVgprBase;

    if (idx->RelSubHasRel && !idx->RelNested)
    {
        /* These two hold nothing while operands are loaded. */
        const uint32_t vidx = c->ScratchAux[2], vk = c->ScratchAux[3];
        const IDX_TEMP_DECL *xt = idx->RelRegIdx < c->IdxTempCount ? &c->IdxTemps[idx->RelRegIdx] : NULL;

        if (!xt || !xt->Declared || (idx->RelComp & 3u) >= xt->Comps || idx->RelSubRegIdx >= c->NumTemps)
        {
            ctx_fail(c, "Relative index register x%u is not declared", idx->RelRegIdx);
            return dst_v;
        }
        emit_vop2_imm(c, VOP2_ADD_I32, vidx, idx->RelSubIdx,
                      read_temp_vgpr(c, idx->RelSubRegIdx, idx->RelSubComp, vidx));
        emit_idx_temp_select(c, xt, vidx, vk, idx->RelComp & 3u, dst_v);
        if (idx->Imm)
            emit_vop2_imm(c, VOP2_ADD_I32, dst_v, idx->Imm, dst_v);
        return dst_v;
    }
    if (c->TessLayout && (idx->RelNested || idx->RelRegType == SM4_RT_INPUT ||
                          (idx->RelRegType == SM4_RT_TEMP && idx->RelRegIdx >= c->NumTemps) ||
                          (idx->RelRegType != SM4_RT_TEMP && idx->RelRegType != SM4_RT_INDEXABLE_TEMP)))
    {
        if (idx->RelNested || !load_tess_scalar(c, idx->RelRegType, dst_v))
            ctx_fail(c, "Unsupported tessellation relative index register type 0x%x", idx->RelRegType);
        else if (idx->Imm)
            emit_vop2_imm(c, VOP2_ADD_I32, dst_v, idx->Imm, dst_v);
        return dst_v;
    }
    if (c->Stage == PS4_GCN_STAGE_GS && idx->RelRegType != SM4_RT_TEMP &&
        idx->RelRegType != SM4_RT_INDEXABLE_TEMP)
    {
        if (idx->RelRegType == SM4_RT_PRIMID && c->GsReadsPrimitiveId)
            base_v = GS_PRIMITIVE_ID_VGPR;
        else if (idx->RelRegType == SM5_RT_GS_INSTANCE_ID && c->GsReadsInstanceId)
            base_v = GS_INSTANCE_ID_VGPR;
        else if (idx->RelRegType == SM4_RT_INPUT && idx->RelHasSubIdx &&
                 idx->RelRegIdx < c->GsInputVertices && idx->RelSubIdx < MAX_IO_REGS &&
                 c->Layout != GCN_LAYOUT_FIXED)
        {
            emit_gs_input_read(c, dst_v, gs_vertex_offset_vgpr(idx->RelRegIdx), idx->RelSubIdx, idx->RelComp & 3u);
            base_v = dst_v;
        }
        else if (idx->RelRegType == SM4_RT_INPUT && idx->RelHasSubIdx &&
                 idx->RelRegIdx < c->GsInputVertices && idx->RelSubIdx < MAX_IO_REGS &&
                 c->Inputs[idx->RelSubIdx].GsVgprBase[idx->RelRegIdx] >= 0)
            base_v = (uint32_t)c->Inputs[idx->RelSubIdx].GsVgprBase[idx->RelRegIdx] +
                     (idx->RelComp & 3u);
        else
        {
            ctx_fail(c, "Unsupported GS relative index register type 0x%x", idx->RelRegType);
            return dst_v;
        }
        if (idx->Imm == 0u)
            emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(base_v));
        else
            emit_vop2_imm(c, VOP2_ADD_I32, dst_v, idx->Imm, base_v);
        return dst_v;
    }
    if (idx->RelRegType == SM4_RT_TEMP && idx->RelRegIdx < c->NumTemps)
    {
        base_v = read_temp_vgpr(c, idx->RelRegIdx, idx->RelComp & 3u, dst_v);
        if (idx->Imm == 0u)
        {
            if (base_v != dst_v)
                emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(base_v));
        }
        else
        {
            emit_vop2_imm(c, VOP2_ADD_I32, dst_v, idx->Imm, base_v);
        }
        return dst_v;
    }
    if (idx->RelRegType == SM4_RT_INPUT && idx->RelRegIdx < MAX_IO_REGS &&
        c->Inputs[idx->RelRegIdx].VgprBase >= 0)
    {
        base_v = (uint32_t)c->Inputs[idx->RelRegIdx].VgprBase + (idx->RelComp & 3u);
        if (idx->Imm == 0u)
            emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(base_v));
        else
            emit_vop2_imm(c, VOP2_ADD_I32, dst_v, idx->Imm, base_v);
        return dst_v;
    }
    if (idx->RelRegType == SM4_RT_INDEXABLE_TEMP && idx->RelRegIdx < c->IdxTempCount &&
        c->IdxTemps[idx->RelRegIdx].Declared)
    {
        uint32_t sub = idx->RelHasSubIdx ? idx->RelSubIdx : 0u;
        base_v = read_idx_temp_vgpr(c, &c->IdxTemps[idx->RelRegIdx], sub, idx->RelComp & 3u, dst_v);
        if (idx->Imm == 0u)
        {
            if (base_v != dst_v)
                emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(base_v));
        }
        else
            emit_vop2_imm(c, VOP2_ADD_I32, dst_v, idx->Imm, base_v);
        return dst_v;
    }
    ctx_fail(c, "Unsupported relative index register type 0x%x", idx->RelRegType);
    return dst_v;
}

/*
 * Loads component comp of element vidx of a large immediate constant buffer. A
 * select per element would make the shader huge, so the first use puts a copy
 * into the code, and a buffer descriptor made from the program counter covers
 * it. The copy ends with a zero element for all indices out of range.
 */
static void
emit_icb_memory_load(GCN_CTX *c, uint32_t vidx, uint32_t comp, uint32_t dst_v)
{
    const uint32_t dwords = (c->IcbVec4Count + 1u) * 4u;
    uint32_t i, delta;

    if (!c->IcbCodePos)
    {
        emit_sopp(c, SOPP_BRANCH, (int16_t)dwords);
        c->IcbCodePos = c->CodeLen;
        for (i = 0u; i < dwords; ++i)
            emit_dw(c, i < c->IcbVec4Count * 4u ? c->IcbData[i] : 0u);
    }
    emit_sop1(c, SOP1_GETPC_B64, SGPR_SCRATCH0, 0u); /* The address of the next instruction. */
    delta = (c->IcbCodePos - c->CodeLen) * 4u;
    emit_sop2(c, SOP2_ADD_U32, SGPR_SCRATCH0, SGPR_SCRATCH0, GCN_SRC_LITERAL);
    emit_dw(c, delta);
    emit_sop2(c, SOP2_ADDC_U32, SGPR_SCRATCH0 + 1u, SGPR_SCRATCH0 + 1u, GCN_SRC_NEG1_INT);
    emit_sop1_lit(c, SOP1_MOV_B32, SGPR_SCRATCH0 + 2u, dwords * 4u);
    emit_sop1_lit(c, SOP1_MOV_B32, SGPR_SCRATCH0 + 3u, CIK_RAW_BUFFER_WORD3);
    emit_vop2_imm(c, VOP2_MIN_U32, vidx, c->IcbVec4Count, vidx);
    emit_vop2_imm(c, VOP2_LSHLREV_B32, vidx, 4u, vidx);
    emit_mubuf(c, MUBUF_LOAD_DWORD, dst_v, vidx, SGPR_SCRATCH0, GCN_SRC_ZERO, 1u, comp * 4u);
    emit_waitcnt(c, WAITCNT_VM0);
}

static void
emit_relative_io_ch(GCN_CTX *c, const DXBC_OPERAND *op, IO_DECL *io, uint32_t comp,
                    uint32_t value_v, int store, const uint32_t *barycentric)
{
    const DXBC_INDEX *idx = &op->Idx[0];
    uint32_t first, end, r, base = idx->Imm;
    if (op->Order != 1u || base >= MAX_IO_REGS || !(end = io[base].IndexEnd[comp]))
    {
        ctx_fail(c, "Relative I/O register %u component %u has no dcl_indexRange", base, comp);
        return;
    }
    first = io[base].IndexFirst[comp];

    /* Each lane selects from the declared span; no hardware-relative VGPR can escape it. */
    resolve_rel_index_vgpr(c, idx, c->IoIndexVgpr);
    if (!store)
        emit_v_mov_imm(c, value_v, 0u);
    for (r = first; r < end; ++r)
    {
        uint32_t io_v;
        if (io[r].VgprBase < 0 || !(io[r].Mask & (1u << comp)))
            continue;
        if (io[r].SysVal != PS4_SV_UNDEFINED || (io[r].SampleIndexMask & (1u << comp)))
        {
            ctx_fail(c, "Relative I/O register %u selects system value %u", r, io[r].SysVal);
            return;
        }
        if (barycentric)
        {
            if (io[r].InterpMode != io[base].InterpMode || io[r].AttrIdx < 0)
            {
                ctx_fail(c, "Inconsistent interpolation in dcl_indexRange for attribute evaluation");
                return;
            }
            io_v = c->ScratchAddr[4];
            emit_ps_interp_ch(c, io_v, barycentric[0], barycentric[1], (uint32_t)io[r].AttrIdx, comp);
        }
        else
            io_v = (uint32_t)io[r].VgprBase + comp;
        emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO + r,
                  GCN_VSRC(c->IoIndexVgpr), 0u, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CNDMASK_B32, store ? io_v : value_v,
                  GCN_VSRC(store ? io_v : value_v), GCN_VSRC(store ? value_v : io_v),
                  GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }
}

/* The same without preloaded inputs. Vertex and reg_v are UINT32_MAX for a
 * relative vertex and a constant register. A lane outside its range reads zero. */
static void
load_relative_gs_ring_input(GCN_CTX *c, uint32_t vertex, uint32_t vertex_v, uint32_t reg_v,
                            uint32_t first, uint32_t end, uint32_t comp, uint32_t dst_v)
{
    const uint32_t relative_vertex = vertex == UINT32_MAX;
    uint32_t base = gs_vertex_offset_vgpr(relative_vertex ? 0u : vertex), r;

    if (relative_vertex)
    {
        emit_vop1(c, VOP1_MOV_B32, c->GsRingVgpr, GCN_VSRC(base));
        for (vertex = 1u; vertex < c->GsInputVertices; ++vertex)
        {
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO + vertex, GCN_VSRC(vertex_v), 0u, 0u, 0u, 0u);
            emit_vop3(c, VOP3_CNDMASK_B32, c->GsRingVgpr, GCN_VSRC(c->GsRingVgpr),
                      GCN_VSRC(gs_vertex_offset_vgpr(vertex)), GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        emit_vop3(c, VOP3_CMP_LT_U32, SGPR_SCRATCH0, GCN_VSRC(vertex_v), GCN_SRC_ZERO + c->GsInputVertices,
                  0u, 0u, 0u, 0u);
        emit_vop1(c, VOP1_MOV_B32, vertex_v, GCN_VSRC(c->GsRingVgpr));
        base = vertex_v;
    }
    if (reg_v == UINT32_MAX)
        emit_gs_input_read(c, dst_v, base, first, comp);
    else
        emit_v_mov_imm(c, dst_v, 0u);
    for (r = first; reg_v != UINT32_MAX && r < end; ++r)
    {
        if (!(c->Inputs[r].Mask & (1u << comp)))
            continue;
        emit_gs_input_read(c, c->GsRingVgpr, base, r, comp);
        emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO + r, GCN_VSRC(reg_v), 0u, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CNDMASK_B32, dst_v, GCN_VSRC(dst_v), GCN_VSRC(c->GsRingVgpr), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }
    if (relative_vertex)
        emit_vop3(c, VOP3_CNDMASK_B32, dst_v, GCN_SRC_ZERO, GCN_VSRC(dst_v), SGPR_SCRATCH0, 0u, 0u, 0u);
}

/* Select v[vertex][register] when either index is relative. Every input is
 * already in VGPRs, so a lane outside the declared range reads zero. */
static void
load_relative_gs_input(GCN_CTX *c, const DXBC_OPERAND *op, uint32_t comp, uint32_t dst_v)
{
    const DXBC_INDEX *vertex_idx = &op->Idx[0], *reg_idx = &op->Idx[1];
    const uint32_t vertex_v = c->ScratchAux[0], reg_v = c->ScratchAux[1];
    uint32_t vertex = vertex_idx->Imm, vertex_end = vertex_idx->Imm + 1u;
    uint32_t first = reg_idx->Imm, end = reg_idx->Imm + 1u, r;

    if (reg_idx->Imm >= MAX_IO_REGS ||
        (reg_idx->HasRel && !(end = c->Inputs[reg_idx->Imm].IndexEnd[comp])))
    {
        ctx_fail(c, "Relative GS input register %u component %u has no dcl_indexRange",
                 reg_idx->Imm, comp);
        return;
    }
    if (vertex_idx->HasRel)
    {
        vertex = 0u;
        vertex_end = c->GsInputVertices;
        resolve_rel_index_vgpr(c, vertex_idx, vertex_v);
    }
    if (reg_idx->HasRel)
    {
        first = c->Inputs[reg_idx->Imm].IndexFirst[comp];
        resolve_rel_index_vgpr(c, reg_idx, reg_v);
    }
    if (c->Layout != GCN_LAYOUT_FIXED)
    {
        load_relative_gs_ring_input(c, vertex_idx->HasRel ? UINT32_MAX : vertex, vertex_v,
                                    reg_idx->HasRel ? reg_v : UINT32_MAX, first, end, comp, dst_v);
        return;
    }
    emit_v_mov_imm(c, dst_v, 0u);
    for (; vertex < vertex_end; ++vertex)
        for (r = first; r < end; ++r)
        {
            if (c->Inputs[r].GsVgprBase[vertex] < 0 || !(c->Inputs[r].Mask & (1u << comp)))
                continue;
            if (vertex_idx->HasRel)
                emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO + vertex,
                          GCN_VSRC(vertex_v), 0u, 0u, 0u, 0u);
            if (reg_idx->HasRel)
                emit_vop3(c, VOP3_CMP_EQ_U32,
                          vertex_idx->HasRel ? SGPR_SCRATCH0 : GCN_SRC_VCC_LO,
                          GCN_SRC_ZERO + r, GCN_VSRC(reg_v), 0u, 0u, 0u, 0u);
            if (vertex_idx->HasRel && reg_idx->HasRel)
                emit_sop2(c, SOP2_AND_B64, GCN_SRC_VCC_LO, GCN_SRC_VCC_LO, SGPR_SCRATCH0);
            emit_vop3(c, VOP3_CNDMASK_B32, dst_v, GCN_VSRC(dst_v),
                      GCN_VSRC((uint32_t)c->Inputs[r].GsVgprBase[vertex] + comp),
                      GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
}

/* Load one component of a control point or patch constant. A control-point index
 * outside the declared range reads other data of the thread group. */
static void
load_tess_input(GCN_CTX *c, const DXBC_OPERAND *op, const IO_DECL *io, uint32_t comp, uint32_t dst_v)
{
    const PS4_GCN_TESS_LAYOUT *layout = c->TessLayout;
    const uint32_t addr = c->ScratchAux[0], tmp = c->ScratchAux[1];
    const uint32_t point = (uint32_t)tess_input_is_point(c, io);
    const int domain = is_domain_shader(c);
    const int output_point = domain || io == c->TessInputs[TESS_INPUT_OUTPUT_POINTS];
    const uint8_t *slots = !point ? layout->PatchSlot : domain ? layout->PointSlot :
                           output_point ? layout->HsPointSlot : layout->Ls.Slot;
    const uint32_t stride = domain ? layout->PointBytes : output_point ? layout->HsPointBytes : layout->Ls.VertexBytes;
    const uint32_t count = output_point ? layout->OutputControlPoints : layout->InputControlPoints;
    const DXBC_INDEX *reg_idx = &op->Idx[point];
    uint32_t base = domain ? (point ? c->DsPointBaseVgpr : c->DsPatchBaseVgpr) :
                    output_point ? c->HsOutputBaseVgpr : c->HsInputBaseVgpr;
    uint32_t first = reg_idx->Imm, end = first + 1u, offset, r;

    if (op->Order != point + 1u || first >= MAX_IO_REGS || !io[first].Declared ||
        (point && !op->Idx[0].HasRel && op->Idx[0].Imm >= count) ||
        (reg_idx->HasRel && !(end = io[first].IndexEnd[comp])))
    {
        ctx_fail(c, "Tessellation input register %u component %u is not declared", first, comp);
        return;
    }
    if (!point && !domain && reg_idx->HasRel)
    {
        emit_relative_io_ch(c, op, c->TessInputs[TESS_INPUT_PATCH], comp, dst_v, 0, NULL);
        return;
    }
    if (reg_idx->HasRel)
        first = io[first].IndexFirst[comp];
    for (r = first; (point || domain) && r < end; ++r)
        if (slots[r] != slots[first] + (r - first)) /* Also catches an unused slot. */
        {
            ctx_fail(c, "Tessellation input registers %u..%u are not consecutive in memory", first, end - 1u);
            return;
        }
    if (!reg_idx->HasRel && !(io[first].Mask & (1u << comp)))
    {
        emit_v_mov_imm(c, dst_v, 0u);
        return;
    }
    if (!point && !domain)
    {
        emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC((uint32_t)io[first].VgprBase + comp));
        return;
    }
    offset = slots[first] * PS4_GCN_LS_SLOT_BYTES + comp * 4u;
    if (point && !op->Idx[0].HasRel)
        offset += op->Idx[0].Imm * stride;
    if (point && op->Idx[0].HasRel)
    {
        resolve_rel_index_vgpr(c, &op->Idx[0], addr);
        emit_vop2_imm(c, VOP2_MUL_I32_I24, addr, stride, addr);
        emit_vop2(c, VOP2_ADD_I32, addr, GCN_VSRC(base), addr);
        base = addr;
    }
    if (reg_idx->HasRel)
    {
        resolve_rel_index_vgpr(c, reg_idx, tmp);
        emit_vop2_imm(c, VOP2_ADD_I32, tmp, 0u - first, tmp);
        emit_vop2_imm(c, VOP2_LSHLREV_B32, tmp, 4u, tmp);
        emit_vop2(c, VOP2_ADD_I32, addr, GCN_VSRC(base), tmp);
        base = addr;
    }
    if (domain)
    {
        if (offset > MUBUF_MAX_OFFSET)
        {
            emit_vop2_imm(c, VOP2_ADD_I32, addr, offset & ~MUBUF_MAX_OFFSET, base);
            base = addr;
        }
        emit_mubuf_ex(c, MUBUF_LOAD_DWORD, dst_v, base, SGPR_OFFCHIP_ALIGNED,
                      ds_saves_offchip_offset(c) ? SGPR_DS_OFFCHIP_SAVED : c->DsOffchipSgpr, 1u, 0u, 1u,
                      offset & MUBUF_MAX_OFFSET, 1u);
        emit_waitcnt(c, WAITCNT_VM0);
        return;
    }
    emit_ds(c, DS_READ_B32, dst_v, base, 0u, 0u, (uint16_t)offset, 1, 0, 0);
    emit_waitcnt(c, WAITCNT_LGKM0);
}

static void
load_operand_ch_typed(GCN_CTX *c, const DXBC_OPERAND *op, uint32_t ch, uint32_t dst_v,
                      int integer_negate)
{
    uint32_t comp = op->Swizzle[ch & 3u] & 3u;

    if (c->TessLayout)
    {
        const IO_DECL *io = tess_input_decls(c, op->RegType);

        if (io)
        {
            load_tess_input(c, op, io, comp, dst_v);
            goto modifiers;
        }
        if (load_tess_scalar(c, op->RegType, dst_v))
            goto modifiers;
        if (op->RegType == SM5_RT_INPUT_DOMAIN_POINT)
        {
            if (!(c->DsDomainMask & (1u << comp)))
            {
                ctx_fail(c, "Domain location component %u is not declared", comp);
                return;
            }
            emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(comp == 2u ? c->DsDomainWVgpr : comp));
            goto modifiers;
        }
        if (op->RegType == SM4_RT_INPUT || (op->RegType == SM4_RT_OUTPUT && c->Stage == PS4_GCN_STAGE_HS))
        {
            ctx_fail(c, "Unsupported tessellation source register type 0x%x", op->RegType);
            return;
        }
    }

    switch (op->RegType)
    {
        case SM4_RT_TEMP:
        {
            uint32_t r = (op->Order >= 1u) ? op->Idx[0].Imm : 0u;
            if (r >= c->NumTemps)
            {
                ctx_fail(c, "Temp register r%u out of range (max %u)", r, c->NumTemps);
                return;
            }
            {
                const uint32_t v = read_temp_vgpr(c, r, comp, dst_v);

                if (v != dst_v)
                    emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(v));
            }
            break;
        }

        case SM4_RT_INPUT:
        {
            uint32_t vertex = c->Stage == PS4_GCN_STAGE_GS && op->Order ?
                              op->Idx[0].Imm : 0u;
            if (c->Stage == PS4_GCN_STAGE_GS &&
                (op->Order != 2u || (!op->Idx[0].HasRel && vertex >= c->GsInputVertices)))
            {
                ctx_fail(c, "GS input vertex %u is not below %u",
                         vertex, c->GsInputVertices);
                return;
            }
            if (c->Stage == PS4_GCN_STAGE_GS && (op->Idx[0].HasRel || op->Idx[1].HasRel))
            {
                load_relative_gs_input(c, op, comp, dst_v);
                break;
            }
            {
            uint32_t r = c->Stage == PS4_GCN_STAGE_GS ? op->Idx[1].Imm :
                         (op->Order >= 1u) ? op->Idx[0].Imm : 0u;
            if (c->Stage == PS4_GCN_STAGE_GS && c->Layout != GCN_LAYOUT_FIXED && r < MAX_IO_REGS)
                emit_gs_input_read(c, dst_v, gs_vertex_offset_vgpr(vertex), r, comp);
            else if (op->Idx[0].HasRel)
                emit_relative_io_ch(c, op, c->Inputs, comp, dst_v, 0, NULL);
            else if (r < MAX_IO_REGS &&
                     (c->Stage == PS4_GCN_STAGE_GS ?
                      vertex < c->GsInputVertices && c->Inputs[r].GsVgprBase[vertex] >= 0 :
                      c->Inputs[r].VgprBase >= 0))
            {
                emit_vop1(c, VOP1_MOV_B32, dst_v,
                          GCN_VSRC((uint32_t)(c->Stage == PS4_GCN_STAGE_GS ?
                              c->Inputs[r].GsVgprBase[vertex] : c->Inputs[r].VgprBase) + comp));
            }
            else
            {
                emit_v_mov_imm(c, dst_v, 0u);
            }
            }
            break;
        }

        case SM4_RT_OUTPUT:
        {
            uint32_t r = (op->Order >= 1u) ? op->Idx[0].Imm : 0u;
            if (op->Idx[0].HasRel)
                emit_relative_io_ch(c, op, c->Outputs, comp, dst_v, 0, NULL);
            else if (r < MAX_IO_REGS && c->Outputs[r].VgprBase >= 0)
            {
                emit_vop1(c, VOP1_MOV_B32, dst_v,
                          GCN_VSRC((uint32_t)c->Outputs[r].VgprBase + comp));
            }
            else
            {
                emit_v_mov_imm(c, dst_v, 0u);
            }
            break;
        }

        case SM4_RT_IMMCONST:
            emit_v_mov_imm(c, dst_v, op->Imm[comp]);
            break;

        case SM4_RT_CONSTBUFFER:
        {
            const DXBC_INDEX *vec_idx = &op->Idx[1];
            uint32_t cb_srsrc = get_cb_sgpr(c, op->Idx[0].Imm);

            if (!vec_idx->HasRel)
            {
                uint32_t dw_off = vec_idx->Imm * 4u + comp;
                if (dw_off <= 255u)
                {
                    emit_smrd(c, SMRD_BUFFER_LOAD_DWORD, SGPR_SCRATCH0, cb_srsrc, 1u, dw_off);
                    emit_waitcnt(c, WAITCNT_LGKM0);
                    emit_vop1(c, VOP1_MOV_B32, dst_v, SGPR_SCRATCH0);
                }
                else
                {
                    emit_sop1_lit(c, SOP1_MOV_B32, SGPR_SCRATCH0 + 1u, dw_off * 4u);
                    emit_smrd(c, SMRD_BUFFER_LOAD_DWORD, SGPR_SCRATCH0, cb_srsrc,
                              0u, SGPR_SCRATCH0 + 1u);
                    emit_waitcnt(c, WAITCNT_LGKM0);
                    emit_vop1(c, VOP1_MOV_B32, dst_v, SGPR_SCRATCH0);
                }
            }
            else
            {
                uint32_t voff = c->ScratchAux[0];
                resolve_rel_index_vgpr(c, vec_idx, voff);
                /* Map invalid indices to the first out-of-bounds vec4 before
                 * byte conversion can wrap them back into the descriptor. */
                emit_sop2(c, SOP2_LSHR_B32, SGPR_SCRATCH0, cb_srsrc + 2u, GCN_SRC_ZERO + 4u);
                emit_vop2(c, VOP2_MIN_U32, voff, SGPR_SCRATCH0, voff);
                emit_vop2_imm(c, VOP2_LSHLREV_B32, voff, 4u, voff);
                emit_mubuf(c, MUBUF_LOAD_DWORD, dst_v, voff, cb_srsrc,
                           GCN_SRC_ZERO, 1u, comp * 4u);
                emit_waitcnt(c, WAITCNT_VM0);
            }
            break;
        }

        case SM4_RT_IMMCONSTBUFFER:
        {
            const DXBC_INDEX *idx = (op->Order >= 1u) ? &op->Idx[0] : NULL;
            if (!c->IcbData || c->IcbVec4Count == 0u)
            {
                emit_v_mov_imm(c, dst_v, 0u);
            }
            else if (!idx || !idx->HasRel)
            {
                uint32_t e = idx ? idx->Imm : 0u;
                uint32_t val = (e < c->IcbVec4Count) ? c->IcbData[e * 4u + comp] : 0u;
                emit_v_mov_imm(c, dst_v, val);
            }
            else
            {
                /* Dynamic ICB lookup via conditional select ladder */
                uint32_t vidx = c->ScratchAux[0];
                uint32_t vval = c->ScratchAux[1];
                uint32_t k;
                resolve_rel_index_vgpr(c, idx, vidx);
                if (c->IcbVec4Count > MAX_SELECTED_ICB_VEC4S)
                {
                    emit_icb_memory_load(c, vidx, comp, dst_v);
                    break;
                }
                emit_v_mov_imm(c, dst_v, c->IcbData[comp]);
                for (k = 1u; k < c->IcbVec4Count; ++k)
                {
                    if (k <= 64u)
                    {
                        emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                                  0x80u + k, GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
                    }
                    else
                    {
                        emit_v_mov_imm(c, vval, k);
                        emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                                  GCN_VSRC(vval), GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
                    }
                    emit_v_mov_imm(c, vval, c->IcbData[k * 4u + comp]);
                    emit_vop3(c, VOP3_CNDMASK_B32, dst_v, GCN_VSRC(dst_v),
                              GCN_VSRC(vval), GCN_SRC_VCC_LO, 0u, 0u, 0u);
                }
            }
            break;
        }

        case SM4_RT_INDEXABLE_TEMP:
        {
            uint32_t xid = (op->Order >= 1u) ? op->Idx[0].Imm : 0u;
            const DXBC_INDEX *eidx = (op->Order >= 2u) ? &op->Idx[1] : NULL;
            if (xid >= c->IdxTempCount || !c->IdxTemps[xid].Declared)
            {
                emit_v_mov_imm(c, dst_v, 0u);
            }
            else
            {
                const IDX_TEMP_DECL *xt = &c->IdxTemps[xid];
                uint32_t c_idx = (comp < xt->Comps) ? comp : 0u;
                if (!eidx || !eidx->HasRel)
                {
                    uint32_t e = (eidx && eidx->Imm < xt->Count) ? eidx->Imm : 0u;
                    const uint32_t v = read_idx_temp_vgpr(c, xt, e, c_idx, dst_v);

                    if (v != dst_v)
                        emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(v));
                }
                else
                {
                    uint32_t vidx = c->ScratchAux[0];
                    uint32_t vk = c->ScratchAux[1];
                    resolve_rel_index_vgpr(c, eidx, vidx);
                    emit_idx_temp_select(c, xt, vidx, vk, c_idx, dst_v);
                }
            }
            break;
        }

        case SM5_RT_GS_INSTANCE_ID:
            if (c->Stage != PS4_GCN_STAGE_GS || !c->GsReadsInstanceId)
            {
                ctx_fail(c, "Undeclared GS instance ID input");
                return;
            }
            emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(GS_INSTANCE_ID_VGPR));
            break;

        case SM4_RT_PRIMID:
            if (c->Stage == PS4_GCN_STAGE_GS && c->GsReadsPrimitiveId)
            {
                emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(GS_PRIMITIVE_ID_VGPR));
                break;
            }
            if (c->Stage != PS4_GCN_STAGE_PS || !c->PsReadsPrimitiveId)
            {
                ctx_fail(c, "Undeclared primitive ID input");
                return;
            }
            emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(c->PsPrimitiveIdVgpr));
            break;

        case SM5_RT_COVERAGE:
            if (c->Stage != PS4_GCN_STAGE_PS)
            {
                ctx_fail(c, "vCoverage is a pixel shader input");
                return;
            }
            /* The current rasterizer is single-sampled. D3D11 zeroes all unused bits. */
            if (c->Options & PS4_GCN_COMPILE_PS_MSAA8)
                emit_vop2_imm(c, VOP2_AND_B32, dst_v, 255u, c->PsCoverageVgpr);
            else
                emit_vop2(c, VOP2_AND_B32, dst_v,
                          (c->Options & PS4_GCN_COMPILE_PS_MSAA4) ? GCN_SRC_ZERO + 15u : GCN_SRC_ONE_INT,
                          c->PsCoverageVgpr);
            break;

        case SM5_RT_THREAD_GROUP_ID:
            if (comp < 3u)
                emit_vop1(c, VOP1_MOV_B32, dst_v, SGPR_CS_TGID_X + comp);
            else
                emit_v_mov_imm(c, dst_v, 0u);
            break;

        case SM5_RT_THREAD_ID_IN_GROUP:
            if (comp < 3u)
                emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(comp));
            else
                emit_v_mov_imm(c, dst_v, 0u);
            break;

        case SM5_RT_THREAD_ID:
            if (comp < 3u)
            {
                /* DTid.c = TGID.c * ThreadGroupSize.c + GTid.c */
                emit_sop2(c, SOP2_MUL_I32, SGPR_SCRATCH0,
                          SGPR_CS_TGID_X + comp, SGPR_CS_TG_SIZE0 + comp);
                emit_vop2(c, VOP2_ADD_I32, dst_v, SGPR_SCRATCH0, comp);
            }
            else
            {
                emit_v_mov_imm(c, dst_v, 0u);
            }
            break;

        case SM5_RT_THREAD_ID_IN_GROUP_FLAT:
            emit_vop1(c, VOP1_MOV_B32, dst_v, GCN_VSRC(c->CsFlatIdVgpr));
            break;

        default:
            ctx_fail(c, "Unsupported source operand register type 0x%x", op->RegType);
            return;
    }

modifiers:
    /* Signed DXBC arithmetic negates in two's complement, not by flipping the float sign bit. */
    if (integer_negate && op->Neg && !op->Abs)
        emit_vop2(c, VOP2_SUB_I32, dst_v, GCN_SRC_ZERO, dst_v);
    else if (op->Abs || op->Neg)
        emit_apply_modifiers(c, dst_v, op->Abs, op->Neg);
}

static void
load_operand_ch(GCN_CTX *c, const DXBC_OPERAND *op, uint32_t ch, uint32_t dst_v)
{
    load_operand_ch_typed(c, op, ch, dst_v, 0);
}

static void
store_operand_ch(GCN_CTX *c, const DXBC_OPERAND *dst, uint32_t ch, uint32_t src_v, int sat)
{
    if (dst->RegType == SM4_RT_NULL)
        return;
    if (!(dst->WriteMask & (1u << ch)))
        return;

    if (sat)
        emit_sat_inplace(c, src_v);

    switch (dst->RegType)
    {
        case SM4_RT_TEMP:
        {
            uint32_t r = (dst->Order >= 1u) ? dst->Idx[0].Imm : 0u;
            if (r >= c->NumTemps)
            {
                ctx_fail(c, "Destination temp r%u out of range", r);
                return;
            }
            {
                const uint32_t v = temp_vgpr(c, r, ch);

                if (v & TEMP_IN_SCRATCH)
                    emit_scratch_access(c, MUBUF_STORE_DWORD, src_v, UINT32_MAX, v & ~TEMP_IN_SCRATCH);
                else
                    emit_vop1(c, VOP1_MOV_B32, v, GCN_VSRC(src_v));
            }
            break;
        }

        case SM4_RT_OUTPUT:
        {
            uint32_t r = (dst->Order >= 1u) ? dst->Idx[0].Imm : 0u;
            if (dst->Idx[0].HasRel)
                emit_relative_io_ch(c, dst, c->Outputs, ch, src_v, 1, NULL);
            else if (r < MAX_IO_REGS && c->Outputs[r].VgprBase >= 0)
            {
                emit_vop1(c, VOP1_MOV_B32, (uint32_t)c->Outputs[r].VgprBase + ch, GCN_VSRC(src_v));
            }
            else if (c->Stage == PS4_GCN_STAGE_HS)
                ctx_fail(c, "Hull shader output o%u is not declared", r);
            break;
        }

        case SM4_RT_DEPTHOUT:
        case SM5_RT_DEPTHOUT_GE:
        case SM5_RT_DEPTHOUT_LE:
            if (ch == 0u && !c->ForceEarlyDepthStencil)
                emit_vop1(c, VOP1_MOV_B32, c->DepthOutVgpr, GCN_VSRC(src_v));
            break;

        case SM4_RT_COVERAGEOUT:
            if (!c->UsesCoverageOut || dst->Order != 0u || ch != 0u)
            {
                ctx_fail(c, "Invalid destination operand for oMask");
                return;
            }
            emit_vop1(c, VOP1_MOV_B32, c->CoverageOutVgpr, GCN_VSRC(src_v));
            break;

        case SM4_RT_INDEXABLE_TEMP:
        {
            uint32_t xid = (dst->Order >= 1u) ? dst->Idx[0].Imm : 0u;
            const DXBC_INDEX *eidx = (dst->Order >= 2u) ? &dst->Idx[1] : NULL;
            if (xid >= c->IdxTempCount || !c->IdxTemps[xid].Declared)
                return;
            {
                const IDX_TEMP_DECL *xt = &c->IdxTemps[xid];
                if (ch >= xt->Comps)
                    return;
                if (!eidx || !eidx->HasRel)
                {
                    uint32_t e = (eidx && eidx->Imm < xt->Count) ? eidx->Imm : 0u;

                    if (xt->InScratch)
                        emit_scratch_access(c, MUBUF_STORE_DWORD, src_v, UINT32_MAX,
                                            xt->ScratchOffset + (e * xt->Comps + ch) * 4u);
                    else
                        emit_vop1(c, VOP1_MOV_B32, xt->VgprBase + e * xt->Comps + ch, GCN_VSRC(src_v));
                }
                else
                {
                    uint32_t vidx = c->ScratchAux[0];
                    uint32_t vk = c->ScratchAux[1];
                    uint32_t k;
                    resolve_rel_index_vgpr(c, eidx, vidx);
                    if (xt->InScratch)
                    {
                        emit_scratch_element(c, MUBUF_STORE_DWORD, xt, vidx, ch, src_v);
                        break;
                    }
                    for (k = 0u; k < xt->Count; ++k)
                    {
                        uint32_t target_v = xt->VgprBase + k * xt->Comps + ch;
                        if (k <= 64u)
                        {
                            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                                      0x80u + k, GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
                        }
                        else
                        {
                            emit_v_mov_imm(c, vk, k);
                            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                                      GCN_VSRC(vk), GCN_VSRC(vidx), 0u, 0u, 0u, 0u);
                        }
                        emit_vop3(c, VOP3_CNDMASK_B32, target_v, GCN_VSRC(target_v),
                                  GCN_VSRC(src_v), GCN_SRC_VCC_LO, 0u, 0u, 0u);
                    }
                }
            }
            break;
        }

        default:
            ctx_fail(c, "Unsupported destination register type 0x%x", dst->RegType);
            break;
    }
}

static void
commit_res(GCN_CTX *c, const DXBC_OPERAND *dst, int sat)
{
    uint32_t ch;
    if (dst->RegType == SM4_RT_NULL)
        return;
    for (ch = 0u; ch < 4u; ++ch)
    {
        if (dst->WriteMask & (1u << ch))
            store_operand_ch(c, dst, ch, c->ScratchRes[ch], sat);
    }
}

static void
emit_ps_scale_subpixel_offset(GCN_CTX *c, uint32_t dst, uint32_t packed, uint32_t shift)
{
    emit_vop3(c, VOP3_BFE_I32, dst, packed, shift, GCN_SRC_ZERO + 4u, 0u, 0u, 0u);
    emit_vop1(c, VOP1_CVT_F32_I32, dst, GCN_VSRC(dst));
    emit_vop2_imm(c, VOP2_MUL_F32, dst, 0x3d800000u, dst); /* signed 4-bit value / 16 */
}

static void
emit_ps_raster_sample_pattern(GCN_CTX *c, uint32_t samples, uint32_t x, uint32_t y)
{
    emit_sop1_lit(c, SOP1_MOV_B32, x, samples == 4u ? PS4_GFX7_SAMPLES_4_X : PS4_GFX7_SAMPLES_8_X);
    emit_sop1_lit(c, SOP1_MOV_B32, y, samples == 4u ? PS4_GFX7_SAMPLES_4_Y : PS4_GFX7_SAMPLES_8_Y);
}

static void
emit_ps_eval_sample_offset(GCN_CTX *c, const DXBC_OPERAND *arg, uint32_t dx, uint32_t dy)
{
    const uint32_t index = c->ScratchSrc[0], shift = c->ScratchSrc[1];
    const uint32_t x = SGPR_SCRATCH0, y = SGPR_SCRATCH0 + 1u;
    const uint32_t samples = ps_msaa_samples(c->Options);

    load_operand_ch(c, arg, 0u, index);
    emit_ps_raster_sample_pattern(c, samples, x, y);
    emit_vop2(c, VOP2_LSHLREV_B32, shift, GCN_SRC_ZERO + 2u, index);
    emit_ps_scale_subpixel_offset(c, dx, x, GCN_VSRC(shift));
    emit_ps_scale_subpixel_offset(c, dy, y, GCN_VSRC(shift));
    /* Use center for an out-of-range index, as for the zero sample_pos offset. */
    emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(index), GCN_SRC_ZERO + samples, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, dx, GCN_SRC_ZERO, GCN_VSRC(dx), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, dy, GCN_SRC_ZERO, GCN_VSRC(dy), GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

static void
emit_ps_plane_at_offset(GCN_CTX *c, uint32_t dst, uint32_t base, uint32_t dx, uint32_t dy)
{
    emit_vop3(c, VOP3_MAD_F32, dst, GCN_VSRC(base + 1u), GCN_VSRC(dx), GCN_VSRC(base), 0u, 0u, 0u);
    emit_vop3(c, VOP3_MAD_F32, dst, GCN_VSRC(base + 2u), GCN_VSRC(dy), GCN_VSRC(dst), 0u, 0u, 0u);
}

static void
emit_ps_eval(GCN_CTX *c, uint32_t opcode, const DXBC_OPERAND *ops, uint32_t num_ops, int sat)
{
    const DXBC_OPERAND *src = &ops[1];
    const IO_DECL *io;
    const uint32_t ij[] = {c->ScratchAddr[2], c->ScratchAddr[3]};
    uint32_t base, ch, vi = ij[0], vj = ij[1];
    int offset, centroid, sample_offset = ps_eval_uses_sample_offset(c, opcode);

    if (c->Stage != PS4_GCN_STAGE_PS ||
        num_ops != (opcode == SM5_OP_EVAL_CENTROID ? 2u : 3u) ||
        src->RegType != SM4_RT_INPUT || src->Order != 1u || src->Abs || src->Neg)
    {
        ctx_fail(c, "Malformed pixel shader attribute evaluation");
        return;
    }

    base = src->Idx[0].Imm;
    if (base >= MAX_IO_REGS || !c->Inputs[base].Declared || c->Inputs[base].SysVal == PS4_SV_POSITION)
    {
        ctx_fail(c, "Pixel shader attribute evaluation cannot use input v%u", base);
        return;
    }
    io = &c->Inputs[base];
    offset = (opcode == SM5_OP_EVAL_SNAPPED || sample_offset) && io->InterpMode != 1u;
    centroid = opcode == SM5_OP_EVAL_CENTROID && ps_has_distinct_sample_positions(c) &&
               io->InterpMode != 1u;
    if ((offset || centroid) && io->AttrIdx < 0)
    {
        ctx_fail(c, "Attribute evaluation requires an interpolated input or a flat attribute");
        return;
    }
    if (centroid)
    {
        vi = ps_interp_noperspective(io) ? c->PsLinCentroidVgpr : c->PsPerspCentroidVgpr;
        vj = vi + 1u;
    }
    if (offset)
    {
        uint32_t dx = c->ScratchAddr[0], dy = c->ScratchAddr[1];
        uint32_t plane = c->PsSnapLinearBase;
        int linear = ps_interp_noperspective(io);

        if (sample_offset)
            emit_ps_eval_sample_offset(c, &ops[2], dx, dy);
        else
        {
            for (ch = 0u; ch < 2u; ++ch)
            {
                uint32_t v = c->ScratchAddr[ch];
                load_operand_ch(c, &ops[2], ch, v);
                emit_ps_scale_subpixel_offset(c, v, GCN_VSRC(v), GCN_SRC_ZERO);
            }
        }
        if (!linear)
            plane = c->PsSnapPerspBase + 3u;
        emit_ps_plane_at_offset(c, ij[0], plane, dx, dy);
        emit_ps_plane_at_offset(c, ij[1], plane + 3u, dx, dy);
        if (!linear)
        {
            uint32_t w = c->ScratchAddr[4];
            emit_ps_plane_at_offset(c, w, c->PsSnapPerspBase, dx, dy);
            emit_vop1(c, VOP1_RCP_F32, w, GCN_VSRC(w));
            emit_vop2(c, VOP2_MUL_F32, ij[0], GCN_VSRC(w), ij[0]);
            emit_vop2(c, VOP2_MUL_F32, ij[1], GCN_VSRC(w), ij[1]);
        }
    }

    for (ch = 0u; ch < 4u; ++ch)
    {
        uint32_t comp = src->Swizzle[ch];
        if (!(ops[0].WriteMask & (1u << ch)))
            continue;
        if (!offset && !centroid)
        {
            /* For 1x, the centroid and the only valid sample are at the pixel center. */
            load_operand_ch(c, src, ch, c->ScratchRes[ch]);
        }
        else if (src->Idx[0].HasRel)
        {
            const uint32_t barycentric[] = {vi, vj};
            emit_relative_io_ch(c, src, c->Inputs, comp, c->ScratchRes[ch], 0, barycentric);
        }
        else
            emit_ps_interp_ch(c, c->ScratchRes[ch], vi, vj, (uint32_t)io->AttrIdx, comp);
    }
    commit_res(c, &ops[0], sat);
}

/* ============================================================================
 * Control-Flow Helpers (Exact GCN SGPR EXEC Mask Stack)
 * ============================================================================ */

/* One VGPR behind all others, for a switch selector or for masks. */
static uint32_t
alloc_flow_vgpr(GCN_CTX *c)
{
    if (c->FlowVgprCursor >= c->FlowVgprEnd)
    {
        if (!c->Failed)
        {
            c->OverBudget = c->Layout == GCN_LAYOUT_FIXED;
            c->OverFlowBudget = 1;
        }
        ctx_fail(c, "VGPR budget exceeded by nested control flow");
        return 0u;
    }
    return c->FlowVgprCursor++;
}

static uint32_t
alloc_cf_mask(GCN_CTX *c)
{
    const uint32_t end = c->PersistentCb4Sgpr ? SGPR_PERSISTENT_CB4 :
                         c->ScratchDwords ? SGPR_SCRATCH_DESC : SGPR_MAX_USER;
    uint32_t s = c->SgprCfCursor;

    if (s + 2u > end)
    {
        const uint32_t mask = c->LaneMaskCursor;

        if (c->Layout == GCN_LAYOUT_FIXED || mask >= CF_LANE_VGPRS * CF_LANE_MASKS_PER_VGPR)
        {
            note_over_budget(c);
            ctx_fail(c, "Control-flow SGPR stack overflow (exceeded s%u)", end);
            return SGPR_CF_BASE;
        }
        if (mask % CF_LANE_MASKS_PER_VGPR == 0u)
            c->LaneVgprs[mask / CF_LANE_MASKS_PER_VGPR] = alloc_flow_vgpr(c);
        c->LaneMaskCursor++;
        return CF_LANE_MASK + mask;
    }
    c->SgprCfCursor += 2u;
    touch_sgpr_range(c, s, 2u);
    return s;
}

/* An SGPR pair with the value of a mask: tmp for a mask in VGPR lanes. */
static uint32_t
load_cf_mask(GCN_CTX *c, uint32_t mask, uint32_t tmp)
{
    if (mask >= CF_LANE_MASK)
    {
        const uint32_t vgpr = c->LaneVgprs[(mask - CF_LANE_MASK) / CF_LANE_MASKS_PER_VGPR];
        const uint32_t lane = (mask - CF_LANE_MASK) % CF_LANE_MASKS_PER_VGPR * 2u;

        emit_readlane(c, tmp, vgpr, lane);
        emit_readlane(c, tmp + 1u, vgpr, lane + 1u);
        return tmp;
    }
    return mask;
}

static void
store_cf_mask(GCN_CTX *c, uint32_t mask, uint32_t tmp)
{
    if (mask >= CF_LANE_MASK)
    {
        const uint32_t vgpr = c->LaneVgprs[(mask - CF_LANE_MASK) / CF_LANE_MASKS_PER_VGPR];
        const uint32_t lane = (mask - CF_LANE_MASK) % CF_LANE_MASKS_PER_VGPR * 2u;

        emit_writelane(c, vgpr, tmp, lane);
        emit_writelane(c, vgpr, tmp + 1u, lane + 1u);
    }
}

/* Scalar 64-bit operations whose operands may be control-flow masks. They use
 * the scalar scratch registers for masks in VGPR lanes. */
static void
emit_cf_sop1(GCN_CTX *c, uint32_t op, uint32_t dst, uint32_t src)
{
    const uint32_t ssrc = load_cf_mask(c, src, SGPR_SCRATCH0 + 2u);

    emit_sop1(c, op, dst >= CF_LANE_MASK ? SGPR_SCRATCH0 : dst, ssrc);
    store_cf_mask(c, dst, SGPR_SCRATCH0);
}

static void
emit_cf_sop2(GCN_CTX *c, uint32_t op, uint32_t dst, uint32_t src0, uint32_t src1)
{
    const uint32_t ssrc0 = load_cf_mask(c, src0, SGPR_SCRATCH0);
    const uint32_t ssrc1 = load_cf_mask(c, src1, SGPR_SCRATCH0 + 2u);

    emit_sop2(c, op, dst >= CF_LANE_MASK ? SGPR_SCRATCH0 : dst, ssrc0, ssrc1);
    store_cf_mask(c, dst, SGPR_SCRATCH0);
}

static CF_FRAME *
push_cf_frame(GCN_CTX *c, CF_KIND kind)
{
    CF_FRAME *f;

    if (c->CfDepth >= MAX_CF_DEPTH)
    {
        ctx_fail(c, "Control flow nesting exceeded max depth %u", MAX_CF_DEPTH);
        return NULL;
    }
    f = &c->CfStack[c->CfDepth++];
    memset(f, 0, sizeof(*f));
    f->Kind = kind;
    f->SgprAllocEnd = c->SgprCfCursor;
    f->LaneAllocEnd = c->LaneMaskCursor;
    f->VgprAllocEnd = c->FlowVgprCursor;
    return f;
}

/* The frame is already off the stack; its masks are no longer needed. */
static void
release_cf_frame(GCN_CTX *c, const CF_FRAME *f)
{
    c->SgprCfCursor = f->SgprAllocEnd;
    c->LaneMaskCursor = f->LaneAllocEnd;
    c->FlowVgprCursor = f->VgprAllocEnd;
}

static void
emit_mask_live_and_loops(GCN_CTX *c)
{
    uint32_t k;
    if (c->UsesKill && !c->NeedsWqm)
        emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->SgprLiveMask);
    if (c->UsesEarlyRet)
        emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->SgprNotRetMask);
    for (k = 0u; k < c->CfDepth; ++k)
    {
        const CF_FRAME *f = &c->CfStack[k];
        if (f->Kind == CF_LOOP)
        {
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, f->SgprAux1);
            if (f->HasContMask)
                emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, f->SgprAux2);
        }
        else if (f->Kind == CF_SWITCH)
        {
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, f->SgprAux1);
        }
        else if (f->Kind == CF_CALL)
            emit_cf_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, f->SgprAux1);
    }
}

static CF_FRAME *
find_innermost_breakable(GCN_CTX *c)
{
    int i;
    for (i = (int)c->CfDepth - 1; i >= 0; --i)
    {
        if (c->CfStack[i].Kind == CF_CALL)
            break;
        if (c->CfStack[i].Kind == CF_LOOP || c->CfStack[i].Kind == CF_SWITCH)
            return &c->CfStack[i];
    }
    return NULL;
}

static CF_FRAME *
find_innermost_loop(GCN_CTX *c)
{
    int i;
    for (i = (int)c->CfDepth - 1; i >= 0; --i)
    {
        if (c->CfStack[i].Kind == CF_CALL)
            break;
        if (c->CfStack[i].Kind == CF_LOOP)
            return &c->CfStack[i];
    }
    return NULL;
}

static CF_FRAME *
find_innermost_call(GCN_CTX *c)
{
    uint32_t i;
    for (i = c->CfDepth; i > 0u; --i)
        if (c->CfStack[i - 1u].Kind == CF_CALL)
            return &c->CfStack[i - 1u];
    return NULL;
}

/* ============================================================================
 * Texture Sampling / Load / Resinfo Emitters
 * ============================================================================ */

/* The mip descriptors of the volumes in slots 0..7, from the table pointer of the stage. */
static uint32_t
volume_table_offset(const GCN_CTX *c)
{
    if (c->VsSrvTableOffset)
        return c->VsSrvTableOffset + PS4_VS_SRV_VOLUME_OFFSET;
    if (c->Stage == PS4_GCN_STAGE_CS)
        return PS4_CS_TBL_VOLUME_BYTES;
    if (c->Stage == PS4_GCN_STAGE_HS)
        return PS4_3D_HS_TBL_VOLUMES;
    if (is_domain_shader(c))
        return PS4_3D_DS_TBL_VOLUMES;
    return srv_table_bias(c) + PS4_PS_TBL_VOLUME_BYTES;
}

static void
emit_volume_mip_load(GCN_CTX *c, uint32_t slot, uint32_t vaddr, uint32_t vdata)
{
    const uint32_t vmip = vaddr + 3u;
    const uint32_t soff = SGPR_TMP_SAMP4;
    const uint32_t sbase = SGPR_TMP_SAMP4 + 1u;
    const uint32_t remaining = SGPR_SCRATCH0;
    const uint32_t saved = SGPR_SCRATCH0 + 2u;
    uint32_t skip, loop, i;

    if (slot >= 8u)
    {
        ctx_fail(c, "Texture3D mip load exceeds reserved volume SRV table");
        return;
    }
    c->UsesVolumeMipLoads = 1u;
    for (i = 0u; i < 4u; ++i)
        emit_v_mov_imm(c, vdata + i, 0u);

    load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_SAMP4, srv_dim_offset(c, slot));
    emit_sop2(c, SOP2_MIN_U32, SGPR_TMP_SAMP4 + 3u, SGPR_TMP_SAMP4 + 3u,
              GCN_SRC_ZERO + PS4_VOLUME_MAX_MIPS);
    emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(vmip), SGPR_TMP_SAMP4 + 3u, 0u, 0u, 0u, 0u);
    emit_sop1(c, SOP1_AND_SAVEEXEC_B64, saved, GCN_SRC_VCC_LO);
    skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
    emit_sop1_lit(c, SOP1_MOV_B32, sbase, volume_table_offset(c) + slot * PS4_VOLUME_SRV_BYTES);

    /* A wave's image descriptor is scalar; load separately for each active mip. */
    loop = c->CodeLen;
    emit_sop1(c, SOP1_MOV_B64, remaining, GCN_SRC_EXEC_LO);
    touch_sgpr_range(c, soff, 1u);
    touch_vgpr_range(c, vmip, 1u);
    emit_dw(c, 0x7E000000u | (soff << 17) | (VOP1_READFIRSTLANE_B32 << 9) | GCN_VSRC(vmip));
    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, soff, GCN_VSRC(vmip), 0u, 0u, 0u, 0u);
    emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
    emit_sop2(c, SOP2_LSHL_B32, soff, soff, GCN_SRC_ZERO + 5u);
    emit_sop2(c, SOP2_ADD_U32, soff, soff, sbase);
    emit_smrd(c, SMRD_LOAD_DWORDX8, SGPR_TMP_DESC8, table_ptr_sgpr(c), 0u, soff);
    emit_waitcnt(c, WAITCNT_LGKM0);
    emit_mimg(c, MIMG_LOAD, vdata, vaddr, SGPR_TMP_DESC8, 0u, 0xFu, 1u, 0u, 4u, 3u);
    emit_waitcnt(c, WAITCNT_VM0);
    emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, remaining, GCN_SRC_EXEC_LO);
    patch_branch(c, emit_sopp(c, SOPP_CBRANCH_EXECNZ, 0), loop);

    patch_branch(c, skip, c->CodeLen);
    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, saved);
}

static void
emit_zero_footprint_lod(GCN_CTX *c, uint32_t out, uint32_t coords, uint32_t coord_count,
                        uint32_t ssamp, uint32_t last_level)
{
    uint32_t any = c->ScratchSrc[0], delta = c->ScratchSrc[1];
    uint32_t clamped = c->ScratchSrc[2], neg_inf = c->ScratchSrc[3];
    uint32_t i;

    /* Liverpool reports an unclamped LOD of 0 for a zero footprint. Detect
     * it from the coordinate derivatives, not from the ambiguous result. */
    emit_v_mov_imm(c, any, 0u);
    for (i = 0u; i < coord_count; ++i)
    {
        emit_quad_derivative(c, delta, coords + i, 1, 0);
        emit_vop2(c, VOP2_OR_B32, any, GCN_VSRC(delta), any);
        emit_quad_derivative(c, delta, coords + i, 0, 0);
        emit_vop2(c, VOP2_OR_B32, any, GCN_VSRC(delta), any);
    }
    emit_vop2_imm(c, VOP2_AND_B32, any, 0x7FFFFFFFu, any);

    /* With log2(0) = -inf, the clamped value is the sampler minimum,
     * limited to the view. CIK stores MIN_LOD as unsigned 4.8 fixed point. */
    emit_vop3(c, VOP3_BFE_U32, clamped, ssamp + 1u, GCN_SRC_ZERO,
              GCN_SRC_ZERO + CIK_SAMP_MIN_LOD_BITS, 0u, 0u, 0u);
    emit_vop1(c, VOP1_CVT_F32_U32, clamped, GCN_VSRC(clamped));
    emit_vop2_imm(c, VOP2_MUL_F32, clamped, 0x3B800000u, clamped); /* 1/256 */
    emit_vop1(c, VOP1_CVT_F32_U32, delta, last_level);
    emit_vop2(c, VOP2_MIN_F32, clamped, GCN_VSRC(delta), clamped);
    emit_v_mov_imm(c, neg_inf, 0xFF800000u);
    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_VSRC(any), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, out, GCN_VSRC(out), GCN_VSRC(clamped), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, out + 1u, GCN_VSRC(out + 1u), GCN_VSRC(neg_inf), GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

static void
emit_sampler_resource_min_lod(GCN_CTX *c, uint32_t srsrc, uint32_t ssamp)
{
    const uint32_t dst = SGPR_TMP_SAMP4;
    const uint32_t resource = SGPR_SCRATCH0;
    const uint32_t min_lod = SGPR_SCRATCH0 + 1u;
    const uint32_t max_lod = SGPR_SCRATCH0 + 2u;
    uint32_t skip;

    if (ssamp != dst)
    {
        emit_sop1(c, SOP1_MOV_B64, dst, ssamp);
        emit_sop1(c, SOP1_MOV_B64, dst + 2u, ssamp + 2u);
    }
    emit_sop2(c, SOP2_AND_B32, resource, srsrc + 7u, GCN_SRC_LITERAL);
    emit_dw(c, CIK_SAMP_LOD_MASK);
    skip = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);

    /* max(clamp(LOD, Min, Max), ResourceMin) raises both sampler limits. */
    emit_sop2(c, SOP2_AND_B32, min_lod, dst + 1u, GCN_SRC_LITERAL);
    emit_dw(c, CIK_SAMP_LOD_MASK);
    emit_sop2(c, SOP2_LSHR_B32, max_lod, dst + 1u, GCN_SRC_ZERO + CIK_SAMP_MAX_LOD_SHIFT);
    emit_sop2(c, SOP2_AND_B32, max_lod, max_lod, GCN_SRC_LITERAL);
    emit_dw(c, CIK_SAMP_LOD_MASK);
    emit_sop2(c, SOP2_MAX_U32, min_lod, min_lod, resource);
    emit_sop2(c, SOP2_MAX_U32, max_lod, max_lod, resource);
    emit_sop2(c, SOP2_LSHL_B32, max_lod, max_lod, GCN_SRC_ZERO + CIK_SAMP_MAX_LOD_SHIFT);
    emit_sop2(c, SOP2_AND_B32, dst + 1u, dst + 1u, GCN_SRC_LITERAL);
    emit_dw(c, ~(CIK_SAMP_LOD_MASK | (CIK_SAMP_LOD_MASK << CIK_SAMP_MAX_LOD_SHIFT)));
    emit_sop2(c, SOP2_OR_B32, dst + 1u, dst + 1u, min_lod);
    emit_sop2(c, SOP2_OR_B32, dst + 1u, dst + 1u, max_lod);
    patch_branch(c, skip, c->CodeLen);
}

static void
emit_resource_lod_result(GCN_CTX *c, uint32_t vdata, uint32_t srsrc)
{
    const uint32_t metadata = srsrc + 7u;
    const uint32_t vmin = c->ScratchSrc[0];
    uint32_t skip, nonempty, done;

    emit_sop2(c, SOP2_OR_B32, SGPR_SCRATCH0, metadata, GCN_SRC_ZERO);
    skip = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);
    emit_sop2(c, SOP2_AND_B32, SGPR_SCRATCH0, metadata, GCN_SRC_LITERAL);
    emit_dw(c, PS4_IMG_MINLOD_EMPTY);
    nonempty = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);
    emit_v_mov_imm(c, vdata, 0u);
    done = emit_sopp(c, SOPP_BRANCH, 0);
    patch_branch(c, nonempty, c->CodeLen);
    emit_vop1(c, VOP1_CVT_F32_U32, vmin, metadata);
    emit_vop2_imm(c, VOP2_MUL_F32, vmin, 0x3B800000u, vmin); /* 1/256 */
    emit_vop2(c, VOP2_MAX_F32, vdata, GCN_VSRC(vmin), vdata);
    patch_branch(c, skip, c->CodeLen);
    patch_branch(c, done, c->CodeLen);
}

static void
emit_image_min_lod_oob(GCN_CTX *c, uint32_t vdata, uint32_t srsrc, uint32_t alpha_mask)
{
    const uint32_t alpha = SGPR_SCRATCH0;
    const uint32_t selector = SGPR_SCRATCH0 + 1u;
    uint32_t ch;

    if (alpha_mask)
    {
        emit_sop2(c, SOP2_LSHR_B32, alpha, srsrc + 1u, GCN_SRC_ZERO + CIK_IMG_NUM_FORMAT_SHIFT);
        emit_sop2(c, SOP2_AND_B32, alpha, alpha, GCN_SRC_ZERO + CIK_IMG_NUM_FORMAT_INT_MASK);
        emit_sop2(c, SOP2_XOR_B32, alpha, alpha, GCN_SRC_ZERO + CIK_IMG_NUM_FORMAT_UINT);
        emit_sop2(c, SOP2_CSELECT_B32, alpha, GCN_SRC_ONE_F32, GCN_SRC_ONE_INT);
        emit_sop2(c, SOP2_LSHR_B32, selector, srsrc + 3u, GCN_SRC_ZERO + CIK_IMG_DST_SEL_W_SHIFT);
        emit_sop2(c, SOP2_AND_B32, selector, selector, GCN_SRC_ZERO + 7u);
        emit_sop2(c, SOP2_XOR_B32, selector, selector, GCN_SRC_ZERO + CIK_IMG_DST_SEL_ONE);
        emit_sop2(c, SOP2_CSELECT_B32, alpha, GCN_SRC_ZERO, alpha);
    }
    for (ch = 0u; ch < 4u; ++ch)
    {
        if (alpha_mask & (1u << ch))
            emit_vop1(c, VOP1_MOV_B32, vdata + ch, alpha);
        else
            emit_v_mov_imm(c, vdata + ch, 0u);
    }
}

static void
emit_min_lod_cmp_oob(GCN_CTX *c, uint32_t vdata, uint32_t ssamp, uint32_t ref, uint32_t count)
{
    /* GFX7 compare modes: NEVER, LESS, EQUAL, LEQUAL, GREATER, NOTEQUAL, GEQUAL, ALWAYS. */
    static const uint32_t cmp_ops[] = {
        VOP3_CMP_LT_F32, VOP3_CMP_EQ_F32, VOP3_CMP_LE_F32,
        VOP3_CMP_GT_F32, VOP3_CMP_NEQ_F32, VOP3_CMP_GE_F32,
    };
    const uint32_t mode = SGPR_SCRATCH0 + 1u;
    const uint32_t diff = SGPR_SCRATCH0;
    uint32_t done[sizeof(cmp_ops) / sizeof(cmp_ops[0])], i;

    emit_sop2(c, SOP2_LSHR_B32, mode, ssamp, GCN_SRC_ZERO + CIK_SAMP_DEPTH_COMPARE_SHIFT);
    emit_sop2(c, SOP2_AND_B32, mode, mode, GCN_SRC_ZERO + 7u);
    for (i = 0u; i < sizeof(cmp_ops) / sizeof(cmp_ops[0]); ++i)
    {
        uint32_t next;
        emit_sop2(c, SOP2_XOR_B32, diff, mode, GCN_SRC_ZERO + i + 1u);
        next = emit_sopp(c, SOPP_CBRANCH_SCC1, 0);
        emit_vop3(c, cmp_ops[i], GCN_SRC_VCC_LO, GCN_VSRC(ref), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
        done[i] = emit_sopp(c, SOPP_BRANCH, 0);
        patch_branch(c, next, c->CodeLen);
    }
    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, mode, GCN_SRC_ZERO + 7u, 0u, 0u, 0u, 0u);
    for (i = 0u; i < sizeof(done) / sizeof(done[0]); ++i)
        patch_branch(c, done[i], c->CodeLen);
    for (i = 0u; i < count; ++i)
        emit_vop3(c, VOP3_CNDMASK_B32, vdata + i,
                  GCN_SRC_ZERO, GCN_SRC_ONE_F32, GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

static void
emit_image_min_lod(GCN_CTX *c, uint32_t opcode, uint32_t mimg_op,
                   uint32_t vmip, uint32_t vdata, uint32_t srsrc,
                   uint32_t ssamp, uint32_t alpha_mask, int gather,
                   uint32_t cmp_count, uint32_t cmp_ref)
{
    const uint32_t floor = SGPR_SCRATCH0;
    const uint32_t saved = SGPR_SCRATCH0 + 2u;
    uint32_t mip, passthrough;

    emit_sop1(c, SOP1_MOV_B64, saved, GCN_SRC_EXEC_LO);
    emit_sop2(c, SOP2_LSHR_B32, floor, srsrc + 7u, GCN_SRC_ZERO + PS4_IMG_MINLOD_FRACTION_BITS);
    passthrough = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);
    if (cmp_count)
        emit_min_lod_cmp_oob(c, vdata, ssamp, cmp_ref, cmp_count);
    else
        emit_image_min_lod_oob(c, vdata, srsrc, alpha_mask);
    emit_sop2(c, SOP2_LSHR_B32, floor, srsrc + 7u, GCN_SRC_ZERO + PS4_IMG_MINLOD_FRACTION_BITS);

    /* The empty marker has floor 16, above every possible mip. */
    mip = GCN_SRC_ZERO + PS4_IMG_MINLOD_MAX_VALID_MIP;
    if (opcode == SM4_OP_LD && mimg_op == MIMG_LOAD_MIP)
    {
        emit_vop2(c, VOP2_MIN_U32, c->ScratchSrc[0], mip, vmip);
        mip = GCN_VSRC(c->ScratchSrc[0]);
    }
    else if (opcode == SM4_OP_LD || gather)
    {
        mip = GCN_SRC_ZERO;
    }
    emit_vop3(c, VOP3_CMP_GE_U32, GCN_SRC_VCC_LO, mip, floor, 0u, 0u, 0u, 0u);
    emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
    patch_branch(c, passthrough, c->CodeLen);
}

static uint32_t
emit_msaa_descriptor_samples(GCN_CTX *c, uint32_t word3, uint32_t count)
{
    uint32_t invalid;

    /* TYPE rejects the null descriptor; LAST_LEVEL encodes log2(samples). */
    emit_sop2(c, SOP2_LSHR_B32, count, word3, GCN_SRC_ZERO + 28u);
    emit_sop2(c, SOP2_XOR_B32, count, count, GCN_SRC_ZERO + 14u);
    invalid = emit_sopp(c, SOPP_CBRANCH_SCC1, 0);
    emit_sop2(c, SOP2_LSHR_B32, count, word3, GCN_SRC_ZERO + 16u);
    emit_sop2(c, SOP2_AND_B32, count, count, GCN_SRC_ZERO + 15u);
    emit_sop2(c, SOP2_LSHL_B32, count, GCN_SRC_ONE_INT, count);
    return invalid;
}

static void
emit_msaa_descriptor_bound(GCN_CTX *c, uint32_t dst, uint32_t word, uint32_t shift, uint32_t width)
{
    emit_sop2(c, SOP2_BFE_U32, dst, word, GCN_SRC_LITERAL);
    emit_dw(c, (width << 16) | shift);
}

static void
emit_msaa_mask_coordinate(GCN_CTX *c, uint32_t coord, uint32_t max)
{
    emit_vop3(c, VOP3_CMP_LE_U32, GCN_SRC_VCC_LO, GCN_VSRC(coord), max, 0u, 0u, 0u, 0u);
    emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
}

static void
emit_msaa_slice_load(GCN_CTX *c, uint32_t srsrc, uint32_t vaddr, uint32_t vdata)
{
    const uint32_t slice = vaddr + 3u;
    const uint32_t selected = SGPR_TMP_SAMP4, raw = selected + 1u, stride = selected + 2u;
    const uint32_t remaining = SGPR_SCRATCH0;
    const uint32_t page_to_desc = PS4_GFX7_MSAA_SLICE_PAGE_SHIFT - 8u;
    const uint32_t align = PS4_GFX7_MSAA_BASE_ALIGN >> 8u;
    uint32_t loop, i;

    if (srsrc != SGPR_TMP_DESC8)
        for (i = 0u; i < 8u; i += 2u)
            emit_sop1(c, SOP1_MOV_B64, SGPR_TMP_DESC8 + i, srsrc + i);
    emit_msaa_descriptor_bound(c, stride, srsrc + 7u, PS4_GFX7_MSAA_SLICE_STRIDE_SHIFT,
                               PS4_GFX7_MSAA_SLICE_STRIDE_BITS);
    emit_sop2(c, SOP2_LSHL_B32, stride, stride, GCN_SRC_ZERO + page_to_desc);
    emit_sop2(c, SOP2_LSHR_B32, raw, srsrc + 7u, GCN_SRC_ZERO + PS4_GFX7_MSAA_SLICE_PAD_SHIFT);
    emit_sop2(c, SOP2_LSHL_B32, raw, raw, GCN_SRC_ZERO + page_to_desc);
    emit_sop2(c, SOP2_SUB_U32, raw, srsrc, raw);

    /* Each lane group uses its own independently aligned, ordinary 2DMS image. */
    loop = c->CodeLen;
    emit_sop1(c, SOP1_MOV_B64, remaining, GCN_SRC_EXEC_LO);
    touch_sgpr_range(c, selected, 1u);
    touch_vgpr_range(c, slice, 1u);
    emit_dw(c, 0x7E000000u | (selected << 17) | (VOP1_READFIRSTLANE_B32 << 9) | GCN_VSRC(slice));
    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, selected, GCN_VSRC(slice), 0u, 0u, 0u, 0u);
    emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
    emit_sop2(c, SOP2_MUL_I32, selected, selected, stride);
    emit_sop2(c, SOP2_ADD_U32, selected, selected, raw);
    emit_sop2(c, SOP2_ADD_U32, selected, selected, GCN_SRC_LITERAL);
    emit_dw(c, align - 1u);
    emit_sop2(c, SOP2_AND_B32, SGPR_TMP_DESC8, selected, GCN_SRC_LITERAL);
    emit_dw(c, ~(align - 1u));
    emit_mimg(c, MIMG_LOAD, vdata, vaddr, SGPR_TMP_DESC8, 0u, 0xFu, 1u, 0u, 4u, 3u);
    emit_waitcnt(c, WAITCNT_VM0);
    emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, remaining, GCN_SRC_EXEC_LO);
    patch_branch(c, emit_sopp(c, SOPP_CBRANCH_EXECNZ, 0), loop);
}

static void
emit_texture_op(GCN_CTX *c, uint32_t opcode, const DXBC_OPERAND *ops, uint32_t num_ops,
                int has_aoff, int8_t off_u, int8_t off_v, int8_t off_w, int sat)
{
    const DXBC_OPERAND *dst = &ops[0];
    const DXBC_OPERAND *addr = &ops[1];
    const DXBC_OPERAND *res = NULL;
    const DXBC_OPERAND *samp = NULL;
    int gather_offset = opcode == SM5_OP_GATHER4_PO || opcode == SM5_OP_GATHER4_PO_C;
    int gather_cmp = opcode == SM5_OP_GATHER4_C || opcode == SM5_OP_GATHER4_PO_C;
    int is_gather = opcode == SM4_OP_GATHER4 || gather_offset || gather_cmp;
    int is_lod = opcode == SM4_OP_LOD;
    uint32_t srv_slot, samp_slot = 0u, dim, srsrc, ssamp = 0u;
    uint32_t mimg_op = MIMG_SAMPLE;
    uint32_t da = 0u, unrm = 0u, dmask = 0xFu, vdata_cnt = 4u;
    uint32_t vaddr_base = c->ScratchAddr[0];
    uint32_t vdata_base = c->ScratchRes[0];
    uint32_t naddr = 0u, cmp_ref = 0u, ch;
    int is_cmp = 0, clamp;

    if (opcode == SM4_OP_LD || opcode == SM4_OP_LD_MS)
    {
        if (num_ops < (opcode == SM4_OP_LD_MS ? 4u : 3u)) { ctx_fail(c, "ld missing operands"); return; }
        res = &ops[2];
    }
    else
    {
        uint32_t res_index = gather_offset ? 3u : 2u;
        if (num_ops < res_index + 2u + (uint32_t)gather_cmp)
        {
            ctx_fail(c, "Texture opcode 0x%x missing operands", opcode);
            return;
        }
        res = &ops[res_index];
        samp = &ops[res_index + 1u];
        samp_slot = (samp->Order >= 1u) ? samp->Idx[0].Imm : 0u;
    }

    srv_slot = (res->Order >= 1u) ? res->Idx[0].Imm : 0u;
    dim = (srv_slot < MAX_SRVS) ? c->ResDim[srv_slot] : SM4_RES_DIM_TEXTURE2D;
    if (is_lod)
    {
        if (num_ops != 4u || res->RegType != SM4_RT_RESOURCE || res->Order != 1u ||
            res->Idx[0].HasRel || srv_slot >= MAX_SRVS ||
            samp->RegType != SM4_RT_SAMPLER || samp->Order != 1u ||
            samp->Idx[0].HasRel || samp_slot >= MAX_SAMPLERS || has_aoff ||
            dim == 0u || dim == SM4_RES_DIM_BUFFER ||
            dim == SM4_RES_DIM_TEXTURE2DMS || dim == SM4_RES_DIM_TEXTURE2DMSARRAY)
        {
            ctx_fail(c, "Unsupported texture or sampler operand for lod");
            return;
        }
    }
    if (dim == 0u)
        dim = SM4_RES_DIM_TEXTURE2D;
    if ((opcode == SM4_OP_LD_MS) != (dim == SM4_RES_DIM_TEXTURE2DMS || dim == SM4_RES_DIM_TEXTURE2DMSARRAY))
    {
        ctx_fail(c, "Only ld_ms can fetch from a multisample texture");
        return;
    }
    clamp = (c->Options & PS4_GCN_COMPILE_RESOURCE_MINLOD) &&
            (dim == SM4_RES_DIM_TEXTURE1D || dim == SM4_RES_DIM_TEXTURE2D ||
             dim == SM4_RES_DIM_TEXTURE1DARRAY || dim == SM4_RES_DIM_TEXTURE2DARRAY ||
             dim == SM4_RES_DIM_TEXTURECUBE || dim == SM4_RES_DIM_TEXTURECUBEARRAY ||
             dim == SM4_RES_DIM_TEXTURE3D);

    /* Buffer<T>.Load (1D typed buffer): hardware format conversion via V# STRIDE + idxen=1 */
    if (opcode == SM4_OP_LD && dim == SM4_RES_DIM_BUFFER)
    {
        uint32_t vidx = c->ScratchAddr[0];
        srsrc = get_srv_sgpr(c, srv_slot);
        load_operand_ch(c, addr, 0u, vidx);
        if (has_aoff && off_u != 0)
            emit_vop2_imm(c, VOP2_ADD_I32, vidx, (uint32_t)(int32_t)off_u, vidx);
        emit_mubuf_ex(c, MUBUF_LOAD_FORMAT_XYZW, vdata_base, vidx, srsrc,
                      GCN_SRC_ZERO, 0u, 1u, 0u, 0u, 4u);
        emit_waitcnt(c, WAITCNT_VM0);
        for (ch = 0u; ch < 4u; ++ch)
        {
            if (dst->WriteMask & (1u << ch))
                store_operand_ch(c, dst, ch, vdata_base + (res->Swizzle[ch] & 3u), sat);
        }
        return;
    }

    if (is_lod)
    {
        srsrc = SGPR_TMP_DESC8;
        load_srv_table(c, SMRD_LOAD_DWORDX8, srsrc, srv_desc_offset(c, srv_slot));
        emit_linked_srv_guard(c, srsrc, 1);
        emit_image_type(c, srsrc);
    }
    else
        srsrc = get_srv_sgpr(c, srv_slot);
    if (samp)
        ssamp = get_samp_sgpr(c, samp_slot);

    if (dim == SM4_RES_DIM_TEXTURE1DARRAY || dim == SM4_RES_DIM_TEXTURE2DARRAY ||
        dim == SM4_RES_DIM_TEXTURECUBE ||
        dim == SM4_RES_DIM_TEXTURECUBEARRAY)
    {
        da = 1u;
    }

    if (opcode == SM4_OP_LD || opcode == SM4_OP_LD_MS)
    {
        unrm = 1u;
        /* Load integer pixel coordinates */
        load_operand_ch(c, addr, 0u, vaddr_base + naddr);
        if (has_aoff && off_u != 0)
            emit_vop2_imm(c, VOP2_ADD_I32, vaddr_base + naddr, (uint32_t)(int32_t)off_u, vaddr_base + naddr);
        naddr++;

        if (dim != SM4_RES_DIM_TEXTURE1D)
        {
            load_operand_ch(c, addr, 1u, vaddr_base + naddr);
            if (has_aoff && off_v != 0 && dim != SM4_RES_DIM_TEXTURE1DARRAY)
                emit_vop2_imm(c, VOP2_ADD_I32, vaddr_base + naddr, (uint32_t)(int32_t)off_v, vaddr_base + naddr);
            naddr++;
        }
        if (dim == SM4_RES_DIM_TEXTURE3D || dim == SM4_RES_DIM_TEXTURE2DARRAY)
        {
            load_operand_ch(c, addr, 2u, vaddr_base + naddr);
            if (has_aoff && off_w != 0 && dim == SM4_RES_DIM_TEXTURE3D)
                emit_vop2_imm(c, VOP2_ADD_I32, vaddr_base + naddr, (uint32_t)(int32_t)off_w, vaddr_base + naddr);
            naddr++;
        }

        if (opcode == SM4_OP_LD_MS)
        {
            /* MSAA sample index in ops[3] */
            load_operand_ch(c, &ops[3], 0u, vaddr_base + naddr++);
            if (dim == SM4_RES_DIM_TEXTURE2DMSARRAY)
                load_operand_ch(c, addr, 2u, vaddr_base + naddr++);
            mimg_op = MIMG_LOAD;
        }
        else if (addr->RegType == SM4_RT_IMMCONST && addr->Imm[addr->Swizzle[3]] == 0u)
        {
            mimg_op = MIMG_LOAD;
        }
        else
        {
            /* DXBC ld puts mip level in addr.w */
            load_operand_ch(c, addr, 3u, vaddr_base + naddr++);
            mimg_op = MIMG_LOAD_MIP;
        }
    }
    else
    {
        /* Sample instruction: AMD GCN MIMG vaddr order:
         * [offset(_o), bias(_b), z_compare(_c), grad(_d), s, t, r/slice, lod(_l)] */
        int is_cube = (dim == SM4_RES_DIM_TEXTURECUBE || dim == SM4_RES_DIM_TEXTURECUBEARRAY);
        uint32_t cube_grad_base = 0u;
        int use_o = gather_offset || (has_aoff && (off_u != 0 || off_v != 0 || off_w != 0));
        if (gather_offset)
        {
            /* CIK packs signed 6-bit U/V offsets in bits [5:0] and [13:8]. */
            uint32_t packed = vaddr_base + naddr++;
            uint32_t v = c->ScratchAddr[11];
            load_operand_ch(c, &ops[2], 0u, packed);
            load_operand_ch(c, &ops[2], 1u, v);
            emit_vop2_imm(c, VOP2_AND_B32, packed, 63u, packed);
            emit_vop2_imm(c, VOP2_AND_B32, v, 63u, v);
            emit_vop2_imm(c, VOP2_LSHLREV_B32, v, 8u, v);
            emit_vop2(c, VOP2_OR_B32, packed, GCN_VSRC(v), packed);
        }
        else if (use_o)
        {
            uint32_t packed = ((uint32_t)(off_u & 0x3F)) |
                              (((uint32_t)(off_v & 0x3F)) << 8) |
                              (((uint32_t)(off_w & 0x3F)) << 16);
            emit_v_mov_imm(c, vaddr_base + naddr++, packed);
        }

        if (is_lod)
        {
            mimg_op = MIMG_GET_LOD;
            dmask = 0x3u;
            vdata_cnt = 2u;
        }
        else if (is_gather)
        {
            /* Gather selects a texture channel via the sampler, not the SRV swizzle. */
            if (gather_cmp)
            {
                cmp_ref = vaddr_base + naddr++;
                load_operand_ch(c, &ops[gather_offset ? 5u : 4u], 0u, cmp_ref);
                mimg_op = use_o ? MIMG_GATHER4_C_LZ_O : MIMG_GATHER4_C_LZ;
                dmask = 0x1u;
            }
            else
            {
                mimg_op = use_o ? MIMG_GATHER4_LZ_O : MIMG_GATHER4_LZ;
                dmask = 1u << samp->Swizzle[0];
            }
        }
        else if (opcode == SM4_OP_SAMPLE_B)
        {
            if (num_ops < 5u) { ctx_fail(c, "sample_b missing bias operand"); return; }
            load_operand_ch(c, &ops[4], 0u, vaddr_base + naddr++);
            mimg_op = MIMG_SAMPLE_B;
        }
        else if (opcode == SM4_OP_SAMPLE_C || opcode == SM4_OP_SAMPLE_C_LZ)
        {
            if (num_ops < 5u) { ctx_fail(c, "sample_c missing ref operand"); return; }
            cmp_ref = vaddr_base + naddr++;
            load_operand_ch(c, &ops[4], 0u, cmp_ref);
            mimg_op = (opcode == SM4_OP_SAMPLE_C_LZ || c->Stage != PS4_GCN_STAGE_PS)
                      ? MIMG_SAMPLE_C_LZ : MIMG_SAMPLE_C;
            dmask = 0x1u;
            vdata_cnt = 1u;
            is_cmp = 1;
        }
        else if (opcode == SM4_OP_SAMPLE_D)
        {
            if (num_ops < 6u) { ctx_fail(c, "sample_d missing gradient operands"); return; }
            if (is_cube)
            {
                /* Reserve 4 VGPRs for projected 2D face gradients (ds/dx, dt/dx, ds/dy, dt/dy)
                 * filled right after cube projection computes invma and face_id. */
                cube_grad_base = naddr;
                naddr += 4u;
            }
            else
            {
                load_operand_ch(c, &ops[4], 0u, vaddr_base + naddr++);
                if (dim != SM4_RES_DIM_TEXTURE1D && dim != SM4_RES_DIM_TEXTURE1DARRAY)
                    load_operand_ch(c, &ops[4], 1u, vaddr_base + naddr++);
                if (dim == SM4_RES_DIM_TEXTURE3D)
                    load_operand_ch(c, &ops[4], 2u, vaddr_base + naddr++);
                load_operand_ch(c, &ops[5], 0u, vaddr_base + naddr++);
                if (dim != SM4_RES_DIM_TEXTURE1D && dim != SM4_RES_DIM_TEXTURE1DARRAY)
                    load_operand_ch(c, &ops[5], 1u, vaddr_base + naddr++);
                if (dim == SM4_RES_DIM_TEXTURE3D)
                    load_operand_ch(c, &ops[5], 2u, vaddr_base + naddr++);
            }
            mimg_op = MIMG_SAMPLE_D;
        }
        else if (opcode == SM4_OP_SAMPLE_L)
        {
            if (num_ops < 5u) { ctx_fail(c, "sample_l missing lod operand"); return; }
            if (ops[4].RegType == SM4_RT_IMMCONST && ops[4].Imm[ops[4].Swizzle[0]] == 0u)
                mimg_op = MIMG_SAMPLE_LZ;
            else
                mimg_op = MIMG_SAMPLE_L;
        }
        else
        {
            if (c->Stage != PS4_GCN_STAGE_PS)
                mimg_op = MIMG_SAMPLE_LZ;
            else
                mimg_op = MIMG_SAMPLE;
        }

        if (clamp && dim == SM4_RES_DIM_TEXTURE2D && mimg_op == MIMG_SAMPLE_LZ)
            mimg_op = MIMG_SAMPLE_L;
        else if (clamp && dim == SM4_RES_DIM_TEXTURE2D && mimg_op == MIMG_SAMPLE_C_LZ)
            mimg_op = MIMG_SAMPLE_C_L;

        /* Append texture coordinates s [, t [, r/slice]] */
        if (is_cube)
        {
            /* AMD GCN 1.1 cube projection:
             *   sc = v_cubesc_f32(rx, ry, rz)
             *   tc = v_cubetc_f32(rx, ry, rz)
             *   ma = v_cubema_f32(rx, ry, rz)   (= 2 * major_axis)
             *   id = v_cubeid_f32(rx, ry, rz)   (= 0..5)
             *   s  = sc * rcp(|ma|) + 1.5f      ([1.0, 2.0] seamless convention)
             *   t  = tc * rcp(|ma|) + 1.5f
             *   face = (CubeArray) ? max(0, rint(layer)) * 8.0f + id : id */
            uint32_t vx = c->ScratchSrc[0];
            uint32_t vy = c->ScratchSrc[1];
            uint32_t vz = c->ScratchSrc[2];
            uint32_t vlayer = c->ScratchSrc[3];
            uint32_t v_sc = c->ScratchAux[0];
            uint32_t v_tc = c->ScratchAux[1];
            uint32_t v_ma = c->ScratchAux[2];
            uint32_t v_id = c->ScratchAux[3];
            uint32_t v_15 = c->ScratchSrc[0];

            load_operand_ch(c, addr, 0u, vx);
            load_operand_ch(c, addr, 1u, vy);
            load_operand_ch(c, addr, 2u, vz);
            if (dim == SM4_RES_DIM_TEXTURECUBEARRAY && !is_lod)
                load_operand_ch(c, addr, 3u, vlayer);

            emit_vop3(c, VOP3_CUBESC_F32, v_sc, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
            emit_vop3(c, VOP3_CUBETC_F32, v_tc, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
            emit_vop3(c, VOP3_CUBEMA_F32, v_ma, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
            emit_vop3(c, VOP3_CUBEID_F32, v_id, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);

            /* invma = 1.0f / |ma| */
            emit_vop3(c, VOP3_RCP_F32, v_ma, GCN_VSRC(v_ma), 0u, 0u, 0u, 1u, 0u);

            emit_v_mov_imm(c, v_15, 0x3FC00000u); /* 1.5f */
            emit_vop3(c, VOP3_MAD_F32, vaddr_base + naddr + 0u,
                      GCN_VSRC(v_sc), GCN_VSRC(v_ma), GCN_VSRC(v_15), 0u, 0u, 0u);
            emit_vop3(c, VOP3_MAD_F32, vaddr_base + naddr + 1u,
                      GCN_VSRC(v_tc), GCN_VSRC(v_ma), GCN_VSRC(v_15), 0u, 0u, 0u);

            if (dim == SM4_RES_DIM_TEXTURECUBEARRAY && !is_lod)
            {
                uint32_t v_8 = c->ScratchSrc[1];
                emit_vop1(c, VOP1_RNDNE_F32, vlayer, GCN_VSRC(vlayer));
                emit_vop2(c, VOP2_MAX_F32, vlayer, GCN_SRC_ZERO, vlayer);
                emit_v_mov_imm(c, v_8, 0x41000000u); /* 8.0f */
                emit_vop3(c, VOP3_MAD_F32, vaddr_base + naddr + 2u,
                          GCN_VSRC(vlayer), GCN_VSRC(v_8), GCN_VSRC(v_id), 0u, 0u, 0u);
            }
            else
            {
                emit_vop1(c, VOP1_MOV_B32, vaddr_base + naddr + 2u, GCN_VSRC(v_id));
            }
            naddr += 3u;

            if (opcode == SM4_OP_SAMPLE_D)
            {
                /* Preserve invma and face_id outside ScratchAux[0..1] (which load_operand_ch may use) */
                uint32_t v_invma_saved = c->ScratchSrc[3];
                uint32_t v_id_saved = c->ScratchRes[0];
                uint32_t g;

                emit_vop1(c, VOP1_MOV_B32, v_invma_saved, GCN_VSRC(v_ma));
                emit_vop1(c, VOP1_MOV_B32, v_id_saved, GCN_VSRC(v_id));

                for (g = 0u; g < 2u; ++g)
                {
                    const DXBC_OPERAND *grad = &ops[4u + g];
                    uint32_t vgx = c->ScratchSrc[0];
                    uint32_t vgy = c->ScratchSrc[1];
                    uint32_t vgz = c->ScratchSrc[2];
                    uint32_t vtx = vaddr_base + cube_grad_base + g * 2u + 0u;
                    uint32_t vty = vaddr_base + cube_grad_base + g * 2u + 1u;

                    load_operand_ch(c, grad, 0u, vgx);
                    load_operand_ch(c, grad, 1u, vgy);
                    load_operand_ch(c, grad, 2u, vgz);

                    /* Select face tangent axes by face_id (0,1: ±X -> (z,y); 2,3: ±Y -> (x,z); 4,5: ±Z -> (x,y)) */
                    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO,
                              GCN_VSRC(v_id_saved), GCN_SRC_FOUR_F32, 0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vty,
                              GCN_VSRC(vgy), GCN_VSRC(vgz), GCN_SRC_VCC_LO, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO,
                              GCN_VSRC(v_id_saved), GCN_SRC_TWO_F32, 0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vtx,
                              GCN_VSRC(vgx), GCN_VSRC(vgz), GCN_SRC_VCC_LO, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vty,
                              GCN_VSRC(vty), GCN_VSRC(vgy), GCN_SRC_VCC_LO, 0u, 0u, 0u);

                    emit_vop2(c, VOP2_MUL_F32, vtx, GCN_VSRC(vtx), v_invma_saved);
                    emit_vop2(c, VOP2_MUL_F32, vty, GCN_VSRC(vty), v_invma_saved);
                }
            }
        }
        else
        {
            load_operand_ch(c, addr, 0u, vaddr_base + naddr++);
            if (dim != SM4_RES_DIM_TEXTURE1D && !(is_lod && dim == SM4_RES_DIM_TEXTURE1DARRAY))
                load_operand_ch(c, addr, 1u, vaddr_base + naddr++);
            if (dim == SM4_RES_DIM_TEXTURE3D || (!is_lod && dim == SM4_RES_DIM_TEXTURE2DARRAY))
                load_operand_ch(c, addr, 2u, vaddr_base + naddr++);

            /* CIK array slice rounding + non-negative clamp avoids negative-slice wrap bug */
            if (dim == SM4_RES_DIM_TEXTURE1DARRAY || dim == SM4_RES_DIM_TEXTURE2DARRAY)
            {
                if (is_lod)
                    emit_v_mov_imm(c, vaddr_base + naddr++, 0u);
                else
                {
                    uint32_t vslice = vaddr_base + (naddr - 1u);
                    emit_vop1(c, VOP1_RNDNE_F32, vslice, GCN_VSRC(vslice));
                    emit_vop2(c, VOP2_MAX_F32, vslice, GCN_SRC_ZERO, vslice);
                }
            }
        }

        /* Use explicit LOD zero rather than the LZ fetch when clamping is possible. */
        if (mimg_op == MIMG_SAMPLE_L && opcode == SM4_OP_SAMPLE_L)
            load_operand_ch(c, &ops[4], 0u, vaddr_base + naddr++);
        else if (mimg_op == MIMG_SAMPLE_L || mimg_op == MIMG_SAMPLE_C_L)
            emit_v_mov_imm(c, vaddr_base + naddr++, 0u);

        /* CIK SAMPLE_*_O mirrors the SAMPLE family at opcodes 0x30..0x3f. */
        if (use_o && !is_gather)
            mimg_op += MIMG_SAMPLE_O - MIMG_SAMPLE;
    }

    if (mimg_op == MIMG_LOAD_MIP && dim == SM4_RES_DIM_TEXTURE3D &&
        !(c->Options & PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS))
    {
        uint32_t done = 0u;
        if (clamp)
        {
            uint32_t load, some;
            emit_sop2(c, SOP2_OR_B32, SGPR_SCRATCH0, srsrc + 7u, GCN_SRC_ZERO);
            load = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);
            emit_sop2(c, SOP2_AND_B32, SGPR_SCRATCH0, srsrc + 7u, GCN_SRC_LITERAL);
            emit_dw(c, PS4_IMG_MINLOD_EMPTY);
            some = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);
            emit_image_min_lod_oob(c, vdata_base, srsrc, 0x8u);
            done = emit_sopp(c, SOPP_BRANCH, 0);
            patch_branch(c, some, c->CodeLen);
            /* The load below returns zero for a mip that the view does not have. */
            emit_sop2(c, SOP2_LSHR_B32, SGPR_SCRATCH0, srsrc + 7u, GCN_SRC_ZERO + PS4_IMG_MINLOD_FRACTION_BITS);
            emit_vop3(c, VOP3_CMP_GE_U32, GCN_SRC_VCC_LO, GCN_VSRC(vaddr_base + 3u), SGPR_SCRATCH0, 0u, 0u, 0u, 0u);
            emit_vop3(c, VOP3_CNDMASK_B32, vaddr_base + 3u, GCN_SRC_NEG1_INT, GCN_VSRC(vaddr_base + 3u),
                      GCN_SRC_VCC_LO, 0u, 0u, 0u);
            patch_branch(c, load, c->CodeLen);
        }
        emit_volume_mip_load(c, srv_slot, vaddr_base, vdata_base);
        if (clamp)
            patch_branch(c, done, c->CodeLen);
    }
    else if (is_lod)
    {
        uint32_t skip, last_level = SGPR_SCRATCH0, shifted_level = SGPR_SCRATCH0 + 1u;
        uint32_t shifted_base = SGPR_SCRATCH0 + 2u;
        /* Null SRVs have a zero descriptor. Avoid a texture query on them. */
        for (ch = 0u; ch < 4u; ++ch)
            emit_v_mov_imm(c, vdata_base + ch, 0u);
        emit_sop2(c, SOP2_OR_B32, SGPR_SCRATCH0, srsrc + 3u, GCN_SRC_ZERO);
        skip = emit_sopp(c, SOPP_CBRANCH_SCC0, 0);

        /* GET_LOD does not fetch texels. Add BASE_LEVEL to the view-relative
         * last level when programming the temporary descriptor. */
        load_srv_table(c, SMRD_LOAD_DWORD, last_level, srv_dim_offset(c, srv_slot) + 12u);
        emit_sop2(c, SOP2_ADD_U32, last_level, last_level, GCN_SRC_NEG1_INT);
        emit_sop2(c, SOP2_MIN_U32, last_level, last_level, GCN_SRC_ZERO + CIK_IMG_LAST_LEVEL_MAX);
        emit_sop2(c, SOP2_LSHL_B32, shifted_level, last_level, GCN_SRC_ZERO + CIK_IMG_LAST_LEVEL_SHIFT);
        emit_sop2(c, SOP2_AND_B32, shifted_base, srsrc + 3u, GCN_SRC_LITERAL);
        emit_dw(c, CIK_IMG_BASE_LEVEL_MASK);
        emit_sop2(c, SOP2_LSHL_B32, shifted_base, shifted_base,
                  GCN_SRC_ZERO + CIK_IMG_LAST_LEVEL_SHIFT - CIK_IMG_BASE_LEVEL_SHIFT);
        emit_sop2(c, SOP2_ADD_U32, shifted_level, shifted_level, shifted_base);
        emit_sop2(c, SOP2_AND_B32, srsrc + 3u, srsrc + 3u, GCN_SRC_LITERAL);
        emit_dw(c, ~(CIK_IMG_LAST_LEVEL_MAX << CIK_IMG_LAST_LEVEL_SHIFT));
        emit_sop2(c, SOP2_OR_B32, srsrc + 3u, srsrc + 3u, shifted_level);
        emit_mimg(c, mimg_op, vdata_base, vaddr_base, srsrc, ssamp, dmask, 0u, da, vdata_cnt, naddr);
        emit_waitcnt(c, WAITCNT_VM0);
        emit_zero_footprint_lod(c, vdata_base, vaddr_base, naddr, ssamp, last_level);
        if (clamp)
            emit_resource_lod_result(c, vdata_base, srsrc);
        patch_branch(c, skip, c->CodeLen);
    }
    else if (opcode == SM4_OP_LD_MS)
    {
        const uint32_t count = SGPR_SCRATCH0;
        const uint32_t saved = SGPR_SCRATCH0 + 2u;
        uint32_t invalid, skip;

        for (ch = 0u; ch < 4u; ++ch)
            emit_v_mov_imm(c, vdata_base + ch, 0u);
        if (dim == SM4_RES_DIM_TEXTURE2DMSARRAY)
            load_srv_table(c, SMRD_LOAD_DWORD, SGPR_TMP_SAMP4, srv_dim_offset(c, srv_slot) + 8u);
        invalid = emit_msaa_descriptor_samples(c, srsrc + 3u, count);
        emit_sop1(c, SOP1_MOV_B64, saved, GCN_SRC_EXEC_LO);
        emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(vaddr_base + 2u),
                  count, 0u, 0u, 0u, 0u);
        emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
        /* WORD2 has logical extents minus one, not the padded tiled pitch. */
        emit_msaa_descriptor_bound(c, count, srsrc + 2u, 0u, 14u);
        emit_msaa_mask_coordinate(c, vaddr_base, count);
        emit_msaa_descriptor_bound(c, count, srsrc + 2u, 14u, 14u);
        emit_msaa_mask_coordinate(c, vaddr_base + 1u, count);
        if (dim == SM4_RES_DIM_TEXTURE2DMSARRAY)
        {
            emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(vaddr_base + 3u),
                      SGPR_TMP_SAMP4, 0u, 0u, 0u, 0u);
            emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
        }
        skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
        if (dim == SM4_RES_DIM_TEXTURE2DMSARRAY)
            emit_msaa_slice_load(c, srsrc, vaddr_base, vdata_base);
        else
        {
            emit_mimg(c, mimg_op, vdata_base, vaddr_base, srsrc, ssamp, dmask, unrm, da, vdata_cnt, naddr);
            emit_waitcnt(c, WAITCNT_VM0);
        }
        patch_branch(c, skip, c->CodeLen);
        emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, saved);
        patch_branch(c, invalid, c->CodeLen);
    }
    else
    {
        uint32_t skip = 0;
        if (clamp)
        {
            uint32_t alpha_mask = (is_cmp || gather_cmp) ? 0u :
                                  is_gather ? (dmask == 0x8u ? 0xfu : 0u) : 0x8u;
            if (samp && !is_gather)
            {
                emit_sampler_resource_min_lod(c, srsrc, ssamp);
                ssamp = SGPR_TMP_SAMP4;
            }
            /* The mip of a load is its last address. */
            emit_image_min_lod(c, opcode, mimg_op, vaddr_base + naddr - 1u, vdata_base, srsrc, ssamp,
                               alpha_mask, is_gather,
                               gather_cmp ? 4u : is_cmp ? 1u : 0u, cmp_ref);
            skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
        }
        emit_mimg(c, mimg_op, vdata_base, vaddr_base, srsrc, ssamp,
                  dmask, unrm, da, vdata_cnt, naddr);
        emit_waitcnt(c, WAITCNT_VM0);
        if (clamp)
        {
            patch_branch(c, skip, c->CodeLen);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, SGPR_SCRATCH0 + 2u);
        }
    }

    /* For Gather4 the resource swizzle selects returned texels rather than channels. */
    for (ch = 0u; ch < 4u; ++ch)
    {
        if (dst->WriteMask & (1u << ch))
        {
            uint32_t src_ch = is_cmp ? 0u : res->Swizzle[ch];
            store_operand_ch(c, dst, ch, vdata_base + src_ch, sat);
        }
    }
}

static void
emit_msaa_sample_position(GCN_CTX *c, const DXBC_OPERAND *ops, uint32_t index,
                          uint32_t count, uint32_t x, uint32_t y)
{
    const uint32_t shift = c->ScratchSrc[0];
    uint32_t ch;

    emit_vop2(c, VOP2_LSHLREV_B32, shift, GCN_SRC_ZERO + 2u, index);
    emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(index), count, 0u, 0u, 0u, 0u);
    for (ch = 0u; ch < 4u; ++ch)
    {
        uint32_t dst = c->ScratchRes[ch], comp = ops[1].Swizzle[ch];
        if (!(ops[0].WriteMask & (1u << ch)) || comp > 1u)
            continue;
        emit_ps_scale_subpixel_offset(c, dst, comp ? y : x, GCN_VSRC(shift));
        emit_vop3(c, VOP3_CNDMASK_B32, dst, GCN_SRC_ZERO, GCN_VSRC(dst), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }
}

static void
emit_msaa_resource_query(GCN_CTX *c, const DXBC_OPERAND *ops, int position, int as_uint, int sat)
{
    const DXBC_OPERAND *res = &ops[1];
    uint32_t slot = res->Idx[0].Imm, dim, word3, ch, done;
    const uint32_t count = SGPR_SCRATCH0;
    const uint32_t x = SGPR_SCRATCH0 + 1u, y = SGPR_SCRATCH0 + 2u;
    const uint32_t index = c->ScratchSrc[1];

    if (res->Order != 1u || res->Idx[0].HasRel || slot >= MAX_SRVS)
    {
        ctx_fail(c, "MSAA sample query requires a statically indexed SRV");
        return;
    }
    dim = c->ResDim[slot];
    if (dim != SM4_RES_DIM_TEXTURE2DMS && dim != SM4_RES_DIM_TEXTURE2DMSARRAY)
    {
        ctx_fail(c, "MSAA sample query requires a Texture2DMS or Texture2DMSArray");
        return;
    }
    if (position)
        load_operand_ch(c, &ops[2], 0u, index);
    word3 = get_srv_sgpr(c, slot) + 3u;
    for (ch = 0u; ch < 4u; ++ch)
        if (ops[0].WriteMask & (1u << ch))
            emit_v_mov_imm(c, c->ScratchRes[ch], 0u);

    done = emit_msaa_descriptor_samples(c, word3, count);
    if (!position)
    {
        for (ch = 0u; ch < 4u; ++ch)
            if ((ops[0].WriteMask & (1u << ch)) && res->Swizzle[ch] == 0u)
                emit_vop1(c, as_uint ? VOP1_MOV_B32 : VOP1_CVT_F32_U32, c->ScratchRes[ch], count);
    }
    else
    {
        uint32_t check8, use_pattern, unsupported, centered;

        /* MSAA SRVs use descriptor word 7 for the center-pattern flag, not MinLOD. */
        emit_sop2(c, SOP2_AND_B32, x, word3 + 4u, GCN_SRC_ONE_INT);
        centered = emit_sopp(c, SOPP_CBRANCH_SCC1, 0);

        emit_sop2(c, SOP2_XOR_B32, x, count, GCN_SRC_ZERO + 4u);
        check8 = emit_sopp(c, SOPP_CBRANCH_SCC1, 0);
        emit_sop1(c, SOP1_MOV_B32, x, GCN_SRC_LITERAL);
        emit_dw(c, PS4_GFX7_SAMPLES_4_X);
        emit_sop1(c, SOP1_MOV_B32, y, GCN_SRC_LITERAL);
        emit_dw(c, PS4_GFX7_SAMPLES_4_Y);
        use_pattern = emit_sopp(c, SOPP_BRANCH, 0);
        patch_branch(c, check8, c->CodeLen);
        emit_sop2(c, SOP2_XOR_B32, x, count, GCN_SRC_ZERO + 8u);
        unsupported = emit_sopp(c, SOPP_CBRANCH_SCC1, 0);
        emit_sop1(c, SOP1_MOV_B32, x, GCN_SRC_LITERAL);
        emit_dw(c, PS4_GFX7_SAMPLES_8_X);
        emit_sop1(c, SOP1_MOV_B32, y, GCN_SRC_LITERAL);
        emit_dw(c, PS4_GFX7_SAMPLES_8_Y);
        patch_branch(c, use_pattern, c->CodeLen);

        emit_msaa_sample_position(c, ops, index, count, x, y);
        patch_branch(c, unsupported, c->CodeLen);
        patch_branch(c, centered, c->CodeLen);
    }
    patch_branch(c, done, c->CodeLen);
    commit_res(c, &ops[0], sat);
}

static void
emit_resinfo(GCN_CTX *c, uint32_t flags, const DXBC_OPERAND *ops, uint32_t num_ops, int sat)
{
    const DXBC_OPERAND *dst = &ops[0];
    const DXBC_OPERAND *mip_op = &ops[1];
    const DXBC_OPERAND *res_op = &ops[2];
    int is_uav;
    uint32_t slot, dim, tbl_offset, ch;
    uint32_t vmip = c->ScratchSrc[0];

    if (num_ops < 3u)
    {
        ctx_fail(c, "resinfo missing operands");
        return;
    }
    is_uav = (res_op->RegType == SM5_RT_UAV);
    slot = (res_op->Order >= 1u) ? res_op->Idx[0].Imm : 0u;
    if (is_uav && c->Stage == PS4_GCN_STAGE_PS && !valid_ps_uav_operand(c, res_op, RES_KIND_TYPED))
        return;
    if (is_uav)
    {
        dim = (slot < MAX_UAVS) ? c->UavDim[slot] : SM4_RES_DIM_TEXTURE2D;
        tbl_offset = uav_dim_offset(c, slot < MAX_UAVS ? slot : 0u);
    }
    else
    {
        dim = (slot < MAX_SRVS) ? c->ResDim[slot] : SM4_RES_DIM_TEXTURE2D;
        tbl_offset = srv_dim_offset(c, slot < MAX_SRVS ? slot : 0u);
    }

    /* Load SRV_DIM/UAV_DIM = { Width, Height, DepthOrArray, MipLevels } */
    load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_SAMP4, tbl_offset);

    load_operand_ch(c, mip_op, 0u, vmip);
    emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(vmip),
              SGPR_TMP_SAMP4 + 3u, 0u, 0u, 0u, 0u);

    for (ch = 0u; ch < 4u; ++ch)
    {
        uint32_t r = c->ScratchRes[ch];
        int is_extent = 0;
        if (ch == 0u)
        {
            is_extent = 1;
            emit_vop1(c, VOP1_MOV_B32, r, SGPR_TMP_SAMP4 + 0u);
            emit_vop2(c, VOP2_LSHRREV_B32, r, GCN_VSRC(vmip), r);
            emit_vop2(c, VOP2_MAX_U32, r, GCN_SRC_ONE_INT, r);
        }
        else if (ch == 1u)
        {
            if (dim == SM4_RES_DIM_TEXTURE1D || dim == SM4_RES_DIM_BUFFER)
                emit_v_mov_imm(c, r, 0u);
            else
            {
                emit_vop1(c, VOP1_MOV_B32, r, SGPR_TMP_SAMP4 + 1u);
                if (dim != SM4_RES_DIM_TEXTURE1DARRAY)
                {
                    is_extent = 1;
                    emit_vop2(c, VOP2_LSHRREV_B32, r, GCN_VSRC(vmip), r);
                    emit_vop2(c, VOP2_MAX_U32, r, GCN_SRC_ONE_INT, r);
                }
            }
        }
        else if (ch == 2u)
        {
            if (dim == SM4_RES_DIM_TEXTURE3D)
            {
                is_extent = 1;
                emit_vop1(c, VOP1_MOV_B32, r, SGPR_TMP_SAMP4 + 2u);
                emit_vop2(c, VOP2_LSHRREV_B32, r, GCN_VSRC(vmip), r);
                emit_vop2(c, VOP2_MAX_U32, r, GCN_SRC_ONE_INT, r);
            }
            else if (dim == SM4_RES_DIM_TEXTURE2DARRAY || dim == SM4_RES_DIM_TEXTURECUBEARRAY ||
                     dim == SM4_RES_DIM_TEXTURE2DMSARRAY)
            {
                emit_vop1(c, VOP1_MOV_B32, r, SGPR_TMP_SAMP4 + 2u);
            }
            else
            {
                emit_v_mov_imm(c, r, 0u);
            }
        }
        else
        {
            emit_vop1(c, VOP1_MOV_B32, r, SGPR_TMP_SAMP4 + 3u);
        }

        /* Missing views have zero mips; an invalid mip leaves only the mip count. */
        if (ch < 3u)
            emit_vop3(c, VOP3_CNDMASK_B32, r, GCN_SRC_ZERO, GCN_VSRC(r), GCN_SRC_VCC_LO, 0u, 0u, 0u);

        if (flags != 2u) /* float or rcpFloat */
        {
            emit_vop1(c, VOP1_CVT_F32_U32, r, GCN_VSRC(r));
            if (flags == 1u && is_extent)
                emit_vop1(c, VOP1_RCP_F32, r, GCN_VSRC(r));
        }
    }

    for (ch = 0u; ch < 4u; ++ch)
    {
        if (dst->WriteMask & (1u << ch))
            store_operand_ch(c, dst, ch, c->ScratchRes[res_op->Swizzle[ch]], sat);
    }
}

/* ============================================================================
 * Compute Shader 5.0 Emitters (UAV / Raw / Structured / TGSM / Atomics / Sync)
 * ============================================================================ */

static void
emit_bufinfo(GCN_CTX *c, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    const DXBC_OPERAND *dst = &ops[0];
    const DXBC_OPERAND *res = &ops[1];
    int is_uav;
    uint32_t slot, tbl_offset, kind, ch;

    if (num_ops < 2u)
    {
        ctx_fail(c, "bufinfo missing operands");
        return;
    }
    is_uav = (res->RegType == SM5_RT_UAV);
    slot = res->Idx[0].Imm;
    if (res->Order != 1u || res->Idx[0].HasRel ||
        (is_uav ? slot >= MAX_UAVS || c->UavDim[slot] != SM4_RES_DIM_BUFFER
                : res->RegType != SM4_RT_RESOURCE || slot >= MAX_SRVS || c->ResDim[slot] != SM4_RES_DIM_BUFFER))
    {
        ctx_fail(c, "bufinfo requires a declared buffer SRV or UAV");
        return;
    }
    tbl_offset = is_uav ? uav_dim_offset(c, slot) : srv_dim_offset(c, slot);
    kind = is_uav ? c->UavKind[slot] : c->SrvKind[slot];

    load_srv_table(c, SMRD_LOAD_DWORD, SGPR_TMP_SAMP4, tbl_offset);
    /* P43D DIM.x counts view elements. Raw views count dwords, but DXBC queries bytes. */
    if (kind == RES_KIND_RAW)
        emit_sop2(c, SOP2_LSHL_B32, SGPR_TMP_SAMP4, SGPR_TMP_SAMP4, GCN_SRC_ZERO + 2u);
    emit_vop1(c, VOP1_MOV_B32, c->ScratchRes[0], SGPR_TMP_SAMP4 + 0u);
    for (ch = 0u; ch < 4u; ++ch)
        if (dst->WriteMask & (1u << ch))
            store_operand_ch(c, dst, ch, c->ScratchRes[0], 0);
}

static void
emit_struct_byte_addr(GCN_CTX *c, uint32_t vaddr_out, uint32_t vidx, uint32_t voff, uint32_t stride)
{
    if (stride == 4u)
    {
        emit_vop2_imm(c, VOP2_LSHLREV_B32, vaddr_out, 2u, vidx);
    }
    else if (stride == 8u)
    {
        emit_vop2_imm(c, VOP2_LSHLREV_B32, vaddr_out, 3u, vidx);
    }
    else if (stride == 16u)
    {
        emit_vop2_imm(c, VOP2_LSHLREV_B32, vaddr_out, 4u, vidx);
    }
    else
    {
        uint32_t vstr = c->ScratchAddr[6];
        emit_v_mov_imm(c, vstr, stride);
        emit_vop3(c, VOP3_MUL_LO_U32, vaddr_out, GCN_VSRC(vidx), GCN_VSRC(vstr), 0u, 0u, 0u, 0u);
    }
    emit_vop2(c, VOP2_ADD_I32, vaddr_out, GCN_VSRC(voff), vaddr_out);
}

static void
emit_ps_struct_addr(GCN_CTX *c, const DXBC_OPERAND *idx, const DXBC_OPERAND *offset,
                    uint32_t offset_ch, uint32_t stride, uint32_t end)
{
    const uint32_t vi = c->ScratchAddr[0], vo = c->ScratchAddr[1], limit = c->ScratchAddr[6];

    /* Keep the record index separate from the byte offset so a large index
     * cannot wrap into the view. Send cross-record offsets to an invalid index. */
    if (end > stride)
    {
        emit_vop1(c, VOP1_MOV_B32, vi, GCN_SRC_NEG1_INT);
        emit_vop1(c, VOP1_MOV_B32, vo, GCN_SRC_ZERO);
        return;
    }
    load_operand_ch(c, idx, 0u, vi);
    load_operand_ch(c, offset, offset_ch, vo);
    emit_v_mov_imm(c, limit, stride - end);
    emit_vop3(c, VOP3_CMP_LE_U32, GCN_SRC_VCC_LO, GCN_VSRC(vo), GCN_VSRC(limit), 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, vi, GCN_SRC_NEG1_INT, GCN_VSRC(vi), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, vo, GCN_SRC_ZERO, GCN_VSRC(vo), GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

static void
emit_ld_raw_or_struct(GCN_CTX *c, int is_struct, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    const DXBC_OPERAND *dst = &ops[0];
    const DXBC_OPERAND *idx_op = is_struct ? &ops[1] : NULL;
    const DXBC_OPERAND *off_op = is_struct ? &ops[2] : &ops[1];
    const DXBC_OPERAND *res = is_struct ? &ops[3] : &ops[2];
    uint32_t vaddr = c->ScratchAddr[0];
    uint32_t ch;

    if (num_ops < (is_struct ? 4u : 3u))
    {
        ctx_fail(c, "%s missing operands", is_struct ? "ld_structured" : "ld_raw");
        return;
    }

    if (res->RegType == SM5_RT_TGSM)
    {
        uint32_t gid = (res->Order >= 1u) ? res->Idx[0].Imm : 0u;
        if (gid >= MAX_TGSMS || !c->TgsmDeclared[gid])
        {
            ctx_fail(c, "Undeclared TGSM g%u in %s", gid, is_struct ? "ld_structured" : "ld_raw");
            return;
        }
        if (is_struct)
        {
            uint32_t vidx = c->ScratchAddr[4];
            uint32_t voff = c->ScratchAddr[5];
            load_operand_ch(c, idx_op, 0u, vidx);
            load_operand_ch(c, off_op, 0u, voff);
            emit_struct_byte_addr(c, vaddr, vidx, voff, c->TgsmStride[gid]);
        }
        else
        {
            load_operand_ch(c, off_op, 0u, vaddr);
        }
        for (ch = 0u; ch < 4u; ++ch)
        {
            if (dst->WriteMask & (1u << ch))
            {
                uint32_t src_ch = res->Swizzle[ch] & 3u;
                emit_ds(c, DS_READ_B32, c->ScratchRes[ch], vaddr, 0u, 0u,
                        (uint16_t)(c->TgsmOffset[gid] + src_ch * 4u), 1, 0, 0);
            }
        }
        emit_waitcnt(c, WAITCNT_LGKM0);
        commit_res(c, dst, 0);
        return;
    }

    if (res->RegType == SM4_RT_RESOURCE || res->RegType == SM5_RT_UAV)
    {
        int is_uav = (res->RegType == SM5_RT_UAV);
        uint32_t slot = (res->Order >= 1u) ? res->Idx[0].Imm : 0u;
        uint32_t stride = is_uav
                          ? (slot < MAX_UAVS ? c->UavStride[slot] : 0u)
                          : (slot < MAX_SRVS ? c->SrvStride[slot] : 0u);
        uint32_t srsrc, min_ch = 4u, max_ch = 0u, cnt, load_op;
        int ps_struct = is_uav && c->Stage == PS4_GCN_STAGE_PS && is_struct;

        if (is_uav && c->Stage == PS4_GCN_STAGE_PS &&
            !valid_ps_uav_operand(c, res, is_struct ? RES_KIND_STRUCTURED : RES_KIND_RAW))
            return;
        if (is_struct && !ps_struct)
        {
            uint32_t vidx = c->ScratchAddr[4];
            uint32_t voff = c->ScratchAddr[5];
            load_operand_ch(c, idx_op, 0u, vidx);
            load_operand_ch(c, off_op, 0u, voff);
            emit_struct_byte_addr(c, vaddr, vidx, voff, stride);
        }
        else if (!ps_struct)
        {
            load_operand_ch(c, off_op, 0u, vaddr);
        }

        for (ch = 0u; ch < 4u; ++ch)
        {
            if (dst->WriteMask & (1u << ch))
            {
                uint32_t sc = res->Swizzle[ch] & 3u;
                if (sc < min_ch) min_ch = sc;
                if (sc > max_ch) max_ch = sc;
            }
        }
        if (min_ch > max_ch)
            return;

        if (ps_struct)
            emit_ps_struct_addr(c, idx_op, off_op, 0u, stride, (max_ch + 1u) * 4u);
        cnt = max_ch - min_ch + 1u;
        load_op = (cnt == 1u) ? MUBUF_LOAD_DWORD :
                  (cnt == 2u) ? MUBUF_LOAD_DWORDX2 :
                  (cnt == 3u) ? MUBUF_LOAD_DWORDX3 : MUBUF_LOAD_DWORDX4;
        srsrc = is_uav ? get_uav_sgpr(c, slot, 1) : get_srv_sgpr(c, slot);
        emit_mubuf_ex(c, load_op, c->ScratchRes[min_ch], vaddr, srsrc,
                      GCN_SRC_ZERO, 1u, ps_struct, is_uav ? 1u : 0u, min_ch * 4u, cnt);
        emit_waitcnt(c, WAITCNT_VM0);

        for (ch = 0u; ch < 4u; ++ch)
        {
            if (dst->WriteMask & (1u << ch))
                store_operand_ch(c, dst, ch, c->ScratchRes[res->Swizzle[ch] & 3u], 0);
        }
        return;
    }

    ctx_fail(c, "Unsupported resource type 0x%x in %s", res->RegType,
             is_struct ? "ld_structured" : "ld_raw");
}

static void
emit_store_raw_or_struct(GCN_CTX *c, int is_struct, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    const DXBC_OPERAND *dst = &ops[0];
    const DXBC_OPERAND *idx_op = is_struct ? &ops[1] : NULL;
    const DXBC_OPERAND *off_op = is_struct ? &ops[2] : &ops[1];
    const DXBC_OPERAND *src = is_struct ? &ops[3] : &ops[2];
    uint32_t vaddr = c->ScratchAddr[0];
    uint32_t mask = dst->WriteMask ? dst->WriteMask : 0x1u;
    uint32_t ch;

    if (num_ops < (is_struct ? 4u : 3u))
    {
        ctx_fail(c, "%s missing operands", is_struct ? "store_structured" : "store_raw");
        return;
    }

    for (ch = 0u; ch < 4u; ++ch)
    {
        if (mask & (1u << ch))
            load_operand_ch(c, src, ch, c->ScratchRes[ch]);
    }

    if (dst->RegType == SM5_RT_TGSM)
    {
        uint32_t gid = (dst->Order >= 1u) ? dst->Idx[0].Imm : 0u;
        if (gid >= MAX_TGSMS || !c->TgsmDeclared[gid])
        {
            ctx_fail(c, "Undeclared TGSM g%u in %s", gid, is_struct ? "store_structured" : "store_raw");
            return;
        }
        if (is_struct)
        {
            uint32_t vidx = c->ScratchAddr[4];
            uint32_t voff = c->ScratchAddr[5];
            load_operand_ch(c, idx_op, 0u, vidx);
            load_operand_ch(c, off_op, 0u, voff);
            emit_struct_byte_addr(c, vaddr, vidx, voff, c->TgsmStride[gid]);
        }
        else
        {
            load_operand_ch(c, off_op, 0u, vaddr);
        }
        for (ch = 0u; ch < 4u; ++ch)
        {
            if (mask & (1u << ch))
            {
                emit_ds(c, DS_WRITE_B32, 0u, vaddr, c->ScratchRes[ch], 0u,
                        (uint16_t)(c->TgsmOffset[gid] + ch * 4u), 0, 1, 0);
            }
        }
        emit_waitcnt(c, WAITCNT_LGKM0);
        return;
    }

    if (dst->RegType == SM5_RT_UAV)
    {
        uint32_t slot = (dst->Order >= 1u) ? dst->Idx[0].Imm : 0u;
        uint32_t stride = (slot < MAX_UAVS) ? c->UavStride[slot] : 0u;
        uint32_t srsrc;
        int ps_struct = c->Stage == PS4_GCN_STAGE_PS && is_struct;

        if (c->Stage == PS4_GCN_STAGE_PS &&
            !valid_ps_uav_operand(c, dst, is_struct ? RES_KIND_STRUCTURED : RES_KIND_RAW))
            return;
        if (ps_struct)
        {
            uint32_t end = (mask & 8u) ? 16u : (mask & 4u) ? 12u : (mask & 2u) ? 8u : 4u;
            emit_ps_struct_addr(c, idx_op, off_op, 0u, stride, end);
        }
        else if (is_struct)
        {
            uint32_t vidx = c->ScratchAddr[4];
            uint32_t voff = c->ScratchAddr[5];
            load_operand_ch(c, idx_op, 0u, vidx);
            load_operand_ch(c, off_op, 0u, voff);
            emit_struct_byte_addr(c, vaddr, vidx, voff, stride);
        }
        else
        {
            load_operand_ch(c, off_op, 0u, vaddr);
        }

        srsrc = get_uav_sgpr(c, slot, 1);
        begin_memory_write(c);
        if (mask == 0x1u || mask == 0x3u || mask == 0x7u || mask == 0xFu)
        {
            uint32_t cnt = (mask == 0x1u) ? 1u : (mask == 0x3u) ? 2u : (mask == 0x7u) ? 3u : 4u;
            uint32_t st_op = (cnt == 1u) ? MUBUF_STORE_DWORD :
                             (cnt == 2u) ? MUBUF_STORE_DWORDX2 :
                             (cnt == 3u) ? MUBUF_STORE_DWORDX3 : MUBUF_STORE_DWORDX4;
            emit_mubuf_ex(c, st_op, c->ScratchRes[0], vaddr, srsrc,
                          GCN_SRC_ZERO, 1u, ps_struct, 1u, 0u, cnt);
        }
        else
        {
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (mask & (1u << ch))
                {
                    emit_mubuf_ex(c, MUBUF_STORE_DWORD, c->ScratchRes[ch], vaddr, srsrc,
                                  GCN_SRC_ZERO, 1u, ps_struct, 1u, ch * 4u, 1u);
                }
            }
        }
        end_memory_write(c, UINT32_MAX, 0u);
        emit_waitcnt(c, WAITCNT_VM0);
        return;
    }

    ctx_fail(c, "Unsupported destination type 0x%x in %s", dst->RegType,
             is_struct ? "store_structured" : "store_raw");
}

static void
emit_ld_uav_typed(GCN_CTX *c, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    const DXBC_OPERAND *dst = &ops[0];
    const DXBC_OPERAND *addr = &ops[1];
    const DXBC_OPERAND *uav = &ops[2];
    uint32_t slot, dim, srsrc, ch;

    if (num_ops < 3u)
    {
        ctx_fail(c, "ld_uav_typed missing operands");
        return;
    }
    if (c->Stage == PS4_GCN_STAGE_PS && !valid_ps_uav_operand(c, uav, RES_KIND_TYPED))
        return;
    slot = (uav->Order >= 1u) ? uav->Idx[0].Imm : 0u;
    dim = (slot < MAX_UAVS && c->UavDim[slot] != 0u) ? c->UavDim[slot] : SM4_RES_DIM_BUFFER;

    if (dim == SM4_RES_DIM_BUFFER)
    {
        uint32_t vidx = c->ScratchAddr[0];
        load_operand_ch(c, addr, 0u, vidx);
        srsrc = get_uav_sgpr(c, slot, 1);
        emit_mubuf_ex(c, MUBUF_LOAD_FORMAT_XYZW, c->ScratchRes[0], vidx, srsrc,
                      GCN_SRC_ZERO, 0u, 1u, 1u, 0u, 4u);
        emit_waitcnt(c, WAITCNT_VM0);
    }
    else
    {
        uint32_t vaddr = c->ScratchAddr[0];
        uint32_t naddr = 0u;
        uint32_t da = (dim == SM4_RES_DIM_TEXTURE1DARRAY || dim == SM4_RES_DIM_TEXTURE2DARRAY) ? 1u : 0u;
        load_operand_ch(c, addr, 0u, vaddr + naddr++);
        if (dim != SM4_RES_DIM_TEXTURE1D)
            load_operand_ch(c, addr, 1u, vaddr + naddr++);
        if (dim == SM4_RES_DIM_TEXTURE3D || dim == SM4_RES_DIM_TEXTURE2DARRAY)
            load_operand_ch(c, addr, 2u, vaddr + naddr++);
        srsrc = get_uav_sgpr(c, slot, 0);
        emit_mimg_ex(c, MIMG_LOAD, c->ScratchRes[0], vaddr, srsrc, 0u,
                     0xFu, 1u, da, 1u, 4u, naddr);
        emit_waitcnt(c, WAITCNT_VM0);
    }

    for (ch = 0u; ch < 4u; ++ch)
    {
        if (dst->WriteMask & (1u << ch))
            store_operand_ch(c, dst, ch, c->ScratchRes[uav->Swizzle[ch] & 3u], 0);
    }
}

static void
emit_store_uav_typed(GCN_CTX *c, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    const DXBC_OPERAND *uav = &ops[0];
    const DXBC_OPERAND *addr = &ops[1];
    const DXBC_OPERAND *src = &ops[2];
    uint32_t slot, dim, srsrc, ch;

    if (num_ops < 3u)
    {
        ctx_fail(c, "store_uav_typed missing operands");
        return;
    }
    if (c->Stage == PS4_GCN_STAGE_PS && !valid_ps_uav_operand(c, uav, RES_KIND_TYPED))
        return;
    slot = (uav->Order >= 1u) ? uav->Idx[0].Imm : 0u;
    dim = (slot < MAX_UAVS && c->UavDim[slot] != 0u) ? c->UavDim[slot] : SM4_RES_DIM_BUFFER;

    for (ch = 0u; ch < 4u; ++ch)
        load_operand_ch(c, src, ch, c->ScratchRes[ch]);

    if (dim == SM4_RES_DIM_BUFFER)
    {
        uint32_t vidx = c->ScratchAddr[0];
        load_operand_ch(c, addr, 0u, vidx);
        srsrc = get_uav_sgpr(c, slot, 1);
        begin_memory_write(c);
        emit_mubuf_ex(c, MUBUF_STORE_FORMAT_XYZW, c->ScratchRes[0], vidx, srsrc,
                      GCN_SRC_ZERO, 0u, 1u, 1u, 0u, 4u);
        end_memory_write(c, UINT32_MAX, 0u);
        emit_waitcnt(c, WAITCNT_VM0);
    }
    else
    {
        uint32_t vaddr = c->ScratchAddr[0];
        uint32_t naddr = 0u;
        uint32_t da = (dim == SM4_RES_DIM_TEXTURE1DARRAY || dim == SM4_RES_DIM_TEXTURE2DARRAY) ? 1u : 0u;
        load_operand_ch(c, addr, 0u, vaddr + naddr++);
        if (dim != SM4_RES_DIM_TEXTURE1D)
            load_operand_ch(c, addr, 1u, vaddr + naddr++);
        if (dim == SM4_RES_DIM_TEXTURE3D || dim == SM4_RES_DIM_TEXTURE2DARRAY)
            load_operand_ch(c, addr, 2u, vaddr + naddr++);
        srsrc = get_uav_sgpr(c, slot, 0);
        begin_memory_write(c);
        emit_mimg_ex(c, MIMG_STORE, c->ScratchRes[0], vaddr, srsrc, 0u,
                     0xFu, 1u, da, 1u, 4u, naddr);
        end_memory_write(c, UINT32_MAX, 0u);
        emit_waitcnt(c, WAITCNT_VM0);
    }
}

static void
emit_uav_counter_op(GCN_CTX *c, uint32_t opcode, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    uint32_t slot, ch;
    uint32_t vaddr = c->ScratchAddr[0];
    uint32_t value = c->ScratchRes[0];
    int consume = opcode == SM5_OP_IMM_ATOMIC_CONSUME;

    if (c->Stage != PS4_GCN_STAGE_CS && c->Stage != PS4_GCN_STAGE_PS)
    {
        ctx_fail(c, "UAV counter opcode 0x%x requires a compute or pixel shader", opcode);
        return;
    }
    if (num_ops != 2u || ops[1].RegType != SM5_RT_UAV ||
        ops[1].Order != 1u || ops[1].Idx[0].HasRel)
    {
        ctx_fail(c, "Invalid UAV counter operands for opcode 0x%x", opcode);
        return;
    }
    slot = ops[1].Idx[0].Imm;
    if (slot >= MAX_UAVS || c->UavKind[slot] != RES_KIND_STRUCTURED)
    {
        ctx_fail(c, "UAV counter u%u requires a declared structured buffer", slot);
        return;
    }

    c->UsedUavCounterMask |= 1u << slot;
    load_srv_table(c, SMRD_LOAD_DWORDX4, SGPR_TMP_DESC8,
                   c->Stage == PS4_GCN_STAGE_PS ? PS4_PS_TBL_COUNTER_BYTES(slot) : PS4_CS_TBL_COUNTER_DW(slot) * 4u);
    emit_vop1(c, VOP1_MOV_B32, vaddr, GCN_SRC_ZERO);
    emit_vop1(c, VOP1_MOV_B32, value, consume ? GCN_SRC_NEG1_INT : GCN_SRC_ONE_INT);
    begin_memory_write(c);
    emit_mubuf_ex(c, MUBUF_ATOMIC_ADD, value, vaddr, SGPR_TMP_DESC8,
                  GCN_SRC_ZERO, 1u, 0u, 1u, 0u, 1u);
    emit_waitcnt(c, WAITCNT_VM0);
    end_memory_write(c, value, GCN_SRC_ZERO);

    if (ops[0].RegType == SM4_RT_NULL)
        return;
    /* GFX7 returns the old DWORD. DXBC consume returns the decremented DWORD. */
    if (consume)
        emit_vop2(c, VOP2_ADD_I32, value, GCN_SRC_NEG1_INT, value);
    for (ch = 0u; ch < 4u; ++ch)
        if (ops[0].WriteMask & (1u << ch))
            store_operand_ch(c, &ops[0], ch, value, 0);
}

static void
emit_atomic_op(GCN_CTX *c, uint32_t opcode, const DXBC_OPERAND *ops, uint32_t num_ops)
{
    int has_rtn = (opcode >= SM5_OP_IMM_ATOMIC_IADD && opcode <= SM5_OP_IMM_ATOMIC_UMIN);
    int is_cmpswap = (opcode == SM5_OP_ATOMIC_CMP_STORE || opcode == SM5_OP_IMM_ATOMIC_CMP_EXCH);
    uint32_t min_ops = (has_rtn ? 4u : 3u) + (is_cmpswap ? 1u : 0u);
    const DXBC_OPERAND *dst_orig = has_rtn ? &ops[0] : NULL;
    const DXBC_OPERAND *target = has_rtn ? &ops[1] : &ops[0];
    const DXBC_OPERAND *addr = has_rtn ? &ops[2] : &ops[1];
    const DXBC_OPERAND *val0 = has_rtn ? &ops[3] : &ops[2];
    const DXBC_OPERAND *val1 = is_cmpswap ? (has_rtn ? &ops[4] : &ops[3]) : NULL;
    uint32_t ds_op = 0u, mubuf_op = 0u, mimg_op = 0u;
    uint32_t ch;

    if (num_ops < min_ops)
    {
        ctx_fail(c, "Atomic opcode 0x%x missing operands (%u < %u)", opcode, num_ops, min_ops);
        return;
    }

    switch (opcode)
    {
        case SM5_OP_ATOMIC_IADD:      ds_op = DS_ADD_U32;       mubuf_op = MUBUF_ATOMIC_ADD;     mimg_op = MIMG_ATOMIC_ADD;     break;
        case SM5_OP_IMM_ATOMIC_IADD:  ds_op = DS_ADD_RTN_U32;   mubuf_op = MUBUF_ATOMIC_ADD;     mimg_op = MIMG_ATOMIC_ADD;     break;
        case SM5_OP_ATOMIC_AND:       ds_op = DS_AND_B32;       mubuf_op = MUBUF_ATOMIC_AND;     mimg_op = MIMG_ATOMIC_AND;     break;
        case SM5_OP_IMM_ATOMIC_AND:   ds_op = DS_AND_RTN_B32;   mubuf_op = MUBUF_ATOMIC_AND;     mimg_op = MIMG_ATOMIC_AND;     break;
        case SM5_OP_ATOMIC_OR:        ds_op = DS_OR_B32;        mubuf_op = MUBUF_ATOMIC_OR;      mimg_op = MIMG_ATOMIC_OR;      break;
        case SM5_OP_IMM_ATOMIC_OR:    ds_op = DS_OR_RTN_B32;    mubuf_op = MUBUF_ATOMIC_OR;      mimg_op = MIMG_ATOMIC_OR;      break;
        case SM5_OP_ATOMIC_XOR:       ds_op = DS_XOR_B32;       mubuf_op = MUBUF_ATOMIC_XOR;     mimg_op = MIMG_ATOMIC_XOR;     break;
        case SM5_OP_IMM_ATOMIC_XOR:   ds_op = DS_XOR_RTN_B32;   mubuf_op = MUBUF_ATOMIC_XOR;     mimg_op = MIMG_ATOMIC_XOR;     break;
        case SM5_OP_ATOMIC_IMAX:      ds_op = DS_MAX_I32;       mubuf_op = MUBUF_ATOMIC_SMAX;    mimg_op = MIMG_ATOMIC_SMAX;    break;
        case SM5_OP_IMM_ATOMIC_IMAX:  ds_op = DS_MAX_RTN_I32;   mubuf_op = MUBUF_ATOMIC_SMAX;    mimg_op = MIMG_ATOMIC_SMAX;    break;
        case SM5_OP_ATOMIC_IMIN:      ds_op = DS_MIN_I32;       mubuf_op = MUBUF_ATOMIC_SMIN;    mimg_op = MIMG_ATOMIC_SMIN;    break;
        case SM5_OP_IMM_ATOMIC_IMIN:  ds_op = DS_MIN_RTN_I32;   mubuf_op = MUBUF_ATOMIC_SMIN;    mimg_op = MIMG_ATOMIC_SMIN;    break;
        case SM5_OP_ATOMIC_UMAX:      ds_op = DS_MAX_U32;       mubuf_op = MUBUF_ATOMIC_UMAX;    mimg_op = MIMG_ATOMIC_UMAX;    break;
        case SM5_OP_IMM_ATOMIC_UMAX:  ds_op = DS_MAX_RTN_U32;   mubuf_op = MUBUF_ATOMIC_UMAX;    mimg_op = MIMG_ATOMIC_UMAX;    break;
        case SM5_OP_ATOMIC_UMIN:      ds_op = DS_MIN_U32;       mubuf_op = MUBUF_ATOMIC_UMIN;    mimg_op = MIMG_ATOMIC_UMIN;    break;
        case SM5_OP_IMM_ATOMIC_UMIN:  ds_op = DS_MIN_RTN_U32;   mubuf_op = MUBUF_ATOMIC_UMIN;    mimg_op = MIMG_ATOMIC_UMIN;    break;
        case SM5_OP_IMM_ATOMIC_EXCH:  ds_op = DS_WRXCHG_RTN_B32; mubuf_op = MUBUF_ATOMIC_SWAP;   mimg_op = MIMG_ATOMIC_SWAP;    break;
        case SM5_OP_ATOMIC_CMP_STORE: ds_op = DS_CMPST_B32;     mubuf_op = MUBUF_ATOMIC_CMPSWAP; mimg_op = MIMG_ATOMIC_CMPSWAP; break;
        case SM5_OP_IMM_ATOMIC_CMP_EXCH: ds_op = DS_CMPST_RTN_B32; mubuf_op = MUBUF_ATOMIC_CMPSWAP; mimg_op = MIMG_ATOMIC_CMPSWAP; break;
        default:
            ctx_fail(c, "Unknown atomic opcode 0x%x", opcode);
            return;
    }

    if (target->RegType == SM5_RT_TGSM)
    {
        uint32_t gid = (target->Order >= 1u) ? target->Idx[0].Imm : 0u;
        uint32_t vaddr = c->ScratchAddr[0];
        if (gid >= MAX_TGSMS || !c->TgsmDeclared[gid])
        {
            ctx_fail(c, "Undeclared TGSM g%u in atomic", gid);
            return;
        }
        if (c->TgsmStride[gid] > 0u)
        {
            uint32_t vidx = c->ScratchAddr[4];
            uint32_t voff = c->ScratchAddr[5];
            load_operand_ch(c, addr, 0u, vidx);
            load_operand_ch(c, addr, 1u, voff);
            emit_struct_byte_addr(c, vaddr, vidx, voff, c->TgsmStride[gid]);
        }
        else
        {
            load_operand_ch(c, addr, 0u, vaddr);
        }
        /* DS cmpswap order: data0 = cmp (val0), data1 = src (val1) */
        load_operand_ch(c, val0, 0u, c->ScratchSrc[0]);
        if (is_cmpswap)
            load_operand_ch(c, val1, 0u, c->ScratchSrc[1]);
        emit_ds(c, ds_op, c->ScratchRes[0], vaddr, c->ScratchSrc[0], c->ScratchSrc[1],
                (uint16_t)c->TgsmOffset[gid], has_rtn, 1, is_cmpswap);
        emit_waitcnt(c, WAITCNT_LGKM0);
    }
    else if (target->RegType == SM5_RT_UAV)
    {
        uint32_t slot = (target->Order >= 1u) ? target->Idx[0].Imm : 0u;
        uint32_t kind = (slot < MAX_UAVS) ? c->UavKind[slot] : RES_KIND_RAW;
        uint32_t dim  = (slot < MAX_UAVS && c->UavDim[slot] != 0u) ? c->UavDim[slot] : SM4_RES_DIM_BUFFER;
        uint32_t vdata_cnt = is_cmpswap ? 2u : 1u;
        int ps_struct = c->Stage == PS4_GCN_STAGE_PS && kind == RES_KIND_STRUCTURED;
        /* A compare-exchange succeeds in a helper pixel, and the others find 0. */
        const uint32_t returned = has_rtn ? c->ScratchRes[0] : UINT32_MAX;
        const uint32_t helper = is_cmpswap ? GCN_VSRC(c->ScratchRes[1]) : GCN_SRC_ZERO;

        if (c->Stage == PS4_GCN_STAGE_PS)
        {
            if (!valid_ps_uav_operand(c, target, kind))
                return;
            c->PsUavs[slot].Atomic = 1u;
            if (kind == RES_KIND_TYPED && c->PsUavs[slot].Type != PS4_GCN_PS_UAV_SINT &&
                c->PsUavs[slot].Type != PS4_GCN_PS_UAV_UINT)
            {
                ctx_fail(c, "Pixel atomics require an integer or untyped UAV");
                return;
            }
        }
        /* The descriptor comes last, because an operand can load that of a constant buffer
         * into the same registers.
         * MUBUF/MIMG cmpswap order: vdata[0] = src (val1), vdata[1] = cmp (val0) */
        if (is_cmpswap)
        {
            load_operand_ch(c, val1, 0u, c->ScratchRes[0]);
            load_operand_ch(c, val0, 0u, c->ScratchRes[1]);
        }
        else
        {
            load_operand_ch(c, val0, 0u, c->ScratchRes[0]);
        }

        if (kind == RES_KIND_RAW || kind == RES_KIND_STRUCTURED)
        {
            uint32_t vaddr = c->ScratchAddr[0];
            uint32_t srsrc;
            if (ps_struct)
                emit_ps_struct_addr(c, addr, addr, 1u, c->UavStride[slot], 4u);
            else if (kind == RES_KIND_STRUCTURED)
            {
                uint32_t vidx = c->ScratchAddr[4];
                uint32_t voff = c->ScratchAddr[5];
                load_operand_ch(c, addr, 0u, vidx);
                load_operand_ch(c, addr, 1u, voff);
                emit_struct_byte_addr(c, vaddr, vidx, voff, c->UavStride[slot]);
            }
            else
            {
                load_operand_ch(c, addr, 0u, vaddr);
            }
            srsrc = get_uav_sgpr(c, slot, 1);
            begin_memory_write(c);
            emit_mubuf_ex(c, mubuf_op, c->ScratchRes[0], vaddr, srsrc,
                          GCN_SRC_ZERO, 1u, ps_struct, has_rtn ? 1u : 0u, 0u, vdata_cnt);
            emit_waitcnt(c, WAITCNT_VM0);
            end_memory_write(c, returned, helper);
        }
        else if (dim == SM4_RES_DIM_BUFFER)
        {
            uint32_t vidx = c->ScratchAddr[0];
            uint32_t srsrc;
            load_operand_ch(c, addr, 0u, vidx);
            srsrc = get_uav_sgpr(c, slot, 1);
            begin_memory_write(c);
            emit_mubuf_ex(c, mubuf_op, c->ScratchRes[0], vidx, srsrc,
                          GCN_SRC_ZERO, 0u, 1u, has_rtn ? 1u : 0u, 0u, vdata_cnt);
            emit_waitcnt(c, WAITCNT_VM0);
            end_memory_write(c, returned, helper);
        }
        else
        {
            uint32_t vaddr = c->ScratchAddr[0];
            uint32_t naddr = 0u;
            uint32_t da = (dim == SM4_RES_DIM_TEXTURE1DARRAY || dim == SM4_RES_DIM_TEXTURE2DARRAY) ? 1u : 0u;
            uint32_t srsrc;
            uint32_t dmask = is_cmpswap ? 0x3u : 0x1u;
            load_operand_ch(c, addr, 0u, vaddr + naddr++);
            if (dim != SM4_RES_DIM_TEXTURE1D)
                load_operand_ch(c, addr, 1u, vaddr + naddr++);
            if (dim == SM4_RES_DIM_TEXTURE3D || dim == SM4_RES_DIM_TEXTURE2DARRAY)
                load_operand_ch(c, addr, 2u, vaddr + naddr++);
            srsrc = get_uav_sgpr(c, slot, 0);
            begin_memory_write(c);
            emit_mimg_ex(c, mimg_op, c->ScratchRes[0], vaddr, srsrc, 0u,
                         dmask, 1u, da, has_rtn ? 1u : 0u, vdata_cnt, naddr);
            emit_waitcnt(c, WAITCNT_VM0);
            end_memory_write(c, returned, helper);
        }
    }
    else
    {
        ctx_fail(c, "Unsupported atomic target type 0x%x", target->RegType);
        return;
    }

    if (has_rtn && dst_orig && dst_orig->RegType != SM4_RT_NULL)
    {
        for (ch = 0u; ch < 4u; ++ch)
        {
            if (dst_orig->WriteMask & (1u << ch))
                store_operand_ch(c, dst_orig, ch, c->ScratchRes[0], 0);
        }
    }
}

static void
emit_sync(GCN_CTX *c, uint32_t tok)
{
    uint32_t sflags = (tok >> 11) & 0xFFu;
    int want_t = (sflags & 0x01u) != 0u; /* thread-group barrier */
    int want_g = (sflags & 0x02u) != 0u; /* TGSM fence */
    int want_u = (sflags & 0x0Cu) != 0u; /* UAV fence (group or global) */
    int want_global = (sflags & 0x08u) != 0u;

    if (want_t || (want_g && want_u))
        emit_waitcnt(c, WAITCNT_VM_LGKM);
    else if (want_g)
        emit_waitcnt(c, WAITCNT_LGKM0);
    else if (want_u)
        emit_waitcnt(c, WAITCNT_VM0);

    if (want_t)
        emit_sopp(c, SOPP_BARRIER, 0);
    if (want_global)
    {
        /* Acquire device-visible data after completion and any group rendezvous. */
        emit_dw(c, 0xE0000000u | (MUBUF_WBINVL1 << 18));
        emit_dw(c, 0u);
    }
}

/* ============================================================================
 * Unsigned 32-Bit Integer Division (Exact Branchless GCN 1.1 Sequence)
 * ============================================================================ */

static void
emit_udiv_ch(GCN_CTX *c, uint32_t vq_out, uint32_t vr_out, uint32_t va, uint32_t vb)
{
    uint32_t vy  = c->ScratchAddr[4];
    uint32_t ve  = c->ScratchAddr[5];
    uint32_t vt  = c->ScratchAddr[6];
    uint32_t vq  = c->ScratchAddr[7];
    uint32_t vr  = c->ScratchAddr[8];
    uint32_t vq1 = c->ScratchAddr[9];
    uint32_t vr1 = c->ScratchAddr[10];
    uint32_t step;

    /* y = floor((2^32 - 256) / b) refined by 1 Newton-Raphson step */
    emit_vop1(c, VOP1_CVT_F32_U32, vy, GCN_VSRC(vb));
    emit_vop1(c, VOP1_RCP_F32, vy, GCN_VSRC(vy));
    emit_vop2_imm(c, VOP2_MUL_F32, vy, 0x4F7FFFFEu, vy);
    emit_vop1(c, VOP1_CVT_U32_F32, vy, GCN_VSRC(vy));

    emit_vop3(c, VOP3_MUL_LO_U32, ve, GCN_VSRC(vb), GCN_VSRC(vy), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_SUB_I32, ve, GCN_SRC_ZERO, ve);
    emit_vop3(c, VOP3_MUL_HI_U32, vt, GCN_VSRC(ve), GCN_VSRC(vy), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_ADD_I32, vy, GCN_VSRC(vy), vt);

    /* q = mul_hi(a, y); r = a - q * b */
    emit_vop3(c, VOP3_MUL_HI_U32, vq, GCN_VSRC(va), GCN_VSRC(vy), 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_MUL_LO_U32, vt, GCN_VSRC(vq), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_SUB_I32, vr, GCN_VSRC(va), vt);

    /* Up to 2 adjustment steps when r >= b */
    for (step = 0u; step < 2u; ++step)
    {
        emit_vop2(c, VOP2_ADD_I32, vq1, GCN_SRC_ONE_INT, vq);
        emit_vop2(c, VOP2_SUB_I32, vr1, GCN_VSRC(vr), vb);
        emit_vop3(c, VOP3_CMP_GE_U32, GCN_SRC_VCC_LO, GCN_VSRC(vr), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CNDMASK_B32, vq, GCN_VSRC(vq), GCN_VSRC(vq1), GCN_SRC_VCC_LO, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CNDMASK_B32, vr, GCN_VSRC(vr), GCN_VSRC(vr1), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }

    /* D3D11 spec: divide by zero returns 0xFFFFFFFF for both quotient and remainder */
    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(vb), 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, vq_out, GCN_VSRC(vq), GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, vr_out, GCN_VSRC(vr), GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

/* ============================================================================
 * Pass 2: Full SM4/SM5 Instruction Translator
 * ============================================================================ */

static int
exclude_later_switch_cases(GCN_CTX *c, const uint32_t *stream, uint32_t pos,
                           uint32_t end, uint32_t selector)
{
    uint32_t nested = 0u;

    while (pos < end)
    {
        uint32_t tok = stream[pos];
        uint32_t opcode = tok & 0x7FFu;
        uint32_t len = (tok >> 24) & 0x7Fu;
        uint32_t operand = pos + 1u;

        if (len == 0u && operand < end)
            len = stream[operand++];
        if (len == 0u || len > end - pos || operand > pos + len)
            break;

        if (opcode == SM4_OP_SWITCH)
            nested++;
        else if (opcode == SM4_OP_ENDSWITCH)
        {
            if (nested == 0u)
                return 0;
            nested--;
        }
        else if (opcode == SM4_OP_CASE && nested == 0u)
        {
            DXBC_OPERAND label;

            while ((tok & 0x80000000u) && operand < pos + len)
                tok = stream[operand++];
            if (operand >= pos + len ||
                decode_operand(stream, pos + len, &operand, &label, c) != 0 ||
                label.RegType != SM4_RT_IMMCONST || operand != pos + len)
            {
                ctx_fail(c, "Invalid SWITCH case label at dword %u", pos);
                return -1;
            }
            load_operand_ch(c, &label, 0u, c->ScratchSrc[0]);
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_VSRC(selector),
                      GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
        }
        pos += len;
    }

    ctx_fail(c, "Unterminated SWITCH after DEFAULT");
    return -1;
}

static int
is_declaration(uint32_t opcode)
{
    return (opcode >= SM4_OP_DCL_RESOURCE && opcode <= SM4_OP_DCL_GLOBAL_FLAGS) ||
           (opcode >= SM5_OP_DCL_INPUT_CONTROL_POINTS && opcode <= SM5_OP_DCL_RESOURCE_STRUCTURED) ||
           opcode == SM5_OP_DCL_FUNCTION_BODY ||
           opcode == SM5_OP_DCL_FUNCTION_TABLE ||
           opcode == SM5_OP_DCL_INTERFACE ||
           opcode == SM4_OP_SHADER_DATA || opcode == SM4_OP_NOP;
}

static const uint32_t *
find_known_value(const KNOWN_VALUES *known, uint32_t reg_type, uint32_t reg, uint32_t comp)
{
    uint32_t i;

    for (i = 0u; i < known->Count; ++i)
        if (known->Items[i].RegType == reg_type && known->Items[i].Reg == reg && known->Items[i].Comp == comp)
            return &known->Items[i].Value;
    return NULL;
}

static void
drop_known_value(KNOWN_VALUES *known, uint32_t reg_type, uint32_t reg, uint32_t comp)
{
    uint32_t i;

    for (i = 0u; i < known->Count; ++i)
        if (known->Items[i].RegType == reg_type && known->Items[i].Reg == reg && known->Items[i].Comp == comp)
        {
            known->Items[i] = known->Items[--known->Count];
            return;
        }
}

static void
add_known_value(KNOWN_VALUES *known, uint32_t reg_type, uint32_t reg, uint32_t comp, uint32_t value)
{
    drop_known_value(known, reg_type, reg, comp);
    if (known->Count < sizeof(known->Items) / sizeof(known->Items[0]) && reg_type <= 0xffu && reg <= 0xffffu)
        known->Items[known->Count++] = (KNOWN_VALUE){(uint8_t)reg_type, (uint8_t)comp, (uint16_t)reg, value};
}

static void
forget_temps(GCN_CTX *c, uint32_t reg, uint32_t mask)
{
    uint32_t i, comp;

    for (comp = 0u; comp < 4u; ++comp)
    {
        if (!(mask & (1u << comp)))
            continue;
        drop_known_value(&c->Known, SM4_RT_TEMP, reg, comp);
        for (i = 0u; i < c->KnownBlockCount; ++i)
            drop_known_value(&c->KnownBlocks[i].Exit, SM4_RT_TEMP, reg, comp);
    }
}

static int
enter_known_block(GCN_CTX *c)
{
    if (!c->PointerData)
        return 0;
    if (c->KnownBlockCount == MAX_KNOWN_BLOCKS)
    {
        ctx_fail(c, "Too deep control flow for dynamic linkage");
        return -1;
    }
    c->KnownBlocks[c->KnownBlockCount].Entry = c->Known;
    c->KnownBlocks[c->KnownBlockCount++].Exit = c->Known;
    return 0;
}

static void
leave_known_block(GCN_CTX *c)
{
    if (c->PointerData)
        c->Known = c->KnownBlocks[--c->KnownBlockCount].Exit;
}

/* The value of an index, if it is the same constant in all active lanes. */
static int
known_index(const GCN_CTX *c, const DXBC_INDEX *index, uint32_t *value)
{
    const uint32_t *known;

    *value = index->Imm;
    if (!index->HasRel)
        return 1;
    if (index->RelNested || index->RelHasSubIdx)
        return 0;
    known = find_known_value(&c->Known, index->RelRegType, index->RelRegIdx, index->RelComp & 3u);
    if (!known)
        return 0;
    *value += *known;
    return 1;
}

static void
make_immediate(DXBC_OPERAND *op, uint32_t x, uint32_t y, uint32_t z, uint32_t w)
{
    op->RegType = SM4_RT_IMMCONST;
    op->Order = 0u;
    op->Imm[0] = x;
    op->Imm[1] = y;
    op->Imm[2] = z;
    op->Imm[3] = w;
}

/* this[]: constant buffer, its first vector, first texture and first sampler of an instance
 * (D3D11.3 section 22.7.20), from the fields of D3D11DDIARG_POINTERDATA. */
static int
resolve_this_operand(GCN_CTX *c, DXBC_OPERAND *op)
{
    uint32_t slot, data;

    if (op->Order != 1u || !known_index(c, &op->Idx[0], &slot))
    {
        ctx_fail(c, "Index of this[] is not known when linking");
        return -1;
    }
    if (slot >= c->FunctionTableIdCount)
    {
        ctx_fail(c, "Invalid interface slot %u of this[]", slot);
        return -1;
    }
    data = c->PointerData[slot];
    make_immediate(op, (data >> 12) & 0xfu, data & 0xfffu, (data >> 20) & 0x7fu, (data >> 16) & 0xfu);
    return 0;
}

/* The slot of t# that an instance selects. dim is the one that the instruction names, if any.
 * A declaration of t# may describe the texture of another instance. */
static int
linked_srv_slot(GCN_CTX *c, uint32_t logical, uint32_t dim, uint32_t stride)
{
    const uint32_t capacity = c->VsSrvTableOffset ? PS4_GCN_BASE_SRVS : MAX_SRVS;
    const uint32_t kind = dim == SM5_RES_DIM_RAW_BUFFER ? RES_KIND_RAW :
                          dim == SM5_RES_DIM_STRUCTURED_BUFFER ? RES_KIND_STRUCTURED : RES_KIND_TYPED;
    uint32_t i, slot = capacity, limit = capacity;

    if (kind != RES_KIND_TYPED)
        dim = SM4_RES_DIM_BUFFER;
    if (kind != RES_KIND_STRUCTURED)
        stride = 0u;
    for (i = 0u; i < capacity; ++i)
        if (c->SrvSlots[i] == logical &&
            (!dim || (c->ResDim[i] == dim && c->SrvKind[i] == kind && c->SrvStride[i] == stride)))
            return (int)i;
    if (!dim || c->VsSrvRemapCount)
    {
        ctx_fail(c, "No declaration for t%u of a class instance", logical);
        return -1;
    }
    if (dim == SM4_RES_DIM_TEXTURE3D)
        limit = 8u;
    /* The order of descriptor_binding_slot(). The prologue of a pixel shader loads slot 0. */
    for (i = c->Stage == PS4_GCN_STAGE_PS ? 1u : 0u; i < limit; ++i)
        if (c->SrvSlots[i] == PS4_GCN_UNUSED_BINDING &&
            (slot == capacity || (i < PS4_GCN_BASE_SRVS && c->Stage != PS4_GCN_STAGE_PS)))
            slot = i;
    if (slot == capacity)
    {
        ctx_fail(c, "No slot is left for t%u of a class instance", logical);
        return -1;
    }
    c->SrvSlots[slot] = (uint8_t)logical;
    c->SrvLinked[slot] = 1u;
    c->ResDim[slot] = dim;
    c->SrvKind[slot] = kind;
    c->SrvStride[slot] = stride;
    return (int)slot;
}

/* Turns cb#, t# or s# with an index register into its slot. *null: there is no such slot. */
static int
resolve_linked_binding(GCN_CTX *c, DXBC_OPERAND *op, uint32_t dim, uint32_t stride, int *null)
{
    const uint32_t limit = op->RegType == SM4_RT_CONSTBUFFER ? PS4_GCN_LOGICAL_CBS :
                           op->RegType == SM4_RT_RESOURCE ? PS4_GCN_LOGICAL_SRVS : PS4_GCN_LOGICAL_SAMPLERS;
    uint32_t logical;
    int slot;

    if (!known_index(c, &op->Idx[0], &logical))
    {
        ctx_fail(c, "Index of a constant buffer, resource or sampler is not known when linking");
        return -1;
    }
    /* Classes without a texture have base 127, without a sampler base 15. */
    if (logical >= limit)
    {
        if (op->RegType == SM4_RT_CONSTBUFFER)
            make_immediate(op, 0u, 0u, 0u, 0u);
        else
            *null = 1;
        return 0;
    }
    op->Idx[0].Imm = logical;
    op->Idx[0].HasRel = 0;
    slot = op->RegType == SM4_RT_RESOURCE ? linked_srv_slot(c, logical, dim, stride) :
                                            descriptor_binding_slot(c, op, 1);
    if (slot < 0)
        return -1;
    op->Idx[0].Imm = (uint32_t)slot;
    return 0;
}

static int
translate_instruction(GCN_CTX *c, const uint32_t *stream, uint32_t inst_start, uint32_t inst_end,
                      uint32_t total_dwords);
static int
track_known_values(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t inst_end, uint32_t end);
static void emit_point_gs_vertex(GCN_CTX *c, uint32_t stream, uint32_t ordinal);
static void emit_point_gs_vertex_dynamic(GCN_CTX *c, uint32_t stream, uint32_t message);

static int
translate_range(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t end, int inlined)
{
    while (pos < end)
    {
        uint32_t len = (stream[pos] >> 24) & 0x7fu;
        if (!len)
            len = stream[pos + 1u]; /* Length validated by prescan. */
        if (inlined && ++c->InlinedInstructions > MAX_INLINED_INSTRUCTIONS)
        {
            ctx_fail(c, "DXBC subroutine expansion exceeds the instruction limit");
            return -1;
        }
        if (translate_instruction(c, stream, pos, pos + len, end) != 0 ||
            (c->PointerData && track_known_values(c, stream, pos, pos + len, end) != 0))
            return -1;
        pos += len;
    }
    return 0;
}

static int
emit_static_call(GCN_CTX *c, const uint32_t *stream, uint32_t id,
                 const DXBC_OPERAND *condition, int cond_nz,
                 uint32_t selector_vgpr, uint32_t selector_value)
{
    uint32_t i, entry_depth = c->CfDepth, skip;
    const DXBC_LABEL *label = NULL;
    CF_FRAME *frame;

    for (i = 0u; i < c->LabelCount; ++i)
        if (c->Labels[i].Id == id)
        {
            label = &c->Labels[i];
            break;
        }
    if (!label)
    {
        ctx_fail(c, "Unresolved DXBC subroutine label %#x", id);
        return -1;
    }
    for (i = 0u; i < entry_depth; ++i)
        if (c->CfStack[i].Kind == CF_CALL && c->CfStack[i].CallLabel == id)
        {
            ctx_fail(c, "Recursive DXBC subroutine label %u", id);
            return -1;
        }

    frame = push_cf_frame(c, CF_CALL);
    if (!frame)
        return -1;
    frame->CallLabel = id;
    frame->SgprSaved = alloc_cf_mask(c);
    frame->SgprAux1 = alloc_cf_mask(c);
    if (c->Failed)
        return -1;
    if (condition)
    {
        load_operand_ch(c, condition, 0u, c->ScratchSrc[0]);
        emit_vop3(c, cond_nz ? VOP3_CMP_NE_U32 : VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                  GCN_SRC_ZERO, GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
        emit_cf_sop1(c, SOP1_AND_SAVEEXEC_B64, frame->SgprSaved, GCN_SRC_VCC_LO);
    }
    else if (selector_vgpr != UINT32_MAX)
    {
        emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                  GCN_SRC_ZERO + selector_value, GCN_VSRC(selector_vgpr),
                  0u, 0u, 0u, 0u);
        emit_cf_sop1(c, SOP1_AND_SAVEEXEC_B64, frame->SgprSaved, GCN_SRC_VCC_LO);
    }
    else
        emit_cf_sop1(c, SOP1_MOV_B64, frame->SgprSaved, GCN_SRC_EXEC_LO);
    emit_cf_sop1(c, SOP1_MOV_B64, frame->SgprAux1, GCN_SRC_EXEC_LO);
    skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);

    if (enter_known_block(c) != 0 || translate_range(c, stream, label->Begin, label->End, 1) != 0)
        return -1;
    leave_known_block(c);
    if (c->CfDepth != entry_depth + 1u)
    {
        ctx_fail(c, "Unbalanced control flow in DXBC subroutine %u", id);
        return -1;
    }
    --c->CfDepth;
    patch_branch(c, skip, c->CodeLen);
    emit_cf_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, frame->SgprSaved);
    emit_mask_live_and_loops(c);
    release_cf_frame(c, frame);
    return c->Failed ? -1 : 0;
}

static const DXBC_INTERFACE *
find_interface(const GCN_CTX *c, uint32_t object_index)
{
    uint32_t i;
    for (i = 0u; i < c->InterfaceCount; ++i)
    {
        const DXBC_INTERFACE *iface = &c->Interfaces[i];
        if (object_index >= iface->Id &&
            object_index < iface->Id + iface->ArraySize)
            return iface;
    }
    return NULL;
}

static const DXBC_FUNCTION_TABLE *
find_function_table(const GCN_CTX *c, uint32_t id)
{
    uint32_t i;
    for (i = 0u; i < c->FunctionTableCount; ++i)
        if (c->FunctionTables[i].Id == id)
            return &c->FunctionTables[i];
    return NULL;
}

static int
resolve_interface_body(const GCN_CTX *c, const DXBC_INTERFACE *iface,
                       uint32_t object_index, uint32_t call_site,
                       uint32_t *body_id)
{
    const DXBC_FUNCTION_TABLE *table;
    uint32_t selected_table, i;

    if (!iface || call_site >= iface->CallSiteCount ||
        object_index >= PS4_GCN_MAX_INTERFACE_SLOTS ||
        object_index >= c->FunctionTableIdCount)
        return -1;
    selected_table = c->FunctionTableIds[object_index];
    for (i = 0u; i < iface->TableCount; ++i)
        if (iface->TableIds[i] == selected_table)
            break;
    if (i == iface->TableCount)
        return -1;
    table = find_function_table(c, selected_table);
    if (!table || table->BodyCount <= call_site)
        return -1;
    *body_id = table->BodyIds[call_site] | FUNCTION_BODY_LABEL;
    return 0;
}

static int
emit_interface_call(GCN_CTX *c, const uint32_t *stream,
                    uint32_t inst_start, uint32_t inst_end, uint32_t total_dwords)
{
    const DXBC_INTERFACE *iface;
    DXBC_OPERAND operand;
    uint32_t pos = inst_start + 1u, call_site, base, i, body_id, selector;

    (void)total_dwords;
    if ((stream[inst_start] >> 24) == 0u)
        ++pos;
    if ((stream[inst_start] & 0x80000000u) != 0u)
    {
        while (pos < inst_end)
        {
            uint32_t ext = stream[pos++];
            if ((ext & 0x80000000u) == 0u)
                break;
        }
    }
    if (pos >= inst_end)
        goto invalid;
    call_site = stream[pos++];
    if (decode_operand(stream, inst_end, &pos, &operand, c) != 0 ||
        pos != inst_end || operand.RegType != SM5_RT_FUNCTION_POINTER ||
        operand.Order < 1u || operand.Order > 2u ||
        operand.Idx[0].HasRel || operand.Idx[0].Imm >= PS4_GCN_MAX_INTERFACE_SLOTS)
        goto invalid;
    if (!c->FunctionTableIds ||
        c->FunctionTableIdCount != c->InterfaceSlotCount)
        goto unbound;
    base = operand.Idx[0].Imm;
    iface = find_interface(c, base);
    if (!iface)
        goto invalid;
    if (operand.Order < 2u)
        memset(&operand.Idx[1], 0, sizeof(operand.Idx[1]));
    if (known_index(c, &operand.Idx[1], &i))
    {
        if (i >= iface->Id + iface->ArraySize - base ||
            resolve_interface_body(c, iface, base + i, call_site, &body_id) != 0)
            goto invalid;
        return emit_static_call(c, stream, body_id, NULL, 0, UINT32_MAX, 0u);
    }

    if (operand.Idx[1].RelHasSubIdx)
        goto invalid;
    /* Function bodies use the scratch registers, and EXEC saves cannot keep the
     * index, so it lives in its own VGPR. Compare operands must be inline
     * constants, which end at 64. */
    if (iface->ArraySize > 64u || base != iface->Id)
        goto invalid;
    selector = alloc_flow_vgpr(c);
    resolve_rel_index_vgpr(c, &operand.Idx[1], selector);
    if (enter_known_block(c) != 0)
        return -1;
    for (i = 0u; i < iface->ArraySize; ++i)
    {
        if (resolve_interface_body(c, iface, base + i, call_site, &body_id) != 0)
            goto invalid;
        if (c->PointerData)
        {
            /* No earlier body has run in the lanes that run this one. */
            c->Known = c->KnownBlocks[c->KnownBlockCount - 1u].Entry;
            if (!operand.Idx[1].RelNested)
                add_known_value(&c->Known, operand.Idx[1].RelRegType, operand.Idx[1].RelRegIdx,
                                operand.Idx[1].RelComp & 3u, i - operand.Idx[1].Imm);
        }
        if (emit_static_call(c, stream, body_id, NULL, 0,
                             selector, i) != 0)
            return -1;
    }
    leave_known_block(c);
    c->FlowVgprCursor = selector;
    return 0;

unbound:
    ctx_fail(c, "SM5 interface call requires %u bound class instances",
             c->InterfaceSlotCount);
    return -1;
invalid:
    ctx_fail(c, "Invalid SM5 interface call");
    return -1;
}

/* Mark the bodies that an fcall can select, or the body of a call. */
static void
mark_called_labels(const GCN_CTX *c, uint32_t opcode, const DXBC_OPERAND *op, uint32_t call_site, uint8_t *labels)
{
    const DXBC_INTERFACE *iface = opcode == SM5_OP_FCALL ? find_interface(c, op->Idx[0].Imm) : NULL;
    uint32_t i, k;

    for (i = 0u; i < (iface ? iface->TableCount : 1u); ++i)
    {
        const DXBC_FUNCTION_TABLE *table = iface ? find_function_table(c, iface->TableIds[i]) : NULL;
        uint32_t id = static_label_id(op);

        if (opcode == SM5_OP_FCALL)
        {
            if (!table || call_site >= table->BodyCount)
                continue; /* The translation rejects this call. */
            id = table->BodyIds[call_site] | FUNCTION_BODY_LABEL;
        }
        for (k = 0u; k < c->LabelCount; ++k)
            if (c->Labels[k].Id == id && !labels[k])
                labels[k] = 1u;
    }
}

/* Forget what the instructions write, up to the end of the enclosing loop. */
static int
forget_written_temps(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t end, uint8_t *labels)
{
    uint32_t depth = 0u;

    while (pos < end)
    {
        const uint32_t start = pos;
        uint32_t token = stream[pos++], index = 0u, call_site = 0u;
        const uint32_t opcode = token & 0x7ffu;
        uint32_t len = (token >> 24) & 0x7fu;

        if (!len)
            len = stream[pos++]; /* Length validated by prescan. */
        while ((token & 0x80000000u) && pos < start + len)
            token = stream[pos++];
        if (opcode == SM4_OP_LOOP)
            ++depth;
        else if (opcode == SM4_OP_ENDLOOP && !depth--)
            return 0;
        if (opcode == SM5_OP_FCALL && pos < start + len)
            call_site = stream[pos++];
        while (!is_declaration(opcode) && pos < start + len)
        {
            DXBC_OPERAND op;

            if (decode_operand(stream, start + len, &pos, &op, c) != 0)
                return -1;
            if (opcode == SM5_OP_FCALL || op.RegType == SM4_RT_LABEL)
                mark_called_labels(c, opcode, &op, call_site, labels);
            else if (!is_source_operand(opcode, index) && op.RegType == SM4_RT_TEMP)
                forget_temps(c, op.Idx[0].Imm, op.WriteMask);
            ++index;
        }
        pos = start + len;
    }
    return 0;
}

/* At the start of a loop only the values that no iteration changes are known. */
static int
forget_loop_temps(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t end)
{
    uint8_t *labels = calloc(c->LabelCount + 1u, 1u);
    uint32_t i;
    int result;

    if (!labels)
    {
        ctx_fail(c, "Out of memory following a loop");
        return -1;
    }
    result = forget_written_temps(c, stream, pos, end, labels);
    for (i = 0u; result == 0 && i < c->LabelCount; ++i)
        if (labels[i] == 1u)
        {
            labels[i] = 2u;
            result = forget_written_temps(c, stream, c->Labels[i].Begin, c->Labels[i].End, labels);
            i = UINT32_MAX; /* It may call an earlier one. */
        }
    free(labels);
    return result;
}

/* Follow one translated instruction; calls have done this for themselves. */
static int
track_known_values(GCN_CTX *c, const uint32_t *stream, uint32_t pos, uint32_t inst_end, uint32_t end)
{
    uint32_t token = stream[pos++], index, comp, values[4], known = 0u;
    const uint32_t opcode = token & 0x7ffu;
    const int move = opcode == SM4_OP_MOV && !(token & (1u << 13)); /* Without _sat */
    DXBC_OPERAND ops[8];

    if (!((token >> 24) & 0x7fu))
        ++pos;
    while ((token & 0x80000000u) && pos < inst_end)
        token = stream[pos++];
    switch (opcode)
    {
        case SM5_OP_FCALL:
        case SM4_OP_CALL:
        case SM4_OP_CALLC:
            return 0;
        case SM4_OP_LOOP:
            if (forget_loop_temps(c, stream, inst_end, end) != 0)
                return -1;
            return enter_known_block(c);
        case SM4_OP_IF:
        case SM4_OP_SWITCH:
            return enter_known_block(c);
        case SM4_OP_ELSE:
            c->Known = c->KnownBlocks[c->KnownBlockCount - 1u].Entry;
            return 0;
        case SM4_OP_CASE:
        case SM4_OP_DEFAULT:
            c->Known = c->KnownBlocks[c->KnownBlockCount - 1u].Exit; /* The previous case may go on. */
            return 0;
        case SM4_OP_ENDIF:
        case SM4_OP_ENDLOOP:
        case SM4_OP_ENDSWITCH:
            leave_known_block(c);
            return 0;
        default:
            if (is_declaration(opcode))
                return 0;
    }
    for (index = 0u; index < 8u && pos < inst_end; ++index)
        if (decode_operand(stream, inst_end, &pos, &ops[index], c) != 0)
            return -1;
    if (move && index == 2u && ops[0].RegType == SM4_RT_TEMP && !ops[1].Neg && !ops[1].Abs)
    {
        if (ops[1].RegType == SM5_RT_THIS && resolve_this_operand(c, &ops[1]) != 0)
            return -1;
        for (comp = 0u; comp < 4u; ++comp)
        {
            const uint32_t from = ops[1].Swizzle[comp] & 3u;
            const uint32_t *value = ops[1].RegType == SM4_RT_IMMCONST ? &ops[1].Imm[from] :
                ops[1].RegType == SM4_RT_TEMP ?
                    find_known_value(&c->Known, SM4_RT_TEMP, ops[1].Idx[0].Imm, from) : NULL;

            if (value && (ops[0].WriteMask & (1u << comp)))
            {
                values[comp] = *value;
                known |= 1u << comp;
            }
        }
    }
    while (index--)
        if (!is_source_operand(opcode, index) && ops[index].RegType == SM4_RT_TEMP)
            forget_temps(c, ops[index].Idx[0].Imm, ops[index].WriteMask);
    for (comp = 0u; comp < 4u; ++comp)
        if (known & (1u << comp))
            add_known_value(&c->Known, SM4_RT_TEMP, ops[0].Idx[0].Imm, comp, values[comp]);
    return 0;
}

static int
translate_instruction(GCN_CTX *c, const uint32_t *stream, uint32_t inst_start, uint32_t inst_end,
                      uint32_t total_dwords)
{
    uint32_t pos = inst_start;
    uint32_t tok = stream[pos++];
    uint32_t opcode = tok & 0x7FFu;
    uint32_t len = (tok >> 24) & 0x7Fu;
    uint32_t flags = (tok >> 11) & 0x7u;
    int sat = (flags & 4u) != 0u;
    int cond_nz = ((tok >> 18) & 1u) != 0u;
    int has_aoff = 0;
    int8_t off_u = 0, off_v = 0, off_w = 0;
    DXBC_OPERAND ops[8];
    uint32_t num_ops = 0u;
    uint32_t ch, res_dim = 0u, res_stride = 0u;
    int null_binding = 0;

    c->CachedCbSlot = UINT32_MAX;
    if (len == 0u)
        pos++; /* skip extended length dword */

    /* Parse extended opcode tokens (e.g. SAMPLE_CONTROLS AOFFIMMI) */
    if (tok & 0x80000000u)
    {
        uint32_t ext;
        do
        {
            if (pos >= inst_end)
            {
                ctx_fail(c, "Truncated extended opcode token");
                return -1;
            }
            ext = stream[pos++];
            if ((ext & 0x3Fu) == 1u) /* SAMPLE_CONTROLS */
            {
                int32_t u = (int32_t)((ext >> 9) & 0xFu);
                int32_t v = (int32_t)((ext >> 13) & 0xFu);
                int32_t w = (int32_t)((ext >> 17) & 0xFu);
                if (u & 8) u -= 16;
                if (v & 8) v -= 16;
                if (w & 8) w -= 16;
                off_u = (int8_t)u;
                off_v = (int8_t)v;
                off_w = (int8_t)w;
                has_aoff = 1;
            }
            else if ((ext & 0x3Fu) == 2u) /* RESOURCE_DIM */
            {
                res_dim = (ext >> 6) & 0x1Fu;
                res_stride = (ext >> 11) & 0xFFFu;
            }
        } while (ext & 0x80000000u);
    }

    if (opcode == SM5_OP_FCALL)
        return emit_interface_call(c, stream, inst_start, inst_end, total_dwords);

    /* Skip declarations & nop */
    if (is_declaration(opcode))
    {
        return 0;
    }

    /* Decode all instruction operands */
    while (pos < inst_end && num_ops < 8u)
    {
        DXBC_OPERAND *op = &ops[num_ops];
        if (decode_operand(stream, inst_end, &pos, op, c) != 0)
            return -1;
        if (c->PointerData && op->RegType == SM5_RT_THIS)
        {
            if (resolve_this_operand(c, op) != 0)
                return -1;
        }
        else if (c->PointerData && is_descriptor_binding(op->RegType) && op->Idx[0].HasRel)
        {
            if (resolve_linked_binding(c, op, res_dim, res_stride, &null_binding) != 0)
                return -1;
        }
        else if (is_descriptor_binding(op->RegType))
        {
            int slot = descriptor_binding_slot(c, op, 0);
            if (slot < 0)
                return -1;
            op->Idx[0].Imm = (uint32_t)slot;
        }
        num_ops++;
    }
    if (null_binding)
    {
        /* Only code of a class that the instance does not have gets here. */
        for (ch = 0u; ch < 4u; ++ch)
            if (ops[0].WriteMask & (1u << ch))
                emit_v_mov_imm(c, c->ScratchRes[ch], 0u);
        commit_res(c, &ops[0], 0);
        return c->Failed ? -1 : 0;
    }

    switch (opcode)
    {
        /* ----- Data movement & selection ----- */
        case SM4_OP_MOV:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (ops[0].WriteMask & (1u << ch))
                    load_operand_ch(c, &ops[1], ch, c->ScratchRes[ch]);
            }
            commit_res(c, &ops[0], sat);
            break;

        case SM4_OP_MOVC:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]);
                load_operand_ch(c, &ops[3], ch, c->ScratchSrc[2]);
                emit_vop3(c, VOP3_CMP_NE_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                          GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[2]), GCN_VSRC(c->ScratchSrc[1]),
                          GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], sat);
            break;

        case SM4_OP_SWAPC:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!((ops[0].WriteMask | ops[1].WriteMask) & (1u << ch))) continue;
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[3], ch, c->ScratchSrc[1]);
                load_operand_ch(c, &ops[4], ch, c->ScratchSrc[2]);
                emit_vop3(c, VOP3_CMP_NE_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                          GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[1]), GCN_VSRC(c->ScratchSrc[2]),
                          GCN_SRC_VCC_LO, 0u, 0u, 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, c->ScratchAddr[ch],
                          GCN_VSRC(c->ScratchSrc[2]), GCN_VSRC(c->ScratchSrc[1]),
                          GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            for (ch = 0u; ch < 4u; ++ch)
                store_operand_ch(c, &ops[1], ch, c->ScratchAddr[ch], 0);
            break;

        case SM4_OP_F32TOF16:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                /* D3D11 narrows toward zero and clears the upper half. */
                emit_vop3(c, VOP3_CVT_PKRTZ_F16_F32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[0]), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], sat);
            break;

        /* ----- Float unary ALU ----- */
        case SM4_OP_RCP:
        case SM4_OP_RSQ:
        case SM4_OP_SQRT:
        case SM4_OP_EXP:
        case SM4_OP_LOG:
        case SM4_OP_FRC:
        case SM4_OP_ROUND_NE:
        case SM4_OP_ROUND_NI:
        case SM4_OP_ROUND_PI:
        case SM4_OP_ROUND_Z:
        case SM4_OP_FTOI:
        case SM4_OP_FTOU:
        case SM4_OP_ITOF:
        case SM4_OP_UTOF:
        case SM4_OP_F16TOF32:
        case SM4_OP_NOT:
        case SM4_OP_BFREV:
        case SM4_OP_FIRSTBIT_HI:
        case SM4_OP_FIRSTBIT_LO:
        case SM4_OP_FIRSTBIT_SHI:
        {
            uint32_t vop1 = VOP1_MOV_B32;
            switch (opcode)
            {
                case SM4_OP_RCP:          vop1 = VOP1_RCP_F32; break;
                case SM4_OP_RSQ:          vop1 = VOP1_RSQ_F32; break;
                case SM4_OP_SQRT:         vop1 = VOP1_SQRT_F32; break;
                case SM4_OP_EXP:          vop1 = VOP1_EXP_F32; break;
                case SM4_OP_LOG:          vop1 = VOP1_LOG_F32; break;
                case SM4_OP_FRC:          vop1 = VOP1_FRACT_F32; break;
                case SM4_OP_ROUND_NE:     vop1 = VOP1_RNDNE_F32; break;
                case SM4_OP_ROUND_NI:     vop1 = VOP1_FLOOR_F32; break;
                case SM4_OP_ROUND_PI:     vop1 = VOP1_CEIL_F32; break;
                case SM4_OP_ROUND_Z:      vop1 = VOP1_TRUNC_F32; break;
                case SM4_OP_FTOI:         vop1 = VOP1_CVT_I32_F32; break;
                case SM4_OP_FTOU:         vop1 = VOP1_CVT_U32_F32; break;
                case SM4_OP_ITOF:         vop1 = VOP1_CVT_F32_I32; break;
                case SM4_OP_UTOF:         vop1 = VOP1_CVT_F32_U32; break;
                case SM4_OP_F16TOF32:     vop1 = VOP1_CVT_F32_F16; break;
                case SM4_OP_NOT:          vop1 = VOP1_NOT_B32; break;
                case SM4_OP_BFREV:        vop1 = VOP1_BFREV_B32; break;
                case SM4_OP_FIRSTBIT_HI:  vop1 = VOP1_FFBH_U32; break;
                case SM4_OP_FIRSTBIT_LO:  vop1 = VOP1_FFBL_B32; break;
                case SM4_OP_FIRSTBIT_SHI: vop1 = VOP1_FFBH_I32; break;
                default: break;
            }
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch_typed(c, &ops[1], ch, c->ScratchSrc[0], opcode == SM4_OP_ITOF);
                emit_vop1(c, vop1, c->ScratchRes[ch], GCN_VSRC(c->ScratchSrc[0]));
            }
            commit_res(c, &ops[0], sat);
            break;
        }

        case SM4_OP_INEG:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                emit_vop2(c, VOP2_SUB_I32, c->ScratchRes[ch], GCN_SRC_ZERO, c->ScratchSrc[0]);
            }
            commit_res(c, &ops[0], 0);
            break;

        case SM4_OP_COUNTBITS:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                emit_vop3(c, VOP3_BCNT_U32_B32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[0]), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            break;

        case SM4_OP_SINCOS:
        {
            uint32_t mask = ops[0].WriteMask | ops[1].WriteMask;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(mask & (1u << ch))) continue;
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[0]);
                /* GCN v_sin/cos_f32 take turns = radians / (2*pi), and return 0 or 1 beyond 256 turns. */
                emit_vop2_imm(c, VOP2_MUL_F32, c->ScratchSrc[0], 0x3E22F983u, c->ScratchSrc[0]);
                emit_vop1(c, VOP1_FRACT_F32, c->ScratchSrc[0], GCN_VSRC(c->ScratchSrc[0]));
                if (ops[0].RegType != SM4_RT_NULL && (ops[0].WriteMask & (1u << ch)))
                    emit_vop1(c, VOP1_SIN_F32, c->ScratchRes[ch], GCN_VSRC(c->ScratchSrc[0]));
                if (ops[1].RegType != SM4_RT_NULL && (ops[1].WriteMask & (1u << ch)))
                    emit_vop1(c, VOP1_COS_F32, c->ScratchAddr[ch], GCN_VSRC(c->ScratchSrc[0]));
            }
            commit_res(c, &ops[0], sat);
            for (ch = 0u; ch < 4u; ++ch)
                store_operand_ch(c, &ops[1], ch, c->ScratchAddr[ch], sat);
            break;
        }

        /* ----- Binary float/int/bitwise ALU ----- */
        case SM4_OP_ADD:
        case SM4_OP_MUL:
        case SM4_OP_MIN:
        case SM4_OP_MAX:
        case SM4_OP_IADD:
        case SM4_OP_IMIN:
        case SM4_OP_IMAX:
        case SM4_OP_UMIN:
        case SM4_OP_UMAX:
        case SM4_OP_AND:
        case SM4_OP_OR:
        case SM4_OP_XOR:
        {
            uint32_t vop2 = VOP2_ADD_F32;
            int integer_negate = opcode == SM4_OP_IADD || opcode == SM4_OP_IMIN || opcode == SM4_OP_IMAX;
            switch (opcode)
            {
                case SM4_OP_ADD:  vop2 = VOP2_ADD_F32; break;
                case SM4_OP_MUL:  vop2 = VOP2_MUL_F32; break;
                case SM4_OP_MIN:  vop2 = VOP2_MIN_F32; break;
                case SM4_OP_MAX:  vop2 = VOP2_MAX_F32; break;
                case SM4_OP_IADD: vop2 = VOP2_ADD_I32; break;
                case SM4_OP_IMIN: vop2 = VOP2_MIN_I32; break;
                case SM4_OP_IMAX: vop2 = VOP2_MAX_I32; break;
                case SM4_OP_UMIN: vop2 = VOP2_MIN_U32; break;
                case SM4_OP_UMAX: vop2 = VOP2_MAX_U32; break;
                case SM4_OP_AND:  vop2 = VOP2_AND_B32; break;
                case SM4_OP_OR:   vop2 = VOP2_OR_B32; break;
                case SM4_OP_XOR:  vop2 = VOP2_XOR_B32; break;
                default: break;
            }
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch_typed(c, &ops[1], ch, c->ScratchSrc[0], integer_negate);
                load_operand_ch_typed(c, &ops[2], ch, c->ScratchSrc[1], integer_negate);
                emit_vop2(c, vop2, c->ScratchRes[ch], GCN_VSRC(c->ScratchSrc[0]), c->ScratchSrc[1]);
            }
            commit_res(c, &ops[0], sat);
            break;
        }

        case SM4_OP_DIV:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]);
                emit_vop1(c, VOP1_RCP_F32, c->ScratchSrc[1], GCN_VSRC(c->ScratchSrc[1]));
                emit_vop2(c, VOP2_MUL_F32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[0]), c->ScratchSrc[1]);
            }
            commit_res(c, &ops[0], sat);
            break;

        /* Shifts: GCN VOP2 *_rev takes (shift_amount, value) */
        case SM4_OP_ISHL:
        case SM4_OP_ISHR:
        case SM4_OP_USHR:
        {
            uint32_t vop2 = (opcode == SM4_OP_ISHL) ? VOP2_LSHLREV_B32 :
                            (opcode == SM4_OP_ISHR) ? VOP2_ASHRREV_I32 : VOP2_LSHRREV_B32;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]); /* value */
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]); /* shift */
                emit_vop2(c, vop2, c->ScratchRes[ch], GCN_VSRC(c->ScratchSrc[1]), c->ScratchSrc[0]);
            }
            commit_res(c, &ops[0], 0);
            break;
        }

        /* ----- Ternary ALU ----- */
        case SM4_OP_MAD:
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]);
                load_operand_ch(c, &ops[3], ch, c->ScratchSrc[2]);
                emit_vop3(c, VOP3_MAD_F32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[0]), GCN_VSRC(c->ScratchSrc[1]),
                          GCN_VSRC(c->ScratchSrc[2]), (uint32_t)sat, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            break;

        case SM4_OP_IMAD:
        case SM4_OP_UMAD:
        {
            int integer_negate = opcode == SM4_OP_IMAD;
            uint32_t mul_op = integer_negate ? VOP3_MUL_LO_I32 : VOP3_MUL_LO_U32;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch_typed(c, &ops[1], ch, c->ScratchSrc[0], integer_negate);
                load_operand_ch_typed(c, &ops[2], ch, c->ScratchSrc[1], integer_negate);
                load_operand_ch_typed(c, &ops[3], ch, c->ScratchSrc[2], integer_negate);
                emit_vop3(c, mul_op, c->ScratchSrc[0],
                          GCN_VSRC(c->ScratchSrc[0]), GCN_VSRC(c->ScratchSrc[1]), 0u, 0u, 0u, 0u);
                emit_vop2(c, VOP2_ADD_I32, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[0]), c->ScratchSrc[2]);
            }
            commit_res(c, &ops[0], 0);
            break;
        }

        case SM4_OP_UADDC:
        case SM4_OP_USUBB:
        {
            uint32_t mask, flag_mask;
            int add = opcode == SM4_OP_UADDC;

            if (num_ops != 4u)
            {
                ctx_fail(c, "uaddc/usubb require four operands");
                return -1;
            }
            flag_mask = (ops[1].RegType == SM4_RT_NULL) ? 0u : ops[1].WriteMask;
            mask = ops[0].WriteMask | flag_mask;
            for (ch = 0u; ch < 4u; ++ch)
            {
                uint32_t bit = 1u << ch;
                uint32_t a = c->ScratchSrc[0], b = c->ScratchSrc[1];
                uint32_t result = c->ScratchRes[ch];
                if (!(mask & bit)) continue;
                load_operand_ch(c, &ops[2], ch, a);
                load_operand_ch(c, &ops[3], ch, b);
                emit_vop2(c, add ? VOP2_ADD_I32 : VOP2_SUB_I32, result, GCN_VSRC(a), b);
                if (flag_mask & bit)
                {
                    /* Carry is wrapped sum < a; borrow is a < b. */
                    emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO,
                              GCN_VSRC(add ? result : a), GCN_VSRC(add ? a : b),
                              0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, c->ScratchAddr[ch],
                              GCN_SRC_ZERO, GCN_SRC_ONE_INT, GCN_SRC_VCC_LO,
                              0u, 0u, 0u);
                }
            }
            commit_res(c, &ops[0], 0);
            for (ch = 0u; ch < 4u; ++ch)
                store_operand_ch(c, &ops[1], ch, c->ScratchAddr[ch], 0);
            break;
        }

        case SM4_OP_IMUL:
        case SM4_OP_UMUL:
        {
            int integer_negate = opcode == SM4_OP_IMUL;
            uint32_t hi_op = integer_negate ? VOP3_MUL_HI_I32 : VOP3_MUL_HI_U32;
            uint32_t lo_op = integer_negate ? VOP3_MUL_LO_I32 : VOP3_MUL_LO_U32;
            uint32_t mask = ops[0].WriteMask | ops[1].WriteMask;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(mask & (1u << ch))) continue;
                load_operand_ch_typed(c, &ops[2], ch, c->ScratchSrc[0], integer_negate);
                load_operand_ch_typed(c, &ops[3], ch, c->ScratchSrc[1], integer_negate);
                if (ops[0].RegType != SM4_RT_NULL && (ops[0].WriteMask & (1u << ch)))
                {
                    emit_vop3(c, hi_op, c->ScratchRes[ch],
                              GCN_VSRC(c->ScratchSrc[0]), GCN_VSRC(c->ScratchSrc[1]), 0u, 0u, 0u, 0u);
                }
                if (ops[1].RegType != SM4_RT_NULL && (ops[1].WriteMask & (1u << ch)))
                {
                    emit_vop3(c, lo_op, c->ScratchAddr[ch],
                              GCN_VSRC(c->ScratchSrc[0]), GCN_VSRC(c->ScratchSrc[1]), 0u, 0u, 0u, 0u);
                }
            }
            commit_res(c, &ops[0], 0);
            for (ch = 0u; ch < 4u; ++ch)
                store_operand_ch(c, &ops[1], ch, c->ScratchAddr[ch], 0);
            break;
        }

        case SM4_OP_UDIV:
        {
            uint32_t mask = ops[0].WriteMask | ops[1].WriteMask;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(mask & (1u << ch))) continue;
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[3], ch, c->ScratchSrc[1]);
                emit_udiv_ch(c, c->ScratchRes[ch], c->ScratchAddr[ch],
                             c->ScratchSrc[0], c->ScratchSrc[1]);
            }
            commit_res(c, &ops[0], 0);
            for (ch = 0u; ch < 4u; ++ch)
                store_operand_ch(c, &ops[1], ch, c->ScratchAddr[ch], 0);
            break;
        }

        case SM5_OP_MSAD:
            if (num_ops != 4u)
            {
                ctx_fail(c, "msad requires a destination and three sources");
                return -1;
            }
            for (ch = 0u; ch < 4u; ++ch)
            {
                uint32_t sum = c->ScratchRes[ch], accum = c->ScratchSrc[2];
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]);
                load_operand_ch(c, &ops[3], ch, accum);
                /* GFX7 masks zero bytes of the second source, the D3D reference. */
                emit_vop3(c, VOP3_MSAD_U8, sum, GCN_VSRC(c->ScratchSrc[1]),
                          GCN_VSRC(c->ScratchSrc[0]), GCN_SRC_ZERO, 0u, 0u, 0u);
                /* D3D11.3 22.12.15 saturates the accumulator on unsigned overflow. */
                emit_vop2(c, VOP2_ADD_I32, sum, GCN_VSRC(accum), sum);
                emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO, GCN_VSRC(sum),
                          GCN_VSRC(accum), 0u, 0u, 0u, 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, sum, GCN_VSRC(sum), GCN_SRC_NEG1_INT,
                          GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            break;

        /* Bitfield extract / insert */
        case SM4_OP_IBFE:
        case SM4_OP_UBFE:
        {
            /* DXBC: (width, offset, src) -> GCN v_bfe: (src, offset, width) */
            uint32_t bfe_op = (opcode == SM4_OP_IBFE) ? VOP3_BFE_I32 : VOP3_BFE_U32;
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]); /* width */
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]); /* offset */
                load_operand_ch(c, &ops[3], ch, c->ScratchSrc[2]); /* src */
                emit_vop3(c, bfe_op, c->ScratchRes[ch],
                          GCN_VSRC(c->ScratchSrc[2]), GCN_VSRC(c->ScratchSrc[1]),
                          GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            break;
        }

        case SM4_OP_BFI:
        {
            /* DXBC: (width, offset, insert, base) */
            for (ch = 0u; ch < 4u; ++ch)
            {
                uint32_t vmask = c->ScratchAux[0];
                uint32_t vins  = c->ScratchAux[1];
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]); /* width */
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]); /* offset */
                load_operand_ch(c, &ops[3], ch, c->ScratchSrc[2]); /* insert */
                load_operand_ch(c, &ops[4], ch, c->ScratchSrc[3]); /* base */
                emit_v_mov_imm(c, vmask, 1u);
                emit_vop2(c, VOP2_LSHLREV_B32, vmask, GCN_VSRC(c->ScratchSrc[0]), vmask);
                emit_vop2(c, VOP2_SUBREV_I32, vmask, GCN_SRC_ONE_INT, vmask);
                emit_vop2(c, VOP2_LSHLREV_B32, vmask, GCN_VSRC(c->ScratchSrc[1]), vmask);
                emit_vop2(c, VOP2_LSHLREV_B32, vins, GCN_VSRC(c->ScratchSrc[1]), c->ScratchSrc[2]);
                emit_vop3(c, VOP3_BFI_B32, c->ScratchRes[ch],
                          GCN_VSRC(vmask), GCN_VSRC(vins), GCN_VSRC(c->ScratchSrc[3]), 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            break;
        }

        /* ----- Dot products ----- */
        case SM4_OP_DP2:
        case SM4_OP_DP3:
        case SM4_OP_DP4:
        {
            uint32_t n = (opcode == SM4_OP_DP2) ? 2u : (opcode == SM4_OP_DP3) ? 3u : 4u;
            uint32_t acc = c->ScratchRes[0];
            for (ch = 0u; ch < n; ++ch)
            {
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]);
                if (ch == 0u)
                {
                    emit_vop2(c, VOP2_MUL_F32, acc, GCN_VSRC(c->ScratchSrc[0]), c->ScratchSrc[1]);
                }
                else
                {
                    emit_vop3(c, VOP3_MAD_F32, acc, GCN_VSRC(c->ScratchSrc[0]),
                              GCN_VSRC(c->ScratchSrc[1]), GCN_VSRC(acc),
                              (ch + 1u == n) ? (uint32_t)sat : 0u, 0u, 0u);
                }
            }
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (ops[0].WriteMask & (1u << ch))
                    store_operand_ch(c, &ops[0], ch, acc, 0);
            }
            break;
        }

        /* ----- Comparisons (return 0xFFFFFFFF / 0x00000000) ----- */
        case SM4_OP_LT:
        case SM4_OP_GE:
        case SM4_OP_EQ:
        case SM4_OP_NE:
        case SM4_OP_ILT:
        case SM4_OP_IGE:
        case SM4_OP_IEQ:
        case SM4_OP_INE:
        case SM4_OP_ULT:
        case SM4_OP_UGE:
        {
            uint32_t cmp_op = VOP3_CMP_EQ_F32;
            switch (opcode)
            {
                case SM4_OP_LT:  cmp_op = VOP3_CMP_LT_F32; break;
                case SM4_OP_GE:  cmp_op = VOP3_CMP_GE_F32; break;
                case SM4_OP_EQ:  cmp_op = VOP3_CMP_EQ_F32; break;
                case SM4_OP_NE:  cmp_op = VOP3_CMP_NEQ_F32; break; /* D3D11 ne is unordered */
                case SM4_OP_ILT: cmp_op = VOP3_CMP_LT_I32; break;
                case SM4_OP_IGE: cmp_op = VOP3_CMP_GE_I32; break;
                case SM4_OP_IEQ: cmp_op = VOP3_CMP_EQ_I32; break;
                case SM4_OP_INE: cmp_op = VOP3_CMP_NE_I32; break;
                case SM4_OP_ULT: cmp_op = VOP3_CMP_LT_U32; break;
                case SM4_OP_UGE: cmp_op = VOP3_CMP_GE_U32; break;
                default: break;
            }
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                load_operand_ch(c, &ops[2], ch, c->ScratchSrc[1]);
                emit_vop3(c, cmp_op, GCN_SRC_VCC_LO,
                          GCN_VSRC(c->ScratchSrc[0]), GCN_VSRC(c->ScratchSrc[1]), 0u, 0u, 0u, 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, c->ScratchRes[ch],
                          GCN_SRC_ZERO, GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            commit_res(c, &ops[0], 0);
            break;
        }

        /* ----- Quad screen-space derivatives via ds_swizzle_b32 (zero LDS!) ----- */
        case SM4_OP_DERIV_RTX:
        case SM4_OP_DERIV_RTX_COARSE:
        case SM4_OP_DERIV_RTX_FINE:
        case SM4_OP_DERIV_RTY:
        case SM4_OP_DERIV_RTY_COARSE:
        case SM4_OP_DERIV_RTY_FINE:
        {
            int is_x = (opcode == SM4_OP_DERIV_RTX ||
                        opcode == SM4_OP_DERIV_RTX_COARSE ||
                        opcode == SM4_OP_DERIV_RTX_FINE);
            int is_fine = (opcode == SM4_OP_DERIV_RTX_FINE ||
                           opcode == SM4_OP_DERIV_RTY_FINE);
            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch))) continue;
                load_operand_ch(c, &ops[1], ch, c->ScratchSrc[0]);
                emit_quad_derivative(c, c->ScratchRes[ch], c->ScratchSrc[0], is_x, is_fine);
            }
            commit_res(c, &ops[0], sat);
            break;
        }

        /* ----- Texture Sampling / Load / Resinfo ----- */
        case SM4_OP_LOD:
            if (c->Stage != PS4_GCN_STAGE_PS || (stream[0] & 0xffu) < 0x41u)
            {
                ctx_fail(c, "lod requires pixel shader model 4.1 or higher");
                return -1;
            }
            emit_texture_op(c, opcode, ops, num_ops, has_aoff, off_u, off_v, off_w, sat);
            break;

        case SM4_OP_SAMPLE:
        case SM4_OP_SAMPLE_L:
        case SM4_OP_SAMPLE_B:
        case SM4_OP_SAMPLE_C:
        case SM4_OP_SAMPLE_C_LZ:
        case SM4_OP_SAMPLE_D:
        case SM4_OP_GATHER4:
        case SM5_OP_GATHER4_C:
        case SM5_OP_GATHER4_PO:
        case SM5_OP_GATHER4_PO_C:
        case SM4_OP_LD:
        case SM4_OP_LD_MS:
            emit_texture_op(c, opcode, ops, num_ops, has_aoff, off_u, off_v, off_w, sat);
            break;

        case SM4_OP_RESINFO:
            emit_resinfo(c, flags, ops, num_ops, sat);
            break;

        case SM5_OP_EVAL_SNAPPED:
        case SM5_OP_EVAL_SAMPLE_INDEX:
        case SM5_OP_EVAL_CENTROID:
            if (((stream[0] >> 4) & 0xfu) < 5u)
            {
                ctx_fail(c, "Pixel shader attribute evaluation requires shader model 5");
                return -1;
            }
            emit_ps_eval(c, opcode, ops, num_ops, sat);
            break;

        case SM4_OP_SAMPLE_POS:
        case SM4_OP_SAMPLE_INFO:
        {
            int position = opcode == SM4_OP_SAMPLE_POS;
            uint32_t count = (flags & 1u) ? GCN_SRC_ONE_INT : GCN_SRC_ONE_F32;
            uint32_t samples = ps_msaa_samples(c->Options);
            if (num_ops == (position ? 3u : 2u) && ops[1].RegType == SM4_RT_RESOURCE)
            {
                emit_msaa_resource_query(c, ops, position, (flags & 1u) != 0u, sat);
                break;
            }
            if (num_ops != (position ? 3u : 2u) ||
                ops[1].RegType != SM4_RT_RASTERIZER || ops[1].Order != 0u)
            {
                ctx_fail(c, "Sample state query requires a rasterizer or multisample resource operand");
                return -1;
            }

            if (position && samples > 1u && !(c->Options & PS4_GCN_COMPILE_PS_MSAA_CENTER))
            {
                uint32_t index = c->ScratchSrc[1];
                uint32_t x = SGPR_SCRATCH0, y = SGPR_SCRATCH0 + 1u;
                load_operand_ch(c, &ops[2], 0u, index);
                for (ch = 0u; ch < 4u; ++ch)
                    if (ops[0].WriteMask & (1u << ch))
                        emit_v_mov_imm(c, c->ScratchRes[ch], 0u);
                emit_ps_raster_sample_pattern(c, samples, x, y);
                emit_msaa_sample_position(c, ops, index, GCN_SRC_ZERO + samples, x, y);
                commit_res(c, &ops[0], sat);
                break;
            }

            for (ch = 0u; ch < 4u; ++ch)
            {
                if (!(ops[0].WriteMask & (1u << ch)))
                    continue;
                if (!position && ops[1].Swizzle[ch] == 0u && samples > 1u)
                    emit_vop1(c, (flags & 1u) ? VOP1_MOV_B32 : VOP1_CVT_F32_U32,
                              c->ScratchRes[ch], GCN_SRC_ZERO + samples);
                else
                    emit_vop1(c, VOP1_MOV_B32, c->ScratchRes[ch],
                              !position && ops[1].Swizzle[ch] == 0u ? count : GCN_SRC_ZERO);
            }
            commit_res(c, &ops[0], sat);
            break;
        }

        /* ----- Compute Shader 5.0 (UAV / Raw / Structured / TGSM / Atomics / Sync) ----- */
        case SM5_OP_BUFINFO:
            emit_bufinfo(c, ops, num_ops);
            break;

        case SM5_OP_LD_UAV_TYPED:
            emit_ld_uav_typed(c, ops, num_ops);
            break;

        case SM5_OP_STORE_UAV_TYPED:
            emit_store_uav_typed(c, ops, num_ops);
            break;

        case SM5_OP_LD_RAW:
            emit_ld_raw_or_struct(c, 0, ops, num_ops);
            break;

        case SM5_OP_STORE_RAW:
            emit_store_raw_or_struct(c, 0, ops, num_ops);
            break;

        case SM5_OP_LD_STRUCTURED:
            emit_ld_raw_or_struct(c, 1, ops, num_ops);
            break;

        case SM5_OP_STORE_STRUCTURED:
            emit_store_raw_or_struct(c, 1, ops, num_ops);
            break;

        case SM5_OP_IMM_ATOMIC_ALLOC:
        case SM5_OP_IMM_ATOMIC_CONSUME:
            emit_uav_counter_op(c, opcode, ops, num_ops);
            break;

        case SM5_OP_ATOMIC_AND:
        case SM5_OP_ATOMIC_OR:
        case SM5_OP_ATOMIC_XOR:
        case SM5_OP_ATOMIC_CMP_STORE:
        case SM5_OP_ATOMIC_IADD:
        case SM5_OP_ATOMIC_IMAX:
        case SM5_OP_ATOMIC_IMIN:
        case SM5_OP_ATOMIC_UMAX:
        case SM5_OP_ATOMIC_UMIN:
        case SM5_OP_IMM_ATOMIC_IADD:
        case SM5_OP_IMM_ATOMIC_AND:
        case SM5_OP_IMM_ATOMIC_OR:
        case SM5_OP_IMM_ATOMIC_XOR:
        case SM5_OP_IMM_ATOMIC_EXCH:
        case SM5_OP_IMM_ATOMIC_CMP_EXCH:
        case SM5_OP_IMM_ATOMIC_IMAX:
        case SM5_OP_IMM_ATOMIC_IMIN:
        case SM5_OP_IMM_ATOMIC_UMAX:
        case SM5_OP_IMM_ATOMIC_UMIN:
            emit_atomic_op(c, opcode, ops, num_ops);
            break;

        case SM5_OP_SYNC:
            emit_sync(c, tok);
            break;

        case SM4_OP_CALL:
        case SM4_OP_CALLC:
        {
            uint32_t index = opcode == SM4_OP_CALLC ? 1u : 0u;
            if (num_ops != index + 1u || !is_static_label(&ops[index]) ||
                ops[index].RegType != SM4_RT_LABEL)
            {
                ctx_fail(c, "Invalid DXBC call operands");
                return -1;
            }
            return emit_static_call(c, stream, ops[index].Idx[0].Imm,
                                    index ? &ops[0] : NULL, cond_nz, UINT32_MAX, 0u);
        }

        /* ----- Pixel Discard ----- */
        case SM4_OP_DISCARD:
        {
            uint32_t cmp_op = cond_nz ? VOP3_CMP_NE_U32 : VOP3_CMP_EQ_U32;
            load_operand_ch(c, &ops[0], 0u, c->ScratchSrc[0]);
            emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            /* Always clear discarded lanes from the exact live coverage mask.
             * In WQM mode, leave EXEC active so helper/demoted lanes keep producing
             * valid quad derivatives until epilogue masks EXEC with SgprLiveMask. */
            emit_sop2(c, SOP2_ANDN2_B64, c->SgprLiveMask, c->SgprLiveMask, GCN_SRC_VCC_LO);
            if (!c->NeedsWqm)
                emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
            break;
        }

        /* ----- Structured Control Flow: IF / ELSE / ENDIF ----- */
        case SM4_OP_IF:
        {
            CF_FRAME *f;
            uint32_t cmp_op = cond_nz ? VOP3_CMP_NE_U32 : VOP3_CMP_EQ_U32;
            f = push_cf_frame(c, CF_IF);
            if (!f)
                return -1;
            f->SgprSaved = alloc_cf_mask(c);
            f->SgprAux1  = alloc_cf_mask(c); /* then_mask */

            load_operand_ch(c, &ops[0], 0u, c->ScratchSrc[0]);
            emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            emit_cf_sop1(c, SOP1_AND_SAVEEXEC_B64, f->SgprSaved, GCN_SRC_VCC_LO);
            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux1, GCN_SRC_EXEC_LO);
            f->PatchBranch1 = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
            break;
        }

        case SM4_OP_ELSE:
        {
            CF_FRAME *f;
            if (c->CfDepth == 0u || c->CfStack[c->CfDepth - 1u].Kind != CF_IF)
            {
                ctx_fail(c, "Mismatched ELSE without IF");
                return -1;
            }
            f = &c->CfStack[c->CfDepth - 1u];
            f->HasElse = 1;
            patch_branch(c, f->PatchBranch1, c->CodeLen);
            /* Else lanes = saved_exec & ~then_mask & live/not_ret/loop masks */
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, f->SgprSaved, f->SgprAux1);
            emit_mask_live_and_loops(c);
            f->PatchBranch2 = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
            break;
        }

        case SM4_OP_ENDIF:
        {
            CF_FRAME *f;
            if (c->CfDepth == 0u || c->CfStack[c->CfDepth - 1u].Kind != CF_IF)
            {
                ctx_fail(c, "Mismatched ENDIF without IF");
                return -1;
            }
            f = &c->CfStack[--c->CfDepth];
            patch_branch(c, f->HasElse ? f->PatchBranch2 : f->PatchBranch1, c->CodeLen);
            emit_cf_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, f->SgprSaved);
            emit_mask_live_and_loops(c);
            release_cf_frame(c, f);
            break;
        }

        /* ----- Structured Control Flow: LOOP / ENDLOOP / BREAK / CONTINUE ----- */
        case SM4_OP_LOOP:
        {
            CF_FRAME *f;
            f = push_cf_frame(c, CF_LOOP);
            if (!f)
                return -1;
            f->SgprSaved = alloc_cf_mask(c);
            f->SgprAux1  = alloc_cf_mask(c); /* broken_mask */
            if (c->UsesLoopContinue)
            {
                f->SgprAux2 = alloc_cf_mask(c); /* cont_mask */
                f->HasContMask = 1;
            }

            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprSaved, GCN_SRC_EXEC_LO);
            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux1, GCN_SRC_ZERO);
            if (f->HasContMask)
                emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux2, GCN_SRC_ZERO);
            f->PatchBranch1 = c->CodeLen; /* loop top */
            break;
        }

        case SM4_OP_BREAK:
        {
            CF_FRAME *f = find_innermost_breakable(c);
            if (!f)
            {
                ctx_fail(c, "BREAK outside LOOP or SWITCH");
                return -1;
            }
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux1, f->SgprAux1, GCN_SRC_EXEC_LO);
            if (f->Kind == CF_SWITCH)
                emit_cf_sop2(c, SOP2_ANDN2_B64, f->SgprAux3, f->SgprAux3, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            break;
        }

        case SM4_OP_BREAKC:
        {
            CF_FRAME *f = find_innermost_breakable(c);
            uint32_t cmp_op = cond_nz ? VOP3_CMP_NE_U32 : VOP3_CMP_EQ_U32;
            if (!f)
            {
                ctx_fail(c, "BREAKC outside LOOP or SWITCH");
                return -1;
            }
            load_operand_ch(c, &ops[0], 0u, c->ScratchSrc[0]);
            emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux1, f->SgprAux1, GCN_SRC_VCC_LO);
            if (f->Kind == CF_SWITCH)
                emit_cf_sop2(c, SOP2_ANDN2_B64, f->SgprAux3, f->SgprAux3, GCN_SRC_VCC_LO);
            emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
            break;
        }

        case SM4_OP_CONTINUE:
        {
            CF_FRAME *f = find_innermost_loop(c);
            if (!f || !f->HasContMask)
            {
                ctx_fail(c, "CONTINUE outside LOOP");
                return -1;
            }
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux2, f->SgprAux2, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            break;
        }

        case SM4_OP_CONTINUEC:
        {
            CF_FRAME *f = find_innermost_loop(c);
            uint32_t cmp_op = cond_nz ? VOP3_CMP_NE_U32 : VOP3_CMP_EQ_U32;
            if (!f || !f->HasContMask)
            {
                ctx_fail(c, "CONTINUEC outside LOOP");
                return -1;
            }
            load_operand_ch(c, &ops[0], 0u, c->ScratchSrc[0]);
            emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux2, f->SgprAux2, GCN_SRC_VCC_LO);
            emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
            break;
        }

        case SM4_OP_ENDLOOP:
        {
            CF_FRAME *f;
            if (c->CfDepth == 0u || c->CfStack[c->CfDepth - 1u].Kind != CF_LOOP)
            {
                ctx_fail(c, "Mismatched ENDLOOP without LOOP");
                return -1;
            }
            f = &c->CfStack[--c->CfDepth];
            /* Next iteration lanes: saved & ~broken & live & not_ret & enclosing loops */
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, f->SgprSaved, f->SgprAux1);
            emit_mask_live_and_loops(c);
            if (f->HasContMask)
                emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux2, GCN_SRC_ZERO);
            emit_loop_branch(c, f->PatchBranch1);
            /* Restore outer EXEC after exiting loop */
            emit_cf_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, f->SgprSaved);
            emit_mask_live_and_loops(c);
            release_cf_frame(c, f);
            break;
        }

        /* ----- Structured Control Flow: SWITCH / CASE / DEFAULT / ENDSWITCH ----- */
        case SM4_OP_SWITCH:
        {
            CF_FRAME *f;
            f = push_cf_frame(c, CF_SWITCH);
            if (!f)
                return -1;
            f->SgprSaved = alloc_cf_mask(c);
            f->SgprAux1  = alloc_cf_mask(c); /* broken_mask */
            f->SgprAux2  = alloc_cf_mask(c); /* matched_mask */
            f->SgprAux3  = alloc_cf_mask(c); /* in_case_mask */
            f->SwitchCondVgpr = alloc_flow_vgpr(c);

            load_operand_ch(c, &ops[0], 0u, f->SwitchCondVgpr);
            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprSaved, GCN_SRC_EXEC_LO);
            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux1, GCN_SRC_ZERO);
            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux2, GCN_SRC_ZERO);
            emit_cf_sop1(c, SOP1_MOV_B64, f->SgprAux3, GCN_SRC_ZERO);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            break;
        }

        case SM4_OP_CASE:
        {
            CF_FRAME *f;
            if (c->CfDepth == 0u || c->CfStack[c->CfDepth - 1u].Kind != CF_SWITCH)
            {
                ctx_fail(c, "CASE outside SWITCH");
                return -1;
            }
            f = &c->CfStack[c->CfDepth - 1u];
            /* Evaluate case equality on unmatched, non-broken lanes */
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, f->SgprSaved, f->SgprAux1);
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, f->SgprAux2);
            emit_mask_live_and_loops(c);
            load_operand_ch(c, &ops[0], 0u, c->ScratchSrc[0]);
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                      GCN_VSRC(f->SwitchCondVgpr), GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux2, f->SgprAux2, GCN_SRC_VCC_LO);
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux3, f->SgprAux3, GCN_SRC_VCC_LO);
            emit_cf_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, f->SgprAux3);
            emit_mask_live_and_loops(c);
            break;
        }

        case SM4_OP_DEFAULT:
        {
            CF_FRAME *f;
            if (c->CfDepth == 0u || c->CfStack[c->CfDepth - 1u].Kind != CF_SWITCH)
            {
                ctx_fail(c, "DEFAULT outside SWITCH");
                return -1;
            }
            f = &c->CfStack[c->CfDepth - 1u];
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, f->SgprSaved, f->SgprAux1);
            emit_cf_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, f->SgprAux2);
            /* Default must exclude labels on both sides of its own block. */
            if (exclude_later_switch_cases(c, stream, inst_end, total_dwords, f->SwitchCondVgpr) != 0)
                return -1;
            emit_cf_sop2(c, SOP2_OR_B64, f->SgprAux3, f->SgprAux3, GCN_SRC_EXEC_LO);
            emit_cf_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, f->SgprAux3);
            emit_mask_live_and_loops(c);
            break;
        }

        case SM4_OP_ENDSWITCH:
        {
            CF_FRAME *f;
            if (c->CfDepth == 0u || c->CfStack[c->CfDepth - 1u].Kind != CF_SWITCH)
            {
                ctx_fail(c, "Mismatched ENDSWITCH without SWITCH");
                return -1;
            }
            f = &c->CfStack[--c->CfDepth];
            emit_cf_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, f->SgprSaved);
            emit_mask_live_and_loops(c);
            release_cf_frame(c, f);
            break;
        }

        /* ----- Return (RET / RETC) ----- */
        case SM4_OP_RET:
        {
            const CF_FRAME *frame = find_innermost_call(c);
            if (frame || c->UsesEarlyRet)
            {
                uint32_t mask = frame ? frame->SgprAux1 : c->SgprNotRetMask;
                emit_cf_sop2(c, SOP2_ANDN2_B64, mask, mask, GCN_SRC_EXEC_LO);
                emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            }
            break;
        }

        case SM4_OP_RETC:
        {
            const CF_FRAME *frame = find_innermost_call(c);
            uint32_t mask = frame ? frame->SgprAux1 : c->SgprNotRetMask;
            uint32_t cmp_op = cond_nz ? VOP3_CMP_NE_U32 : VOP3_CMP_EQ_U32;
            if (num_ops != 1u)
            {
                ctx_fail(c, "Invalid DXBC conditional return operand");
                return -1;
            }
            load_operand_ch(c, &ops[0], 0u, c->ScratchSrc[0]);
            emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(c->ScratchSrc[0]), 0u, 0u, 0u, 0u);
            emit_cf_sop2(c, SOP2_ANDN2_B64, mask, mask, GCN_SRC_VCC_LO);
            emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
            break;
        }

        case SM4_OP_EMIT:
        case SM4_OP_EMITTHENCUT:
        case SM5_OP_EMIT_STREAM:
        case SM5_OP_EMITTHENCUT_STREAM:
        case SM4_OP_CUT:
        case SM5_OP_CUT_STREAM:
        {
            uint32_t message, out_stream = 0u;
            if (c->Stage != PS4_GCN_STAGE_GS || !c->GsMaxVertices)
            {
                ctx_fail(c, "GS emit/cut outside a qualified geometry shader");
                return -1;
            }
            if (opcode == SM5_OP_EMIT_STREAM || opcode == SM5_OP_CUT_STREAM ||
                opcode == SM5_OP_EMITTHENCUT_STREAM)
            {
                if (inst_end - inst_start != 3u ||
                    stream[inst_start + 1u] != 0x00110000u ||
                    stream[inst_start + 2u] >= PS4_GCN_SO_STREAMS)
                {
                    ctx_fail(c, "Invalid GS output stream operand");
                    return -1;
                }
                out_stream = stream[inst_start + 2u];
            }
            else if (num_ops)
            {
                ctx_fail(c, "Invalid GS emit/cut operands");
                return -1;
            }
            if (!(c->GsStreams & (1u << out_stream)))
            {
                ctx_fail(c, "GS emits to undeclared stream %u", out_stream);
                return -1;
            }
            if (opcode == SM4_OP_EMIT || opcode == SM5_OP_EMIT_STREAM)
                message = GS_MSG_EMIT;
            else if (opcode == SM4_OP_CUT || opcode == SM5_OP_CUT_STREAM)
                message = GS_MSG_CUT;
            else
                message = GS_MSG_EMIT_CUT;
            if (!c->GsStaticEmit)
            {
                if (message != GS_MSG_CUT)
                    emit_point_gs_vertex_dynamic(c, out_stream, message);
                else
                {
                    uint32_t skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
                    emit_sopp(c, SOPP_SENDMSG, (int16_t)(GS_MSG_CUT | out_stream << 8));
                    patch_branch(c, skip, c->CodeLen);
                }
                break;
            }
            if (message != GS_MSG_CUT)
            {
                if (c->GsStaticEmitOrdinal >= c->GsMaxVertices)
                {
                    ctx_fail(c, "GS static emit exceeds max_vertex_count");
                    return -1;
                }
                ++c->GsStaticEmitOrdinal;
                emit_point_gs_vertex(c, out_stream, c->GsStreamStaticOrdinal[out_stream]++);
            }
            emit_sopp(c, SOPP_SENDMSG, (int16_t)(message | out_stream << 8));
            break;
        }

        default:
            ctx_fail(c, "Unsupported SM4/SM5 opcode 0x%02x at dword %u", opcode, inst_start);
            return -1;
    }

    return c->Failed ? -1 : 0;
}

static void
free_linkage_metadata(GCN_CTX *c)
{
    uint32_t i;
    for (i = 0u; i < c->FunctionTableCount; ++i)
        free(c->FunctionTables[i].BodyIds);
    for (i = 0u; i < c->InterfaceCount; ++i)
        free(c->Interfaces[i].TableIds);
    free(c->FunctionTables);
    free(c->Interfaces);
    free(c->KnownBlocks);
}

static void
export_scratch(const GCN_CTX *c, PS4_GCN_PROGRAM *out)
{
    if (!c->ScratchDwords)
        return;
    out->PgmRsrc2 |= PS4_GCN_RSRC2_SCRATCH_EN;
    /* The hardware allocates whole KiB for the 64 lanes of a wave. */
    out->ScratchBytesPerWave = (c->ScratchDwords * 4u * 64u + 1023u) & ~1023u;
}

/* Everything but the code, which the program takes over. */
static void
free_context(GCN_CTX *c)
{
    free(c->IcbData);
    free(c->Labels);
    free(c->IdxTemps);
    free(c->TempUse);
    free(c->TempLoc);
    free_linkage_metadata(c);
}

/* ============================================================================
 * Public Entry Points
 * ============================================================================ */

int
Ps4GcnCompileDxbc(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    PS4_GCN_PROGRAM *pOut)
{
    return Ps4GcnCompileDxbcWithVsSrvTable(pCode, CodeDwords, pInputSig, InputSigCount,
                                         pOutputSig, OutputSigCount, pInputLayout,
                                         InputElementCount, Options, 0u, pOut);
}

int
Ps4GcnReadDynamicLinkage(const uint32_t *Code, uint32_t Dwords,
                         uint32_t *InterfaceCount)
{
    GCN_CTX ctx;
    PS4_GCN_SIG_ENTRY input[PS4_GCN_MAX_SIG_ENTRIES];
    PS4_GCN_SIG_ENTRY output[PS4_GCN_MAX_SIG_ENTRIES];
    const uint32_t *stream;
    uint32_t available, input_count = 0u, output_count = 0u;
    uint32_t pos, count = 0u;

    if (!InterfaceCount)
        return -1;
    *InterfaceCount = 0u;
    memset(&ctx, 0, sizeof(ctx));
    if (extract_dxbc_streams(Code, Dwords, &stream, &available,
                             input, &input_count, output, &output_count, &ctx) != 0 ||
        available < 2u)
        return -1;
    pos = 2u;
    while (pos < available)
    {
        uint32_t start = pos;
        uint32_t token = stream[pos++];
        uint32_t opcode = token & 0x7FFu;
        uint32_t length = (token >> 24) & 0x7Fu;
        if (!length)
        {
            if (pos >= available)
                return -1;
            length = stream[pos++];
        }
        if (!length || length > available - start)
            return -1;
        while ((token & 0x80000000u) && pos < start + length)
            token = stream[pos++];
        if (opcode == SM5_OP_DCL_INTERFACE)
        {
            uint32_t array_size;
            if (pos + 3u > start + length)
                return -1;
            array_size = stream[pos + 2u] >> 16;
            if (!array_size || array_size > PS4_GCN_MAX_INTERFACE_SLOTS - count)
                return -1;
            count += array_size;
        }
        pos = start + length;
    }
    *InterfaceCount = count;
    return 0;
}

static int
ds_layout_valid(const PS4_GCN_TESS_LAYOUT *layout, const PS4_GCN_ADVANCED_STAGE_INFO *info)
{
    uint32_t r;

    if (info->ShaderType != 4u || layout->TessDomain != info->TessDomain || !layout->OutputControlPoints ||
        (info->InputControlPoints && info->InputControlPoints != layout->OutputControlPoints) ||
        !tess_slots_valid(layout->PointMask, layout->PointSlot, layout->PointBytes) ||
        !tess_slots_valid(layout->PatchMask, layout->PatchSlot, layout->PatchBytes))
        return 0;
    for (r = 0u; r < MAX_IO_REGS; ++r)
        if ((info->ControlPointMask[r] & ~layout->PointMask[r]) ||
            (info->PatchConstantMask[r] & ~layout->PatchMask[r]))
            return 0;
    return 1;
}

static int
compile_dxbc_attempt(
    GCN_ATTEMPT *Attempt,
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    uint32_t VsSrvTableOffset,
    const PS4_GCN_SO_ENTRY *SoEntries,
    uint32_t SoEntryCount,
    const uint32_t *SoStrideBytes,
    uint32_t SoStrideCount,
    int WithStreamOutput,
    const PS4_GCN_PS_LANES *PsLanes,
    const PS4_GCN_POINT_GS_LAYOUT *EsLayout,
    uint32_t EsDescOffset,
    const PS4_GCN_LS_LAYOUT *LsLayout,
    const PS4_GCN_TESS_LAYOUT *DsLayout,
    const uint32_t *FunctionTableIds,
    uint32_t FunctionTableIdCount,
    const uint32_t *PointerData,
    PS4_GCN_PROGRAM *pOut)
{
    GCN_CTX ctx;
    PS4_GCN_SO_DECL so_decl;
    const uint32_t *stream = NULL;
    uint32_t stream_dwords = 0u;
    PS4_GCN_SIG_ENTRY parsed_isgn[PS4_GCN_MAX_SIG_ENTRIES];
    PS4_GCN_SIG_ENTRY parsed_osgn[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t parsed_isgn_cnt = 0u, parsed_osgn_cnt = 0u;
    const PS4_GCN_SIG_ENTRY *eff_isgn;
    const PS4_GCN_SIG_ENTRY *eff_osgn;
    uint32_t eff_isgn_cnt, eff_osgn_cnt;
    uint32_t version, prog_type, total_dwords;
    uint32_t num_vgprs, num_sgprs, vgpr_blocks, sgpr_blocks;
    uint64_t StageOptions = Options & ~(uint64_t)PS4_GCN_COMPILE_RESOURCE_MINLOD;

    if (!pOut)
        return -1;
    memset(pOut, 0, sizeof(*pOut));
    memset(pOut->ParamRegMap, 0xFF, sizeof(pOut->ParamRegMap));
    memset(&ctx, 0, sizeof(ctx));
    ctx.Layout = Attempt->Layout;
    ctx.FlowVgprs = Attempt->FlowVgprs;
    ctx.FunctionTableIds = FunctionTableIds;
    ctx.FunctionTableIdCount = FunctionTableIdCount;
    if (PointerData && !(ctx.KnownBlocks = malloc(MAX_KNOWN_BLOCKS * sizeof(*ctx.KnownBlocks))))
    {
        snprintf(pOut->ErrorMsg, sizeof(pOut->ErrorMsg), "Out of memory for dynamic linkage");
        return -1;
    }
    ctx.PointerData = PointerData;
    ctx.CachedCbSlot = UINT32_MAX;
    memset(ctx.ParamRegMap, 0xFF, sizeof(ctx.ParamRegMap));
    memset(ctx.CbSlots, PS4_GCN_UNUSED_BINDING, sizeof(ctx.CbSlots));
    memset(ctx.SrvSlots, PS4_GCN_UNUSED_BINDING, sizeof(ctx.SrvSlots));
    memset(ctx.SamplerSlots, PS4_GCN_UNUSED_BINDING, sizeof(ctx.SamplerSlots));
    memset(ctx.VsSrvRemap, PS4_GCN_UNUSED_BINDING, sizeof(ctx.VsSrvRemap));
    memset(ctx.VsSamplerRemap, PS4_GCN_UNUSED_BINDING, sizeof(ctx.VsSamplerRemap));

    ctx.InputLayout = pInputLayout;
    ctx.InputElementCount = InputElementCount;

    if (extract_dxbc_streams(pCode, CodeDwords, &stream, &stream_dwords,
                             parsed_isgn, &parsed_isgn_cnt,
                             parsed_osgn, &parsed_osgn_cnt, &ctx) != 0)
    {
        goto fail;
    }

    version = stream[0];
    total_dwords = stream[1];
    if (total_dwords < 2u || total_dwords > stream_dwords)
    {
        ctx_fail(&ctx, "Invalid shader token stream length (%u vs %u)", total_dwords, stream_dwords);
        goto fail;
    }

    prog_type = (version >> 16) & 0xFFFFu;
    if (prog_type == 0u)
    {
        ctx.Stage = PS4_GCN_STAGE_PS;
    }
    else if (prog_type == 1u)
    {
        ctx.Stage = PS4_GCN_STAGE_VS;
    }
    else if (prog_type == 5u)
    {
        ctx.Stage = PS4_GCN_STAGE_CS;
    }
    else if (prog_type == 4u && DsLayout)
    {
        PS4_GCN_ADVANCED_STAGE_INFO info;

        if (Ps4GcnReadAdvancedStageInfo(stream, total_dwords, &info) || !ds_layout_valid(DsLayout, &info))
        {
            ctx_fail(&ctx, "The tessellation layout does not belong to this domain shader");
            goto fail;
        }
        ctx.Stage = PS4_GCN_STAGE_VS;
        ctx.TessLayout = DsLayout;
        ctx.DsAsEs = EsLayout != NULL;
        ctx.DsOffchipSgpr = EsLayout ? SGPR_DS_ES_OFFCHIP_OFFSET :
                            WithStreamOutput ? SGPR_DS_SO_OFFCHIP_OFFSET : SGPR_DS_OFFCHIP_OFFSET;
    }
    else
    {
        ctx_fail(&ctx, "Unsupported DXBC shader stage type %u (only VS/PS/CS supported)", prog_type);
        goto fail;
    }

    if (DsLayout && !ctx.TessLayout)
    {
        ctx_fail(&ctx, "Not a domain shader");
        goto fail;
    }

    if (PsLanes && ctx.Stage != PS4_GCN_STAGE_PS)
    {
        ctx_fail(&ctx, "Interpolator lane mapping requires a pixel shader");
        goto fail;
    }
    if (PsLanes)
    {
        uint32_t i, ch;
        for (i = 0; i < PS4_GCN_MAX_INTERP_PARAMS; ++i)
            for (ch = 0; ch < 4; ++ch)
                if (PsLanes->Input[i][ch] > PS4_GCN_MAX_INTERP_PARAMS)
                {
                    ctx_fail(&ctx, "Invalid replacement SPI input for attribute %u lane %u", i, ch);
                    goto fail;
                }
    }
    ctx.PsLanes = PsLanes;

    if (VsSrvTableOffset &&
        (ctx.Stage != PS4_GCN_STAGE_VS ||
         VsSrvTableOffset < PS4_VS_TO_PS_TBL_BYTES + PS4_PS_TBL_VOLUME_BYTES || (VsSrvTableOffset & 31u) ||
         VsSrvTableOffset > UINT32_MAX - (PS4_VS_SRV_BLOCK_SIZE - 1u)))
    {
        ctx_fail(&ctx, "Invalid separate VS SRV table offset %#x for stage %u", VsSrvTableOffset, ctx.Stage);
        goto fail;
    }
    ctx.VsSrvTableOffset = VsSrvTableOffset;

    if (ctx.Stage == PS4_GCN_STAGE_VS || ctx.Stage == PS4_GCN_STAGE_PS)
        StageOptions &= ~(uint64_t)PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS;
    if (StageOptions && (ctx.Stage == PS4_GCN_STAGE_VS ?
                    (StageOptions & ~(PS4_GCN_COMPILE_VS_PRIMITIVE_ID |
                                     PS4_GCN_COMPILE_VS_POINT_CLIP |
                                     PS4_GCN_COMPILE_VS_BINDING_MAP |
                                     ((StageOptions & PS4_GCN_COMPILE_VS_BINDING_MAP)
                                          ? PS4_GCN_COMPILE_VS_BINDING_MASK : 0u))) :
                    ctx.Stage != PS4_GCN_STAGE_PS ||
                    (StageOptions & ~(PS4_GCN_COMPILE_FP16_MASK | PS4_GCN_COMPILE_MRT0_ONLY |
                                 PS4_GCN_COMPILE_MRT | PS4_GCN_COMPILE_MRT_MASK |
                                 PS4_GCN_COMPILE_INTEGER_MASK | PS4_GCN_COMPILE_PS_MSAA_MASK |
                                 PS4_GCN_COMPILE_PS_MSAA_CENTER)) ||
                    ((Options & PS4_GCN_COMPILE_PS_MSAA_CENTER) && !(Options & PS4_GCN_COMPILE_PS_MSAA_MASK)) ||
                    (Options & PS4_GCN_COMPILE_PS_MSAA_MASK) == PS4_GCN_COMPILE_PS_MSAA_MASK ||
                    ((Options & PS4_GCN_COMPILE_MRT) ? (Options & PS4_GCN_COMPILE_MRT0_ONLY) :
                                                       (Options & PS4_GCN_COMPILE_MRT_MASK))))
    {
        ctx_fail(&ctx, "Invalid compilation options for stage %u", ctx.Stage);
        goto fail;
    }
    if (ctx.Stage == PS4_GCN_STAGE_PS && (Options & PS4_GCN_COMPILE_INTEGER_MASK))
    {
        uint32_t slot;
        for (slot = 0u; slot < 8u; ++slot)
        {
            uint32_t mode = integer_export_mode(Options, slot);
            if (mode > PS4_GCN_EXPORT_U10A2 || (mode && (Options & (1u << slot))))
            {
                ctx_fail(&ctx, "Invalid integer export mode for slot %u", slot);
                goto fail;
            }
        }
    }
    ctx.Options = Options;

    eff_isgn     = (pInputSig && InputSigCount > 0u) ? pInputSig : parsed_isgn;
    eff_isgn_cnt = (pInputSig && InputSigCount > 0u) ? InputSigCount : parsed_isgn_cnt;
    if (DsLayout)
        eff_isgn_cnt = 0u; /* It names control-point registers, not input VGPRs. */
    eff_osgn     = (pOutputSig && OutputSigCount > 0u) ? pOutputSig : parsed_osgn;
    eff_osgn_cnt = (pOutputSig && OutputSigCount > 0u) ? OutputSigCount : parsed_osgn_cnt;

    if (prescan_shader(&ctx, stream, 2u, total_dwords, eff_isgn, eff_isgn_cnt,
                       eff_osgn, eff_osgn_cnt) != 0)
    {
        goto fail;
    }

    if (EsLayout)
    {
        uint32_t r, ch, items = 0u;

        if (ctx.Stage != PS4_GCN_STAGE_VS || (EsDescOffset & 15u))
        {
            ctx_fail(&ctx, "ES requires a vertex or domain shader and an aligned ESGS descriptor");
            goto fail;
        }
        for (r = 0u; r < MAX_IO_REGS; ++r)
        {
            for (ch = 0u; ch < 4u; ++ch)
                items += (EsLayout->InputMask[r] >> ch) & 1u;
        }
        /* A GS without vertex inputs still has a one-DWORD ring item. */
        if (!items)
            items = 1u;
        if (items != EsLayout->EsItemDwords)
        {
            ctx_fail(&ctx, "Invalid ES ring item size");
            goto fail;
        }
    }

    if (LsLayout)
    {
        uint32_t r, slots = 0u;

        if (ctx.Stage != PS4_GCN_STAGE_VS)
        {
            ctx_fail(&ctx, "LS requires a vertex shader");
            goto fail;
        }
        for (r = 0u; r < MAX_IO_REGS; ++r)
        {
            if (LsLayout->InputMask[r] & ~ctx.Outputs[r].Mask)
            {
                ctx_fail(&ctx, "VS does not supply all HS input components of register %u", r);
                goto fail;
            }
            if (LsLayout->InputMask[r] && LsLayout->Slot[r] != slots++)
            {
                ctx_fail(&ctx, "Invalid LS output slot of register %u", r);
                goto fail;
            }
        }
        if (LsLayout->VertexBytes != slots * PS4_GCN_LS_SLOT_BYTES)
        {
            ctx_fail(&ctx, "Invalid LS output vertex size");
            goto fail;
        }
        ctx.LsLayout = LsLayout;
    }

    if (WithStreamOutput)
    {
        uint32_t i;
        /* The off-chip offset of a domain shader follows all four buffer offsets. */
        if (ctx.Stage != PS4_GCN_STAGE_VS || EsLayout || LsLayout ||
            (DsLayout && SoStrideCount != PS4_GCN_SO_SLOTS) ||
            Ps4GcnBuildSoDecl(SoEntries, SoEntryCount, SoStrideBytes, SoStrideCount, &so_decl) != 0)
        {
            ctx_fail(&ctx, "Invalid VS stream-output declaration or stride");
            goto fail;
        }
        for (i = 0; i < so_decl.ComponentCount; ++i)
        {
            const PS4_GCN_SO_COMPONENT *store = &so_decl.Components[i];
            if (store->Stream != 0u)
            {
                ctx_fail(&ctx, "Direct VS stream output supports stream zero only");
                goto fail;
            }
            if (!ctx.Outputs[store->Register].Declared ||
                !(ctx.Outputs[store->Register].Mask & (1u << store->Component)))
            {
                ctx_fail(&ctx, "Invalid VS stream-output source o%u component %u", store->Register, store->Component);
                goto fail;
            }
        }
        ctx.SoDecl = &so_decl;
        ctx.SoSlotCount = SoStrideCount;
        ctx.SoSgpr = SGPR_VS_SO_CONFIG;
        ctx.SoTableSgpr = SGPR_TBL_PTR;
        ctx.SoDescOffset = SoStrideCount == 1u ?
            PS4_GCN_VS_SO_DESC_OFFSET : PS4_GCN_VS_SO_SLOTS_DESC_OFFSET;
    }

    /* What the hardware puts behind the 16 user SGPRs, from Mesa's si_shader_args.c. */
    ctx.ScratchWaveSgpr = ctx.Stage == PS4_GCN_STAGE_CS ? SGPR_CS_TGID_X + 3u :
                          ctx.Stage == PS4_GCN_STAGE_PS ? SGPR_PS_PRIM_MASK + 1u :
                          DsLayout && EsLayout ? SGPR_DS_ES_RING_OFFSET + 1u :
                          DsLayout ? ctx.DsOffchipSgpr + 1u :
                          EsLayout ? SGPR_ES_RING_OFFSET + 1u :
                          ctx.SoDecl ? SGPR_VS_SO_OFFSET + ctx.SoSlotCount : 16u;
    if (allocate_registers(&ctx) != 0)
        goto fail;

    emit_prologue(&ctx);
    if (ctx.Failed)
        goto fail;

    if (translate_range(&ctx, stream, 2u, ctx.MainEnd, 0) != 0)
        goto fail;

    if (ctx.CfDepth != 0u)
    {
        ctx_fail(&ctx, "Unterminated control flow block (depth %u at EOF)", ctx.CfDepth);
        goto fail;
    }

    if (EsLayout || LsLayout)
    {
        if (ctx.UsesEarlyRet)
            emit_sop1(&ctx, SOP1_MOV_B64, GCN_SRC_EXEC_LO, ctx.SgprLiveMask);
        if (EsLayout)
            emit_point_es_ring(&ctx, EsLayout, EsDescOffset);
        else
            emit_ls_outputs(&ctx, LsLayout);
    }
    else
        emit_epilogue(&ctx);
    if (ctx.Failed)
        goto fail;

    /* Compute exact CIK PGM_RSRC1 / PGM_RSRC2 register block counts */
    num_vgprs = ctx.MaxVgprUsed + 1u;
    if (num_vgprs < 4u)
        num_vgprs = 4u;
    vgpr_blocks = ((num_vgprs + 3u) / 4u) - 1u;
    if (vgpr_blocks > 63u)
        vgpr_blocks = 63u;

    /* Include +4 SGPRs for VCC / EXEC / system SGPRs on CIK */
    num_sgprs = ctx.MaxSgprUsed + 1u + 4u;
    if (ctx.Stage == PS4_GCN_STAGE_PS && num_sgprs < 21u)
        num_sgprs = 21u;
    if (ctx.Stage == PS4_GCN_STAGE_VS &&
        num_sgprs < (ctx.SoSlotCount > 1u ? 23u + ctx.SoSlotCount : 20u))
        num_sgprs = ctx.SoSlotCount > 1u ? 23u + ctx.SoSlotCount : 20u;
    if (ctx.Stage == PS4_GCN_STAGE_CS && num_sgprs < 23u)
        num_sgprs = 23u;
    if (num_sgprs > 104u)
        num_sgprs = 104u;
    sgpr_blocks = ((num_sgprs + 7u) / 8u) - 1u;
    if (sgpr_blocks > 15u)
        sgpr_blocks = 15u;

    pOut->Stage           = EsLayout ? PS4_GCN_STAGE_ES : LsLayout ? PS4_GCN_STAGE_LS : ctx.Stage;
    pOut->Code            = ctx.Code;
    pOut->CodeDwords      = ctx.CodeLen;
    pOut->CodeBytes       = ctx.CodeLen * 4u;
    pOut->PgmRsrc1        = PS4_PGM_RSRC1_BASE | (sgpr_blocks << 6) | vgpr_blocks;
    if (LsLayout)
        pOut->PgmRsrc1 |= ctx.UsesInstanceId ? PS4_PGM_RSRC1_LS_INSTANCE : PS4_PGM_RSRC1_LS_VERTEX;
    if (DsLayout)
        pOut->PgmRsrc1 |= ds_loads_primitive_id(&ctx) ? PS4_PGM_RSRC1_DS_PRIMITIVE_ID : PS4_PGM_RSRC1_DS_PATCH;
    if (ctx.Stage == PS4_GCN_STAGE_CS)
    {
        uint32_t lds_blocks = (ctx.LdsBytes + 511u) / 512u;
        pOut->PgmRsrc2 = PS4_PGM_RSRC2_USER_SGPR_16 |
                         (1u << 7) | (1u << 8) | (1u << 9) | /* TGID_X/Y/Z_EN */
                         (2u << 11) |                        /* TIDIG_COMP_CNT = 2 (XYZ) */
                         ((lds_blocks & 0x1FFu) << 15);      /* CIK LDS_SIZE (512B blocks) */
    }
    else
    {
        pOut->PgmRsrc2 = PS4_PGM_RSRC2_USER_SGPR_16 | (DsLayout ? PS4_PGM_RSRC2_OC_LDS_EN : 0u);
        if (ctx.SoDecl)
            pOut->PgmRsrc2 |= ctx.SoSlotCount > 1u ?
                PS4_PGM_RSRC2_VS_SO_SLOTS : PS4_PGM_RSRC2_VS_SO_SLOT0;
    }
    export_scratch(&ctx, pOut);
    pOut->ParamCount      = EsLayout || LsLayout ? 0u : ctx.ParamCount;
    pOut->VsDistanceMasks = (Options & PS4_GCN_COMPILE_VS_POINT_CLIP) ?
        0u : ctx.VsDistanceMasks;
    pOut->PsInputEna      = ctx.PsInputEna;
    memcpy(pOut->PsInputCntl, ctx.PsInputCntl, sizeof(pOut->PsInputCntl));
    if (!EsLayout && !LsLayout)
        memcpy(pOut->ParamRegMap, ctx.ParamRegMap, sizeof(pOut->ParamRegMap));
    pOut->ExportsSampleMask = ctx.UsesCoverageOut && (Options & PS4_GCN_COMPILE_PS_MSAA_MASK);
    pOut->UsesKill        = ctx.UsesKill || (ctx.UsesCoverageOut && !pOut->ExportsSampleMask);
    pOut->IteratesSamples = (ctx.PsInputEna & (PS4_PS_IN_ANCILLARY |
                             PS4_PS_IN_PERSP_SAMPLE | PS4_PS_IN_LINEAR_SAMPLE)) != 0u;
    pOut->UsesVolumeMipLoads = ctx.UsesVolumeMipLoads;
    pOut->UsesDepthOut    = ctx.UsesDepthOut ? 1u : 0u;
    pOut->ForceEarlyDepthStencil = ctx.ForceEarlyDepthStencil;
    if (ctx.Stage == PS4_GCN_STAGE_PS)
    {
        uint32_t i;
        for (i = 0u; i < 8u; ++i)
            if (ctx.Outputs[i].Declared && ctx.Outputs[i].VgprBase >= 0)
                pOut->ColorOutputMask |= 1u << i;
    }
    pOut->UsesInstanceId  = ctx.UsesInstanceId;
    pOut->NumVgprs        = (vgpr_blocks + 1u) * 4u;
    pOut->NumSgprs        = (sgpr_blocks + 1u) * 8u;
    export_binding_slots(&ctx, pOut);
    pOut->UsedVbMask      = ctx.UsedVbMask;
    pOut->UsedUavMask     = ctx.UsedUavMask;
    memcpy(pOut->PsUavs, ctx.PsUavs, sizeof(ctx.PsUavs));
    pOut->UsedUavCounterMask = ctx.UsedUavCounterMask;
    pOut->ThreadGroupSize[0] = ctx.ThreadGroupSize[0];
    pOut->ThreadGroupSize[1] = ctx.ThreadGroupSize[1];
    pOut->ThreadGroupSize[2] = ctx.ThreadGroupSize[2];
    pOut->LdsBytes           = ctx.LdsBytes;
    pOut->ErrorMsg[0]     = '\0';

    free_context(&ctx);
    return 0;

fail:
    free(ctx.Code);
    free_context(&ctx);
    if (ctx.ErrorMsg[0] != '\0')
        snprintf(pOut->ErrorMsg, sizeof(pOut->ErrorMsg), "%s", ctx.ErrorMsg);
    else
        snprintf(pOut->ErrorMsg, sizeof(pOut->ErrorMsg), "DXBC compilation failed");
    plan_retry(&ctx, Attempt);
    return -1;
}

static int
compile_dxbc(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    uint32_t VsSrvTableOffset,
    const PS4_GCN_SO_ENTRY *SoEntries,
    uint32_t SoEntryCount,
    const uint32_t *SoStrideBytes,
    uint32_t SoStrideCount,
    int WithStreamOutput,
    const PS4_GCN_PS_LANES *PsLanes,
    const PS4_GCN_POINT_GS_LAYOUT *EsLayout,
    uint32_t EsDescOffset,
    const PS4_GCN_LS_LAYOUT *LsLayout,
    const PS4_GCN_TESS_LAYOUT *DsLayout,
    const uint32_t *FunctionTableIds,
    uint32_t FunctionTableIdCount,
    const uint32_t *PointerData,
    PS4_GCN_PROGRAM *pOut)
{
    GCN_ATTEMPT attempt = {GCN_FIRST_LAYOUT, 0u, 0};
    int result;

    do
    {
        attempt.Retry = 0;
        result = compile_dxbc_attempt(
            &attempt, pCode, CodeDwords, pInputSig, InputSigCount, pOutputSig, OutputSigCount,
            pInputLayout, InputElementCount, Options, VsSrvTableOffset, SoEntries, SoEntryCount,
            SoStrideBytes, SoStrideCount, WithStreamOutput, PsLanes, EsLayout, EsDescOffset,
            LsLayout, DsLayout, FunctionTableIds, FunctionTableIdCount, PointerData, pOut);
    } while (result != 0 && attempt.Retry);
    return result;
}

int
Ps4GcnCompileDxbcLinked(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    const uint32_t *FunctionTableIds,
    uint32_t FunctionTableCount,
    const uint32_t *PointerData,
    uint32_t PointerDataCount,
    const PS4_GCN_PS_LANES *Lanes,
    PS4_GCN_PROGRAM *pOut)
{
    if (!pOut)
        return -1;
    memset(pOut, 0, sizeof(*pOut));
    if (!PointerData || PointerDataCount != FunctionTableCount)
    {
        snprintf(pOut->ErrorMsg, sizeof(pOut->ErrorMsg),
                 "Dynamic linkage pointer data is missing");
        return -1;
    }
    return compile_dxbc(
        pCode, CodeDwords, pInputSig, InputSigCount, pOutputSig, OutputSigCount,
        pInputLayout, InputElementCount, Options, 0u, NULL, 0u, NULL, 0u, 0,
        Lanes, NULL, 0u, NULL, NULL, FunctionTableIds, FunctionTableCount, PointerData, pOut);
}

int
Ps4GcnCompileDxbcWithVsSrvTable(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    uint32_t VsSrvTableOffset,
    PS4_GCN_PROGRAM *pOut)
{
    return compile_dxbc(pCode, CodeDwords, pInputSig, InputSigCount, pOutputSig, OutputSigCount,
                        pInputLayout, InputElementCount, Options, VsSrvTableOffset, NULL, 0, NULL, 0, 0,
                        NULL, NULL, 0u, NULL, NULL, NULL, 0u, NULL, pOut);
}

int
Ps4GcnCompileDxbcPsWithLanes(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    uint64_t Options,
    const PS4_GCN_PS_LANES *Lanes,
    PS4_GCN_PROGRAM *pOut)
{
    return compile_dxbc(pCode, CodeDwords, pInputSig, InputSigCount, pOutputSig, OutputSigCount,
                        NULL, 0, Options, 0, NULL, 0, NULL, 0, 0, Lanes, NULL, 0u, NULL, NULL, NULL, 0u, NULL, pOut);
}

int
Ps4GcnCompileDxbcVsSo(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    const PS4_GCN_SO_ENTRY *Entries,
    uint32_t EntryCount,
    uint32_t StrideBytes,
    PS4_GCN_PROGRAM *pOut)
{
    return compile_dxbc(pCode, CodeDwords, pInputSig, InputSigCount, pOutputSig, OutputSigCount,
                        pInputLayout, InputElementCount, 0, 0, Entries, EntryCount, &StrideBytes, 1, 1,
                        NULL, NULL, 0u, NULL, NULL, NULL, 0u, NULL, pOut);
}

int
Ps4GcnCompileDxbcVsSoSlots(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    const PS4_GCN_SO_ENTRY *Entries,
    uint32_t EntryCount,
    const uint32_t *StrideBytes,
    uint32_t StrideCount,
    PS4_GCN_PROGRAM *pOut)
{
    return compile_dxbc(pCode, CodeDwords, pInputSig, InputSigCount, pOutputSig, OutputSigCount,
                        pInputLayout, InputElementCount, 0, 0, Entries, EntryCount,
                        StrideBytes, StrideCount, 1, NULL, NULL, 0u, NULL, NULL, NULL, 0u, NULL, pOut);
}

void
Ps4GcnFreeProgram(PS4_GCN_PROGRAM *pProg)
{
    if (!pProg)
        return;
    free(pProg->Code);
    memset(pProg, 0, sizeof(*pProg));
}

int
Ps4GcnCompileDxbcPointEs(const uint32_t *Code, uint32_t Dwords,
                       const PS4_GCN_INPUT_ELEMENT *InputLayout, uint32_t InputCount, uint64_t Options,
                       const PS4_GCN_POINT_GS_LAYOUT *Layout, uint32_t RingDescOffset,
                       PS4_GCN_PROGRAM *Es)
{
    if (!Es)
        return -1;
    if (!Layout || Layout->InputVertices < 1u || Layout->InputVertices > 6u ||
        (Options & ~(PS4_GCN_COMPILE_VS_BINDING_MAP | PS4_GCN_COMPILE_VS_BINDING_MASK |
                     PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS)) || !Code || Dwords < 2u || InputCount > PS4_GCN_MAX_INPUT_ELEMENTS ||
        (InputCount && !InputLayout))
    {
        memset(Es, 0, sizeof(*Es));
        snprintf(Es->ErrorMsg, sizeof(Es->ErrorMsg), "Invalid point ES compiler arguments");
        return -1;
    }
    return compile_dxbc(Code, Dwords, NULL, 0u, NULL, 0u, InputLayout, InputCount,
                        Options, 0u, NULL, 0u, NULL, 0u, 0, NULL, Layout, RingDescOffset, NULL, NULL, NULL, 0u, NULL, Es);
}

int
Ps4GcnCompileDxbcLs(const uint32_t *Code, uint32_t Dwords,
                   const PS4_GCN_INPUT_ELEMENT *InputLayout, uint32_t InputCount,
                   const PS4_GCN_LS_LAYOUT *Layout, PS4_GCN_PROGRAM *Ls)
{
    if (!Ls)
        return -1;
    if (!Layout || !Code || Dwords < 2u || InputCount > PS4_GCN_MAX_INPUT_ELEMENTS ||
        (InputCount && !InputLayout))
    {
        memset(Ls, 0, sizeof(*Ls));
        snprintf(Ls->ErrorMsg, sizeof(Ls->ErrorMsg), "Invalid LS compiler arguments");
        return -1;
    }
    return compile_dxbc(Code, Dwords, NULL, 0u, NULL, 0u, InputLayout, InputCount,
                        0u, 0u, NULL, 0u, NULL, 0u, 0, NULL, NULL, 0u, Layout, NULL, NULL, 0u, NULL, Ls);
}

int
Ps4GcnCompileDxbcDs(const uint32_t *Code, uint32_t Dwords,
                    const PS4_GCN_SIG_ENTRY *OutputSig, uint32_t OutputSigCount,
                    uint64_t Options, uint32_t VsSrvTableOffset,
                    const PS4_GCN_TESS_LAYOUT *Layout, PS4_GCN_PROGRAM *Ds)
{
    if (!Ds)
        return -1;
    if (!Layout || !Code || Dwords < 2u)
    {
        memset(Ds, 0, sizeof(*Ds));
        snprintf(Ds->ErrorMsg, sizeof(Ds->ErrorMsg), "Invalid DS compiler arguments");
        return -1;
    }
    return compile_dxbc(Code, Dwords, NULL, 0u, OutputSig, OutputSigCount, NULL, 0u, Options, VsSrvTableOffset,
                        NULL, 0u, NULL, 0u, 0, NULL, NULL, 0u, NULL, Layout, NULL, 0u, NULL, Ds);
}

int
Ps4GcnCompileDxbcDsEs(const uint32_t *Code, uint32_t Dwords, uint32_t VsSrvTableOffset,
                      const PS4_GCN_TESS_LAYOUT *Layout, const PS4_GCN_POINT_GS_LAYOUT *GsLayout,
                      uint32_t RingDescOffset, PS4_GCN_PROGRAM *Es)
{
    if (!Es)
        return -1;
    if (!Layout || !GsLayout || !Code || Dwords < 2u ||
        GsLayout->InputVertices < 1u || GsLayout->InputVertices > 3u)
    {
        memset(Es, 0, sizeof(*Es));
        snprintf(Es->ErrorMsg, sizeof(Es->ErrorMsg), "Invalid DS as ES compiler arguments");
        return -1;
    }
    return compile_dxbc(Code, Dwords, NULL, 0u, NULL, 0u, NULL, 0u, 0u, VsSrvTableOffset,
                        NULL, 0u, NULL, 0u, 0, NULL, GsLayout, RingDescOffset, NULL, Layout, NULL, 0u, NULL, Es);
}

int
Ps4GcnCompileDxbcDsSo(const uint32_t *Code, uint32_t Dwords,
                      const PS4_GCN_SIG_ENTRY *OutputSig, uint32_t OutputSigCount,
                      uint64_t Options, uint32_t VsSrvTableOffset,
                      const PS4_GCN_SO_ENTRY *Entries, uint32_t EntryCount,
                      const uint32_t StrideBytes[PS4_GCN_SO_SLOTS],
                      const PS4_GCN_TESS_LAYOUT *Layout, PS4_GCN_PROGRAM *Ds)
{
    if (!Ds)
        return -1;
    if (!Layout || !Code || Dwords < 2u || !Entries || !StrideBytes)
    {
        memset(Ds, 0, sizeof(*Ds));
        snprintf(Ds->ErrorMsg, sizeof(Ds->ErrorMsg), "Invalid DS stream-output compiler arguments");
        return -1;
    }
    return compile_dxbc(Code, Dwords, NULL, 0u, OutputSig, OutputSigCount, NULL, 0u, Options, VsSrvTableOffset,
                        Entries, EntryCount, StrideBytes, PS4_GCN_SO_SLOTS, 1, NULL, NULL, 0u, NULL, Layout,
                        NULL, 0u, NULL, Ds);
}

/* GFX6-8 legacy ring addressing: Mesa 22.3.7 ac_nir_lower_esgs_io_to_mem.c
 * and si_shader_llvm_gs.c. Writers use swizzled descriptors with ADD_TID;
 * readers use linear descriptors and the hardware-supplied vertex offsets. */
static void
finish_point_program(GCN_CTX *c, PS4_GCN_PROGRAM *out, PS4_GCN_STAGE stage, uint32_t user_sgprs)
{
    uint32_t vgpr_blocks = c->MaxVgprUsed / 4u;
    uint32_t sgpr_blocks = (c->MaxSgprUsed + 4u) / 8u;

    out->Stage = stage;
    out->Code = c->Code;
    out->CodeDwords = c->CodeLen;
    out->CodeBytes = c->CodeLen * 4u;
    out->PgmRsrc1 = PS4_PGM_RSRC1_BASE | (sgpr_blocks << 6) | vgpr_blocks;
    out->PgmRsrc2 = user_sgprs << 1;
    out->NumVgprs = (vgpr_blocks + 1u) * 4u;
    out->NumSgprs = (sgpr_blocks + 1u) * 8u;
    out->ParamCount = c->ParamCount;
    out->VsDistanceMasks = (c->Options & PS4_GCN_COMPILE_VS_POINT_CLIP) ?
        0u : c->VsDistanceMasks;
    memcpy(out->ParamRegMap, c->ParamRegMap, sizeof(out->ParamRegMap));
    out->UsesVolumeMipLoads = c->UsesVolumeMipLoads;
    export_binding_slots(c, out);
    export_scratch(c, out);
}

/* Reads one stream's vertex. Its items follow each other from the start of the
 * linear descriptor: the vertex offset already selects the stream. */
static void
emit_copy_vs_stream(GCN_CTX *c, const GCN_CTX *gs, uint32_t stream, uint32_t max_vertices)
{
    const uint32_t base = c->ScratchAddr[0];
    uint32_t r, ch, item = 0u;

    emit_vop2_imm(c, VOP2_LSHLREV_B32, base, 2u, 0u);
    for (r = 0u; r < MAX_IO_REGS; ++r)
        if (gs->GsStreamOutputs[stream][r])
            for (ch = 0u; ch < 4u; ++ch)
            {
                uint32_t dst = (uint32_t)c->Outputs[r].VgprBase + ch;
                if (gs->GsStreamOutputs[stream][r] & (1u << ch))
                    emit_point_ring_read(c, dst, base, c->ScratchAddr[1],
                                         item++ * max_vertices * 16u * 4u, 1u);
                else
                    emit_v_mov_imm(c, dst, 0u);
            }
    emit_waitcnt(c, WAITCNT_VM0);
}

static int
compile_point_copy_vs(const GCN_CTX *gs, uint32_t max_vertices, uint32_t output_primitive,
                      uint32_t one_layer, PS4_GCN_PROGRAM *out)
{
    GCN_CTX c = {0};
    const PS4_GCN_SO_DECL *so = gs->SoDecl;
    uint32_t r, stream, handled = 0u, skip = 0u;

    c.Stage = PS4_GCN_STAGE_VS;
    c.Options = output_primitive == 0u ? PS4_GCN_COMPILE_VS_POINT_CLIP : 0u;
    memset(c.ParamRegMap, 0xff, sizeof(c.ParamRegMap));
    memset(c.CbSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.CbSlots));
    memset(c.SrvSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.SrvSlots));
    memset(c.SamplerSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.SamplerSlots));
    memcpy(c.Outputs, gs->Outputs, sizeof(c.Outputs));
    /* A record with stream output has no state for these exports. */
    c.GsLayerOut = so ? 0u : gs->GsLayerOut;
    c.GsViewportOut = so ? 0u : gs->GsViewportOut;
    c.GsPrimitiveIdOut = gs->GsPrimitiveIdOut;
    c.GsOneLayer = one_layer;
    /* Streams with nothing to store or export need no code. */
    if (gs->GsStreams & (1u << gs->GsExportStream))
        handled = 1u << gs->GsExportStream;
    if (so)
        for (r = 0u; r < PS4_GCN_SO_SLOTS; ++r)
            if (so->FootprintDwords[r])
                handled |= 1u << so->SlotStreams[r];
    for (r = 0u; r < MAX_IO_REGS; ++r)
    {
        uint32_t used = 0u;
        for (stream = 0u; stream < PS4_GCN_SO_STREAMS; ++stream)
            if (handled & (1u << stream))
                used |= gs->GsStreamOutputs[stream][r];
        c.Outputs[r].Declared = used != 0u;
        if (!gs->GsStreamOutputs[gs->GsExportStream][r])
            c.NoParamMask |= 1u << r;
    }
    c.SoDecl = so;
    c.SoSlotCount = PS4_GCN_SO_SLOTS;
    c.SoDescOffset = PS4_GCN_VS_SO_SLOTS_DESC_OFFSET;
    c.SoSgpr = PS4_GCN_COPY_VS_SO_USER_SGPRS;
    c.SoTableSgpr = SGPR_COPY_VS_TBL_PTR;
    if (allocate_registers(&c) == 0)
    {
        if (so)
            touch_sgpr_range(&c, c.SoSgpr, 6u);
        for (stream = 0u; stream < PS4_GCN_SO_STREAMS; ++stream)
        {
            const uint32_t last = handled < 2u << stream;

            if (!(handled & (1u << stream)))
                continue;
            if (so)
            {
                /* Every vertex wave belongs to the stream in SO_CONFIG[25:24]. */
                emit_sop2(&c, SOP2_BFE_U32, SGPR_SCRATCH0, c.SoSgpr, GCN_SRC_LITERAL);
                emit_dw(&c, 24u | 2u << 16);
                emit_sop2(&c, SOP2_XOR_B32, SGPR_SCRATCH0, SGPR_SCRATCH0, 0x80u + stream);
                skip = emit_sopp(&c, SOPP_CBRANCH_SCC1, 0);
            }
            c.SoStream = stream;
            emit_copy_vs_stream(&c, gs, stream, max_vertices);
            if (stream == gs->GsExportStream)
                emit_epilogue(&c);
            else
            {
                emit_vs_stream_output(&c);
                emit_sopp(&c, SOPP_ENDPGM, 0);
            }
            if (so)
                patch_branch(&c, skip, c.CodeLen);
            if (last)
                break;
        }
        if (so)
            emit_sopp(&c, SOPP_ENDPGM, 0);
    }
    if (c.Failed)
    {
        snprintf(out->ErrorMsg, sizeof(out->ErrorMsg), "%s", c.ErrorMsg);
        free(c.Code);
        return -1;
    }
    finish_point_program(&c, out, PS4_GCN_STAGE_GS_COPY_VS,
                         so ? PS4_GCN_COPY_VS_SO_USER_SGPRS : PS4_GCN_COPY_VS_USER_SGPRS);
    if (so)
        out->PgmRsrc2 |= PS4_PGM_RSRC2_VS_SO_SLOTS;
    return 0;
}

/* GSVS write descriptor of a stream. The ring stores the streams one after
 * another, each as 64 swizzled elements of its own stride; s[4:7] describes
 * stream 0. */
static uint32_t
gs_stream_ring_sgpr(GCN_CTX *c, uint32_t stream)
{
    const uint32_t dst = SGPR_TMP_DESC4;
    uint32_t i, before = 0u;

    if (stream == 0u)
        return 4u;
    for (i = 0u; i < stream; ++i)
        before += c->GsStreamDwords[i];
    emit_sop2(c, SOP2_ADD_U32, dst, 4u, GCN_SRC_LITERAL);
    emit_dw(c, before * c->GsMaxVertices * 4u * 64u);
    emit_sop2(c, SOP2_ADDC_U32, dst + 1u, 5u, GCN_SRC_LITERAL);
    emit_dw(c, ((c->GsStreamDwords[stream] - c->GsStreamDwords[0]) * c->GsMaxVertices * 4u) << 16);
    emit_sop1(c, SOP1_MOV_B64, dst + 2u, 6u);
    return dst;
}

static void
emit_point_gs_vertex(GCN_CTX *c, uint32_t stream, uint32_t ordinal)
{
    const uint32_t ring = gs_stream_ring_sgpr(c, stream);
    uint32_t r, ch, item = 0u;

    for (r = 0u; r < MAX_IO_REGS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
            if (c->GsStreamOutputs[stream][r] & (1u << ch))
            {
                uint32_t offset = (item++ * c->GsMaxVertices + ordinal) * 4u;
                uint32_t offen = offset > 0xfffu;
                uint32_t addr = offen ? c->ScratchAddr[0] : 0u;
                if (offen)
                    emit_v_mov_imm(c, addr, offset & ~0xfffu);
                emit_mubuf_flags(c, MUBUF_STORE_DWORD, (uint32_t)c->Outputs[r].VgprBase + ch,
                                 addr, ring, c->GsUserSgprs, offen, 0u, 1u, 1u, offset & 0xfffu, 1u);
            }
    emit_waitcnt(c, WAITCNT_VM0);
}

/* Vertices past maxvertexcount are dropped together with their message, and no
 * message may be sent with an empty EXEC mask. */
static void
emit_point_gs_vertex_dynamic(GCN_CTX *c, uint32_t stream, uint32_t message)
{
    const uint32_t ordinal = c->GsStreamEmitVgpr[stream];
    uint32_t r, ch, item = 0u, skip, ring;
    const uint32_t addr = c->ScratchAddr[2];

    /* Inline constants stop at 64 and VOP3 takes no literal. */
    emit_v_mov_imm(c, addr, c->GsMaxVertices);
    emit_vop3(c, VOP3_CMP_LT_U32, GCN_SRC_VCC_LO,
              GCN_VSRC(c->GsEmitOrdinalVgpr), GCN_VSRC(addr),
              0u, 0u, 0u, 0u);
    emit_sop1(c, SOP1_AND_SAVEEXEC_B64, SGPR_SCRATCH0, GCN_SRC_VCC_LO);
    skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0);
    ring = gs_stream_ring_sgpr(c, stream);
    emit_vop2_imm(c, VOP2_LSHLREV_B32, addr, 2u, ordinal);
    for (r = 0u; r < MAX_IO_REGS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
            if (c->GsStreamOutputs[stream][r] & (1u << ch))
            {
                uint32_t offset = item++ * c->GsMaxVertices * 4u;
                uint32_t offen = offset > 0xfffu;
                uint32_t base = addr;
                if (offen)
                {
                    emit_vop2_imm(c, VOP2_ADD_I32, c->ScratchAddr[0],
                                  offset & ~0xfffu, addr);
                    base = c->ScratchAddr[0];
                }
                emit_mubuf_flags(c, MUBUF_STORE_DWORD, (uint32_t)c->Outputs[r].VgprBase + ch,
                                 base, ring, c->GsUserSgprs, 1u, 0u, 1u, 1u, offset & 0xfffu, 1u);
            }
    emit_waitcnt(c, WAITCNT_VM0);
    emit_vop2_imm(c, VOP2_ADD_I32, c->GsEmitOrdinalVgpr, 1u,
                  c->GsEmitOrdinalVgpr);
    if (ordinal != c->GsEmitOrdinalVgpr)
        emit_vop2_imm(c, VOP2_ADD_I32, ordinal, 1u, ordinal);
    emit_sopp(c, SOPP_SENDMSG, (int16_t)(message | stream << 8));
    patch_branch(c, skip, c->CodeLen);
    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, SGPR_SCRATCH0);
}

static int
point_gs_has_static_emits(const uint32_t *Stream, uint32_t Begin, uint32_t End,
                          uint32_t MaxVertices)
{
    uint32_t Pos = Begin, Emits = 0;

    while (Pos < End)
    {
        uint32_t Token = Stream[Pos], Opcode = Token & 0x7ffu;
        uint32_t Length = (Token >> 24) & 0x7fu;
        if (!Length || Length > End - Pos)
            return 0;
        switch (Opcode)
        {
            case SM4_OP_IF:
            case SM4_OP_ELSE:
            case SM4_OP_ENDIF:
            case SM4_OP_LOOP:
            case SM4_OP_ENDLOOP:
            case SM4_OP_BREAK:
            case SM4_OP_BREAKC:
            case SM4_OP_CONTINUE:
            case SM4_OP_CONTINUEC:
            case SM4_OP_SWITCH:
            case SM4_OP_CASE:
            case SM4_OP_DEFAULT:
            case SM4_OP_ENDSWITCH:
            case SM4_OP_CALL:
            case SM4_OP_CALLC:
            case SM4_OP_RETC:
            case SM4_OP_DISCARD:
                return 0;
            case SM4_OP_RET:
                return Pos + Length == End && Emits <= MaxVertices;
            case SM4_OP_EMIT:
            case SM5_OP_EMIT_STREAM:
            case SM4_OP_EMITTHENCUT:
            case SM5_OP_EMITTHENCUT_STREAM:
                if (++Emits > MaxVertices)
                    return 0;
                break;
        }
        Pos += Length;
    }
    return 0;
}

static int
gs_uses_descriptors(const GCN_CTX *c)
{
    uint32_t i;

    for (i = 0u; i < PS4_GCN_PHYSICAL_CBS; ++i)
        if (c->CbSlots[i] != PS4_GCN_UNUSED_BINDING)
            return 1;
    for (i = 0u; i < PS4_GCN_PHYSICAL_SRVS; ++i)
        if (c->SrvSlots[i] != PS4_GCN_UNUSED_BINDING)
            return 1;
    for (i = 0u; i < PS4_GCN_PHYSICAL_SAMPLERS; ++i)
        if (c->SamplerSlots[i] != PS4_GCN_UNUSED_BINDING)
            return 1;
    return 0;
}

static int
compile_gs_attempt(GCN_ATTEMPT *Attempt, const uint32_t *Code, uint32_t Dwords,
                   const PS4_GCN_SO_DECL *So, uint32_t ExportStream, uint32_t OneLayer,
                   PS4_GCN_POINT_GS_LAYOUT *Layout, PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs)
{
    GCN_CTX c = {0};
    PS4_GCN_ADVANCED_STAGE_INFO info;
    PS4_GCN_POINT_GS_LAYOUT layout = {0};
    PS4_GCN_SIG_ENTRY in_sig[PS4_GCN_MAX_SIG_ENTRIES], out_sig[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t in_count, out_count, available, end, body, r, ch, item = 0u;
    uint32_t output_stream = 0u, scalars = 0u, ring_dwords = 0u;
    const uint32_t *stream;
    int sm5, has_position = 0, has_temps = 0;

    if (!Gs || !CopyVs || Gs == CopyVs)
        return -1;
    memset(Gs, 0, sizeof(*Gs));
    memset(CopyVs, 0, sizeof(*CopyVs));
    memset(c.ParamRegMap, 0xff, sizeof(c.ParamRegMap));
    memset(c.CbSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.CbSlots));
    memset(c.SrvSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.SrvSlots));
    memset(c.SamplerSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.SamplerSlots));
    if (!Layout || !Code || Dwords < 2u ||
        extract_dxbc_streams(Code, Dwords, &stream, &available, in_sig, &in_count,
                             out_sig, &out_count, &c) ||
        Ps4GcnReadAdvancedStageInfo(stream, available, &info) ||
        info.ShaderType != 2u ||
        (info.GsInputPrimitive != 1u && info.GsInputPrimitive != 2u &&
         info.GsInputPrimitive != 3u && info.GsInputPrimitive != 6u &&
         info.GsInputPrimitive != 7u) ||
        (info.GsOutputTopology != 1u && info.GsOutputTopology != 3u &&
         info.GsOutputTopology != 5u) ||
        !info.GsInstances || info.GsInstances > 32u)
    {
        ctx_fail(&c, "Geometry GS requires SM4/5 point/line/triangle/adjacency input, "
                     "point/line/triangle output and 1..32 instances");
        goto fail;
    }
    c.Stage = PS4_GCN_STAGE_GS;
    c.Layout = Attempt->Layout;
    c.FlowVgprs = Attempt->FlowVgprs;
    c.GsMaxVertices = info.GsMaxVertices;
    c.GsStreams = info.GsStreamMask;
    c.GsExportStream = ExportStream;
    c.SoDecl = So;
    sm5 = (stream[0] & 0xffffu) == 0x50u;
    end = stream[1];
    c.GsInputVertices = info.GsInputPrimitive == 6u ? 4u :
                         info.GsInputPrimitive == 7u ? 6u :
                         info.GsInputPrimitive;
    layout.InputVertices = c.GsInputVertices;
    layout.MaxVertices = info.GsMaxVertices;
    layout.Instances = info.GsInstances;
    layout.OutputPrimitive = info.GsOutputTopology == 1u ? 0u :
                             info.GsOutputTopology == 3u ? 1u : 2u;
    for (body = 2u; body < end;)
    {
        uint32_t tok = stream[body], opcode = tok & 0x7ffu, len = (tok >> 24) & 0x7fu;
        uint32_t shape = tok & 0x80fff800u;

        if (opcode == SM4_OP_DCL_INPUT_PRIMITIVE || opcode == SM4_OP_DCL_OUTPUT_TOPOLOGY ||
            opcode == SM4_OP_DCL_VERTICES_OUT || opcode == SM5_OP_DCL_GS_INSTANCES)
        {
            if ((opcode == SM4_OP_DCL_INPUT_PRIMITIVE &&
                 shape != (info.GsInputPrimitive << 11)) ||
                (opcode == SM4_OP_DCL_OUTPUT_TOPOLOGY &&
                 shape != (info.GsOutputTopology << 11)) ||
                (opcode == SM4_OP_DCL_VERTICES_OUT && shape) ||
                (opcode == SM5_OP_DCL_GS_INSTANCES && shape) ||
                (opcode == SM5_OP_DCL_GS_INSTANCES && !sm5))
                goto bad_decl;
        }
        else if (opcode == SM5_OP_DCL_STREAM)
        {
            if (shape || stream[body + 1u] != 0x00110000u)
                goto bad_decl;
            output_stream = stream[body + 2u];
        }
        else if (opcode == SM4_OP_DCL_INPUT && len == 2u && !shape &&
                 (stream[body + 1u] & 0x00300000u) == 0u &&
                 (((stream[body + 1u] >> 12) & 0xffu) == SM4_RT_PRIMID ||
                  (sm5 && ((stream[body + 1u] >> 12) & 0xffu) == SM5_RT_GS_INSTANCE_ID)))
        {
            /* vPrim and vGSInstanceID come from fixed VGPRs. */
            if (((stream[body + 1u] >> 12) & 0xffu) == SM4_RT_PRIMID)
                c.GsReadsPrimitiveId = 1u;
            else
                c.GsReadsInstanceId = 1u;
        }
        else if (opcode == SM4_OP_DCL_INPUT || opcode == SM4_OP_DCL_INPUT_SIV ||
                 opcode == SM4_OP_DCL_INPUT_SGV ||
                 opcode == SM4_OP_DCL_OUTPUT || opcode == SM4_OP_DCL_OUTPUT_SIV ||
                 opcode == SM4_OP_DCL_OUTPUT_SGV)
        {
            int input = opcode == SM4_OP_DCL_INPUT || opcode == SM4_OP_DCL_INPUT_SIV ||
                        opcode == SM4_OP_DCL_INPUT_SGV;
            int has_value = opcode != SM4_OP_DCL_INPUT && opcode != SM4_OP_DCL_OUTPUT;
            /* Other streams only store their system values. */
            int exported = input || output_stream == ExportStream;
            uint32_t system_value = has_value ? stream[body + len - 1u] : 0u;
            uint32_t *scalar = input || !exported ? NULL :
                               system_value == PS4_SV_RENDERTARGET_IDX ? &c.GsLayerOut :
                               system_value == PS4_SV_VIEWPORT_IDX ? &c.GsViewportOut :
                               system_value == PS4_SV_PRIMITIVE_ID ? &c.GsPrimitiveIdOut : NULL;
            uint32_t mask;
            IO_DECL *io;
            if (shape || len != 3u + input + has_value ||
                (input && stream[body + 2u] != layout.InputVertices) ||
                (has_value && exported && !scalar && system_value != PS4_SV_POSITION &&
                 system_value != PS4_SV_CLIP_DISTANCE &&
                 system_value != PS4_SV_CULL_DISTANCE &&
                 /* A value the VS wrote arrives like any other input. */
                 (!input || (opcode == SM4_OP_DCL_INPUT_SGV ?
                             system_value != PS4_SV_VERTEX_ID && system_value != PS4_SV_INSTANCE_ID :
                             system_value != PS4_SV_RENDERTARGET_IDX &&
                             system_value != PS4_SV_VIEWPORT_IDX))))
                goto bad_decl;
            r = stream[body + 2u + input];
            mask = (stream[body + 1u] >> 4) & 0xfu;
            if (r >= MAX_IO_REGS || !mask ||
                (stream[body + 1u] & ~0xf0u) != (input ? 0x00201002u : 0x00102002u))
                goto bad_decl;
            io = input ? &c.Inputs[r] : &c.Outputs[r];
            if (((input ? io->Mask : c.GsStreamOutputs[output_stream][r]) & mask) ||
                (has_value && exported && system_value == PS4_SV_POSITION &&
                 (mask != 0xfu || (!input && has_position))) ||
                (scalar && (*scalar || (mask & (mask - 1u)))))
                goto bad_decl;
            if (scalar)
                *scalar = 1u + r * 4u + (mask >> 1) - (mask >> 3);
            if (has_value && exported && !input && system_value == PS4_SV_POSITION)
                has_position = 1;
            io->Declared = 1;
            io->Mask |= mask;
            if (!input)
                c.GsStreamOutputs[output_stream][r] |= (uint8_t)mask;
            if (!exported)
                has_value = 0;
            if (has_value && system_value == PS4_SV_POSITION)
                io->SysVal = system_value;
            else if (has_value && !input && system_value == PS4_SV_CLIP_DISTANCE)
                io->ClipMask |= mask;
            else if (has_value && !input && system_value == PS4_SV_CULL_DISTANCE)
                io->CullMask |= mask;
        }
        else if (opcode == SM4_OP_DCL_TEMPS)
        {
            if (shape || len != 2u || has_temps || stream[body + 1u] > MAX_TEMPS)
                goto bad_decl;
            c.NumTemps = stream[body + 1u];
            has_temps = 1;
        }
        else if (opcode == SM4_OP_DCL_GLOBAL_FLAGS)
        {
            if (len != 1u || (shape & ~(1u << 11)))
                goto bad_decl;
        }
        else if (opcode == SM4_OP_SHADER_DATA)
        {
            /* The stage info reader bounded this explicit length. */
            len = stream[body + 1u];
        }
        else if (opcode != SM4_OP_DCL_INDEXABLE_TEMP && opcode != SM4_OP_DCL_INDEX_RANGE &&
                 opcode != SM4_OP_DCL_CONSTANT_BUFFER && opcode != SM4_OP_DCL_SAMPLER &&
                 opcode != SM4_OP_DCL_RESOURCE &&
                 opcode != SM5_OP_DCL_RESOURCE_RAW && opcode != SM5_OP_DCL_RESOURCE_STRUCTURED)
            break; /* The prescan reads the declarations skipped above. */
        body += len;
    }
    if (!has_position && !So)
        goto bad_decl;
    c.GsStaticEmit = point_gs_has_static_emits(stream, body, end,
                                                layout.MaxVertices);
    /* Allocation depends on the prescan. The signatures stay out of it: they
     * may name components that no declaration writes to the ring. */
    if (prescan_shader(&c, stream, 2u, end, NULL, 0u, NULL, 0u) != 0 ||
        allocate_registers(&c) != 0)
        goto fail;

    for (r = 0u; r < MAX_IO_REGS; ++r)
    {
        layout.InputMask[r] = (uint8_t)c.Inputs[r].Mask;
        for (ch = 0u; ch < 4u; ++ch)
        {
            layout.EsItemDwords += (c.Inputs[r].Mask >> ch) & 1u;
            scalars += (c.Outputs[r].Mask >> ch) & 1u;
            for (uint32_t s = 0u; s < PS4_GCN_SO_STREAMS; ++s)
                c.GsStreamDwords[s] += (c.GsStreamOutputs[s][r] >> ch) & 1u;
        }
    }
    for (r = 0u; r < PS4_GCN_SO_STREAMS; ++r)
    {
        layout.GsVertexDwords |= c.GsStreamDwords[r] << (8u * r);
        ring_dwords += c.GsStreamDwords[r];
    }
    /* The VGT needs a non-empty ES item even if the GS reads only system
     * values. Nothing writes or reads that DWORD. */
    if (!layout.EsItemDwords)
        layout.EsItemDwords = 1u;
    /* D3D11 limits one invocation to 1024 output scalars, which also bounds
     * the GSVS descriptor strides. Streams share registers but not ring space,
     * so the ring needs its own limit. */
    if (!scalars ||
        scalars * layout.MaxVertices > PS4_GCN_GS_MAX_OUTPUT_SCALARS ||
        ring_dwords * layout.MaxVertices > PS4_GCN_GS_MAX_RING_SCALARS)
        goto bad_decl;
    if (So)
        for (r = 0u; r < So->ComponentCount; ++r)
            if (!((c.GsStreamOutputs[So->Components[r].Stream][So->Components[r].Register] >>
                   So->Components[r].Component) & 1u))
            {
                ctx_fail(&c, "Stream %u does not write stream-output source o%u component %u",
                         So->Components[r].Stream, So->Components[r].Register, So->Components[r].Component);
                goto fail;
            }
    c.GsUserSgprs = c.ScratchDwords || gs_uses_descriptors(&c) ? PS4_GCN_GS_TABLE_USER_SGPRS : PS4_GCN_GS_USER_SGPRS;
    c.ScratchWaveSgpr = c.GsUserSgprs + 2u;
    emit_scratch_prologue(&c);

    for (uint32_t vertex = 0u; vertex < layout.InputVertices; ++vertex)
    {
        if (c.Layout != GCN_LAYOUT_FIXED)
        {
            emit_vop2_imm(&c, VOP2_LSHLREV_B32, gs_vertex_offset_vgpr(vertex), 2u, gs_vertex_offset_vgpr(vertex));
            continue;
        }
        emit_vop2_imm(&c, VOP2_LSHLREV_B32, c.ScratchAddr[0], 2u,
                      gs_vertex_offset_vgpr(vertex));
        item = 0u;
        for (r = 0u; r < MAX_IO_REGS; ++r)
            for (ch = 0u; ch < 4u; ++ch)
                if (layout.InputMask[r] & (1u << ch))
                    emit_point_ring_read(&c,
                                         (uint32_t)c.Inputs[r].GsVgprBase[vertex] + ch,
                                         c.ScratchAddr[0], c.ScratchAddr[1],
                                         item++ * 64u * 4u, 0u);
    }
    emit_waitcnt(&c, WAITCNT_VM0);
    emit_sop1(&c, SOP1_MOV_B32, GCN_SRC_M0, c.GsUserSgprs + 1u); /* Legacy GS wave ID. */
    /* The table has the PS layout, but nothing is passed inline. */
    if (c.CbSlots[0] != PS4_GCN_UNUSED_BINDING)
        load_srv_table(&c, SMRD_LOAD_DWORDX4, SGPR_CB0_ALIGNED, 0u);
    if (c.PersistentCb4Sgpr)
        load_srv_table(&c, SMRD_LOAD_DWORDX4, c.PersistentCb4Sgpr, PS4_PS_TBL_CB_EXT_BYTES);
    if (c.SamplerSlots[0] != PS4_GCN_UNUSED_BINDING)
        load_srv_table(&c, SMRD_LOAD_DWORDX4, SGPR_SAMP0_ALIGNED, PS4_PS_TBL_SAMP_DW(0u) * 4u);
    if (!c.GsStaticEmit)
    {
        emit_v_mov_imm(&c, c.GsEmitOrdinalVgpr, 0u);
        for (r = 0u; r < PS4_GCN_SO_STREAMS; ++r)
            if ((c.GsStreams & (1u << r)) && c.GsStreamEmitVgpr[r] != c.GsEmitOrdinalVgpr)
                emit_v_mov_imm(&c, c.GsStreamEmitVgpr[r], 0u);
    }
    if (c.UsesEarlyRet)
    {
        emit_sop1(&c, SOP1_MOV_B64, c.SgprLiveMask, GCN_SRC_EXEC_LO);
        emit_sop1(&c, SOP1_MOV_B64, c.SgprNotRetMask, GCN_SRC_EXEC_LO);
    }
    if (translate_range(&c, stream, body, c.MainEnd, 0) != 0 || c.CfDepth != 0u)
        goto fail;
    if (c.Failed)
        goto fail;
    if (c.UsesEarlyRet)
        emit_sop1(&c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, c.SgprLiveMask);
    if (c.UsesVolumeMipLoads)
    {
        ctx_fail(&c, "GS Texture3D loads support only mip 0");
        goto fail;
    }
    emit_sopp(&c, SOPP_SENDMSG, GS_MSG_DONE);
    emit_sopp(&c, SOPP_ENDPGM, 0);
    if (c.Failed)
        goto fail;
    if (compile_point_copy_vs(&c, layout.MaxVertices, layout.OutputPrimitive, OneLayer, CopyVs) != 0)
    {
        ctx_fail(&c, "Point GS copy VS: %s", CopyVs->ErrorMsg);
        goto fail;
    }
    finish_point_program(&c, Gs, PS4_GCN_STAGE_GS, c.GsUserSgprs);
    layout.OutputFlags = (c.GsLayerOut ? PS4_GCN_GS_WRITES_LAYER : 0u) |
                         (c.GsViewportOut ? PS4_GCN_GS_WRITES_VIEWPORT : 0u);
    layout.UsesPrimitiveId = c.GsReadsPrimitiveId;
    *Layout = layout;
    free_context(&c);
    return 0;

bad_decl:
    ctx_fail(&c, "Unsupported point GS declaration at DWORD %u", body);
    goto fail;
fail:
    free(c.Code);
    free_context(&c);
    snprintf(Gs->ErrorMsg, sizeof(Gs->ErrorMsg), "%s", c.ErrorMsg);
    plan_retry(&c, Attempt);
    return -1;
}

static int
compile_gs(const uint32_t *Code, uint32_t Dwords, const PS4_GCN_SO_DECL *So, uint32_t ExportStream,
           uint32_t OneLayer, PS4_GCN_POINT_GS_LAYOUT *Layout, PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs)
{
    GCN_ATTEMPT attempt = {GCN_FIRST_LAYOUT, 0u, 0};
    int result;

    do
    {
        attempt.Retry = 0;
        result = compile_gs_attempt(&attempt, Code, Dwords, So, ExportStream, OneLayer, Layout, Gs, CopyVs);
    } while (result != 0 && attempt.Retry);
    return result;
}

int
Ps4GcnCompileDxbcPointGs(const uint32_t *Code, uint32_t Dwords,
                        PS4_GCN_POINT_GS_LAYOUT *Layout, PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs)
{
    return compile_gs(Code, Dwords, NULL, 0u, 0u, Layout, Gs, CopyVs);
}

static int
compile_gs_raster_stream(const uint32_t *Code, uint32_t Dwords, uint32_t Stream, uint32_t OneLayer,
                         PS4_GCN_POINT_GS_LAYOUT *Layout, PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs)
{
    PS4_GCN_SIG_ENTRY in_sig[PS4_GCN_MAX_SIG_ENTRIES], out_sig[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t in_count, out_count, available, pos, length;
    const uint32_t *stream;
    uint32_t *copy, *tokens;
    int result = -1;

    if (Stream == 0u)
        return compile_gs(Code, Dwords, NULL, 0u, OneLayer, Layout, Gs, CopyVs);
    if (!Gs || !CopyVs || !Code || Dwords < 2u || Stream >= PS4_GCN_SO_STREAMS)
        return -1;
    memset(Gs, 0, sizeof(*Gs));
    memset(CopyVs, 0, sizeof(*CopyVs));
    copy = malloc((size_t)Dwords * sizeof(*copy));
    if (!copy)
        return -1;
    memcpy(copy, Code, (size_t)Dwords * sizeof(*copy));
    {
        GCN_CTX c = {0};

        if (extract_dxbc_streams(copy, Dwords, &stream, &available, in_sig, &in_count, out_sig, &out_count, &c) != 0 ||
            available < 2u || stream[1] > available)
        {
            snprintf(Gs->ErrorMsg, sizeof(Gs->ErrorMsg), "%s", c.Failed ? c.ErrorMsg : "Invalid GS token stream");
            goto done;
        }
    }
    /* Without stream output, only stream 0 reaches the rasterizer. The numbers mean nothing
     * else, so exchange the two streams. */
    tokens = copy + (stream - copy);
    for (pos = 2u; pos < tokens[1]; pos += length)
    {
        const uint32_t opcode = tokens[pos] & 0x7ffu;

        length = (tokens[pos] >> 24) & 0x7fu;
        if (!length && pos + 1u < tokens[1])
            length = tokens[pos + 1u];
        if (!length || length > tokens[1] - pos)
        {
            snprintf(Gs->ErrorMsg, sizeof(Gs->ErrorMsg), "Invalid GS instruction length at DWORD %u", pos);
            goto done;
        }
        if ((opcode == SM5_OP_DCL_STREAM || opcode == SM5_OP_EMIT_STREAM || opcode == SM5_OP_CUT_STREAM ||
             opcode == SM5_OP_EMITTHENCUT_STREAM) && length == 3u)
        {
            uint32_t *number = &tokens[pos + 2u];

            *number = *number == 0u ? Stream : *number == Stream ? 0u : *number;
        }
    }
    result = compile_gs(copy, Dwords, NULL, 0u, OneLayer, Layout, Gs, CopyVs);
done:
    free(copy);
    return result;
}

int
Ps4GcnCompileDxbcGsRasterStream(const uint32_t *Code, uint32_t Dwords, uint32_t Stream,
                               PS4_GCN_POINT_GS_LAYOUT *Layout, PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs)
{
    return compile_gs_raster_stream(Code, Dwords, Stream, 0u, Layout, Gs, CopyVs);
}

int
Ps4GcnCompileDxbcGsLayer(const uint32_t *Code, uint32_t Dwords, uint32_t Stream, uint32_t Layer,
                         PS4_GCN_PROGRAM *CopyVs)
{
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM gs = {0};
    int result;

    if (Layer == UINT32_MAX)
        return -1;
    result = compile_gs_raster_stream(Code, Dwords, Stream, Layer + 1u, &layout, &gs, CopyVs);
    if (result == 0 && !(layout.OutputFlags & PS4_GCN_GS_WRITES_LAYER))
    {
        Ps4GcnFreeProgram(CopyVs);
        result = -1;
    }
    Ps4GcnFreeProgram(&gs);
    return result;
}

int
Ps4GcnCompileDxbcGsStreamOutput(const uint32_t *Code, uint32_t Dwords,
                               const PS4_GCN_SO_ENTRY *SoEntries, uint32_t SoEntryCount,
                               const uint32_t *SoStrideBytes, uint32_t SoStrideCount,
                               uint32_t RasterizedStream, PS4_GCN_POINT_GS_LAYOUT *Layout,
                               PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs)
{
    PS4_GCN_SO_DECL decl;

    if (!Gs || (RasterizedStream >= PS4_GCN_SO_STREAMS && RasterizedStream != UINT32_MAX))
        return -1;
    if (Ps4GcnBuildSoDecl(SoEntries, SoEntryCount, SoStrideBytes, SoStrideCount, &decl))
    {
        memset(Gs, 0, sizeof(*Gs));
        snprintf(Gs->ErrorMsg, sizeof(Gs->ErrorMsg), "Invalid stream-output declaration or stride");
        return -1;
    }
    /* Stream 0 keeps its exports when nothing is rasterized, like radeonsi. */
    return compile_gs(Code, Dwords, &decl, RasterizedStream == UINT32_MAX ? 0u : RasterizedStream, 0u,
                      Layout, Gs, CopyVs);
}

static int
hs_layout_valid(const PS4_GCN_TESS_LAYOUT *layout, const PS4_GCN_ADVANCED_STAGE_INFO *info)
{
    uint32_t r;

    if (layout->InputControlPoints != info->InputControlPoints ||
        layout->OutputControlPoints != info->OutputControlPoints ||
        (!info->HasControlPointPhase && info->InputControlPoints != info->OutputControlPoints) ||
        !tess_slots_valid(layout->Ls.InputMask, layout->Ls.Slot, layout->Ls.VertexBytes) ||
        !tess_slots_valid(layout->PointMask, layout->PointSlot, layout->PointBytes) ||
        !tess_slots_valid(layout->HsPointMask, layout->HsPointSlot, layout->HsPointBytes) ||
        !tess_slots_valid(layout->PatchMask, layout->PatchSlot, layout->PatchBytes) ||
        layout->TessDomain != info->TessDomain || layout->FactorDwords != info->TessDomain * 2u)
        return 0;
    for (r = 0u; r < MAX_IO_REGS; ++r)
        if ((info->ControlPointMask[r] & ~layout->Ls.InputMask[r]) ||
            (info->OutputPointReadMask[r] & ~layout->HsPointMask[r]) ||
            (layout->HsPointMask[r] & ~info->ControlPointOutputMask[r]) ||
            (layout->PatchMask[r] & ~info->PatchConstantMask[r]) ||
            (layout->PointMask[r] & ~(info->HasControlPointPhase ? info->ControlPointOutputMask[r] :
                                                                   layout->Ls.InputMask[r])))
            return 0;
    return 1;
}

/* The next phase at or after *position. Zero at the end of the shader, whose
 * instruction lengths the stage info reader has checked. */
static int
next_hs_phase(const uint32_t *stream, uint32_t *position, HS_PHASE *phase)
{
    const uint32_t end = stream[1];
    uint32_t pos = *position;

    phase->Kind = HS_PHASE_NONE;
    phase->Begin = pos;
    while (pos < end)
    {
        const uint32_t opcode = stream[pos] & 0x7ffu;
        const uint32_t length = (stream[pos] >> 24) & 0x7fu;
        const HS_PHASE_KIND kind = opcode == SM5_OP_HS_CONTROL_POINT_PHASE ? HS_PHASE_CONTROL_POINT :
                                   opcode == SM5_OP_HS_FORK_PHASE ? HS_PHASE_FORK :
                                   opcode == SM5_OP_HS_JOIN_PHASE ? HS_PHASE_JOIN : HS_PHASE_NONE;

        if (kind != HS_PHASE_NONE)
        {
            if (phase->Kind != HS_PHASE_NONE)
                break;
            phase->Kind = kind;
            phase->Begin = pos + 1u;
        }
        pos += length ? length : stream[pos + 1u];
    }
    phase->End = *position = pos;
    return phase->Kind != HS_PHASE_NONE;
}

static void
clear_idx_temps(GCN_CTX *c)
{
    free(c->IdxTemps);
    c->IdxTemps = NULL;
    c->IdxTempCount = 0u;
}

/* Every phase has its own declarations and temporaries. */
static int
scan_hs_phase(GCN_CTX *c, const uint32_t *stream, const HS_PHASE *phase, const PS4_GCN_ADVANCED_STAGE_INFO *info)
{
    uint32_t i, vgpr = c->HsIdxTempBase;

    memset(c->TessInputs, 0, sizeof(c->TessInputs));
    memset(c->Outputs, 0, sizeof(c->Outputs));
    clear_idx_temps(c);
    c->TessReadsPrimitiveId = c->HsReadsPointId = c->HsReadsInstanceId = 0u;
    c->NumTemps = 0u;
    c->UsesEarlyRet = 0u;
    c->HsInstanceCount = 1u;
    c->HsPhase = phase->Kind;
    c->CachedCbSlot = UINT32_MAX;
    if (prescan_shader(c, stream, phase->Begin, phase->End, NULL, 0u, NULL, 0u) != 0)
        return -1;
    for (i = 0u; i < MAX_IO_REGS; ++i)
    {
        IO_DECL *input = &c->TessInputs[TESS_INPUT_PATCH][i];

        c->Outputs[i].VgprBase = c->Outputs[i].Declared ?
            (int)hs_output_vgpr(c, hs_in_patch_phase(c) ? info->PatchConstantMask : info->ControlPointOutputMask, i) :
            -1;
        if (input->Mask & ~info->PatchConstantMask[i])
        {
            ctx_fail(c, "No hull shader phase writes the patch constant register %u that a phase reads", i);
            return -1;
        }
        input->VgprBase = input->Declared ? (int)hs_output_vgpr(c, info->PatchConstantMask, i) : -1;
    }
    for (i = 0u; i < c->IdxTempCount; ++i)
        if (c->IdxTemps[i].Declared && c->Layout == GCN_LAYOUT_SCRATCH)
        {
            c->IdxTemps[i].InScratch = 1;
            c->IdxTemps[i].ScratchOffset = vgpr;
            vgpr += (c->IdxTemps[i].Count + 1u) * c->IdxTemps[i].Comps * 4u;
        }
        else if (c->IdxTemps[i].Declared)
        {
            c->IdxTemps[i].VgprBase = vgpr;
            vgpr += c->IdxTemps[i].Count * c->IdxTemps[i].Comps;
        }
    return 0;
}

static int
translate_hs_phase(GCN_CTX *c, const uint32_t *stream, const HS_PHASE *phase)
{
    for (c->HsInstanceId = 0u; c->HsInstanceId < c->HsInstanceCount; ++c->HsInstanceId)
    {
        if (c->UsesEarlyRet)
        {
            emit_sop1(c, SOP1_MOV_B64, c->SgprLiveMask, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, c->SgprNotRetMask, GCN_SRC_EXEC_LO);
        }
        if (translate_range(c, stream, phase->Begin, phase->End, 1) != 0)
            return -1;
        if (c->CfDepth != 0u)
        {
            ctx_fail(c, "Unterminated control flow in a hull shader phase");
            return -1;
        }
        if (c->UsesEarlyRet)
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, c->SgprLiveMask);
    }
    return 0;
}

static uint32_t
count_registers(const uint8_t mask[MAX_IO_REGS])
{
    uint32_t i, count = 0u;

    for (i = 0u; i < MAX_IO_REGS; ++i)
        count += mask[i] != 0u;
    return count;
}

static int
compile_hs_attempt(GCN_ATTEMPT *Attempt, const uint32_t *Code, uint32_t Dwords,
                   const PS4_GCN_TESS_LAYOUT *Layout, PS4_GCN_PROGRAM *Hs)
{
    GCN_CTX c = {0};
    PS4_GCN_ADVANCED_STAGE_INFO info;
    PS4_GCN_SIG_ENTRY in_sig[PS4_GCN_MAX_SIG_ENTRIES], out_sig[PS4_GCN_MAX_SIG_ENTRIES];
    HS_PHASE phase;
    uint32_t in_count, out_count, available, position, decls_end, temps = 0u, early_ret = 0u, skip, i;
    const uint32_t *stream;

    if (!Hs)
        return -1;
    memset(Hs, 0, sizeof(*Hs));
    memset(c.ParamRegMap, 0xff, sizeof(c.ParamRegMap));
    memset(c.CbSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.CbSlots));
    memset(c.SrvSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.SrvSlots));
    memset(c.SamplerSlots, PS4_GCN_UNUSED_BINDING, sizeof(c.SamplerSlots));
    if (!Layout || !Code || Dwords < 2u ||
        extract_dxbc_streams(Code, Dwords, &stream, &available, in_sig, &in_count, out_sig, &out_count, &c) ||
        Ps4GcnReadAdvancedStageInfo(stream, available, &info) || info.ShaderType != 3u)
    {
        ctx_fail(&c, "Invalid hull shader");
        goto fail;
    }
    if (!hs_layout_valid(Layout, &info))
    {
        ctx_fail(&c, "The tessellation layout does not belong to this hull shader");
        goto fail;
    }
    c.Stage = PS4_GCN_STAGE_HS;
    c.Layout = Attempt->Layout;
    c.FlowVgprs = Attempt->FlowVgprs;
    c.TessLayout = Layout;
    c.ScratchWaveSgpr = SGPR_HS_FACTOR_OFFSET + 1u;

    /* Declarations in front of the first phase belong to all of them. */
    position = 2u;
    next_hs_phase(stream, &position, &phase);
    decls_end = phase.Kind == HS_PHASE_NONE ? position : phase.Begin - 1u;
    if (prescan_shader(&c, stream, 2u, decls_end, NULL, 0u, NULL, 0u) != 0)
        goto fail;
    for (position = decls_end; next_hs_phase(stream, &position, &phase);)
    {
        uint32_t idx_temps = 0u;

        if (scan_hs_phase(&c, stream, &phase, &info) != 0)
            goto fail;
        for (i = 0u; i < c.IdxTempCount; ++i)
            if (c.IdxTemps[i].Declared)
                idx_temps += (c.IdxTemps[i].Count + c.IdxTemps[i].InScratch) * c.IdxTemps[i].Comps;
        if (temps < c.NumTemps)
            temps = c.NumTemps;
        if (c.HsIdxTempVgprs < idx_temps)
            c.HsIdxTempVgprs = idx_temps;
        early_ret |= c.UsesEarlyRet;
    }
    if (c.LabelCount || c.UsesKill)
    {
        ctx_fail(&c, "Hull shader subroutines and discard are not supported");
        goto fail;
    }
    for (i = 0u; i < Layout->FactorDwords; ++i)
        if (!c.HsFactor[i])
        {
            ctx_fail(&c, "The hull shader does not write tess factor %u", i);
            goto fail;
        }
    clear_idx_temps(&c);
    c.NumTemps = temps;
    c.UsesEarlyRet = early_ret;
    c.HsOutputRegisters = count_registers(info.PatchConstantMask);
    i = count_registers(info.ControlPointOutputMask);
    if (c.HsOutputRegisters < i)
        c.HsOutputRegisters = i;
    if (allocate_registers(&c) != 0)
        goto fail;

    emit_hs_prologue(&c);
    position = decls_end;
    if (info.HasControlPointPhase)
    {
        next_hs_phase(stream, &position, &phase); /* The stage info reader allows it only in front. */
        if (scan_hs_phase(&c, stream, &phase, &info) != 0)
            goto fail;
        for (i = 0u; i < count_registers(info.ControlPointOutputMask) * 4u; ++i)
            emit_v_mov_imm(&c, c.HsOutputVgprBase + i, 0u);
        if (translate_hs_phase(&c, stream, &phase) != 0)
            goto fail;
    }
    emit_hs_point_outputs(&c, !info.HasControlPointPhase);
    emit_hs_point_lds(&c);

    /* The lane of control point 0 runs every fork and join phase of its patch. */
    emit_vop3(&c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(c.HsPointIdVgpr), 0u, 0u, 0u, 0u);
    emit_sop1(&c, SOP1_AND_SAVEEXEC_B64, SGPR_SCRATCH0, GCN_SRC_VCC_LO);
    skip = emit_sopp(&c, SOPP_CBRANCH_EXECZ, 0);
    for (i = 0u; i < count_registers(info.PatchConstantMask) * 4u; ++i)
        emit_v_mov_imm(&c, c.HsOutputVgprBase + i, 0u);
    while (next_hs_phase(stream, &position, &phase))
        if (scan_hs_phase(&c, stream, &phase, &info) != 0 || translate_hs_phase(&c, stream, &phase) != 0)
            goto fail;
    emit_hs_patch_outputs(&c, info.PatchConstantMask);
    patch_branch(&c, skip, c.CodeLen);
    emit_sopp(&c, SOPP_ENDPGM, 0);
    if (c.Failed)
        goto fail;
    finish_point_program(&c, Hs, PS4_GCN_STAGE_HS, 16u);
    Hs->PgmRsrc2 |= PS4_PGM_RSRC2_OC_LDS_EN;
    free_context(&c);
    return 0;

fail:
    free(c.Code);
    free_context(&c);
    snprintf(Hs->ErrorMsg, sizeof(Hs->ErrorMsg), "%s",
             c.ErrorMsg[0] ? c.ErrorMsg : "Hull shader compilation failed");
    plan_retry(&c, Attempt);
    return -1;
}

int
Ps4GcnCompileDxbcHs(const uint32_t *Code, uint32_t Dwords, const PS4_GCN_TESS_LAYOUT *Layout,
                    PS4_GCN_PROGRAM *Hs)
{
    GCN_ATTEMPT attempt = {GCN_FIRST_LAYOUT, 0u, 0};
    int result;

    do
    {
        attempt.Retry = 0;
        result = compile_hs_attempt(&attempt, Code, Dwords, Layout, Hs);
    } while (result != 0 && attempt.Retry);
    return result;
}
