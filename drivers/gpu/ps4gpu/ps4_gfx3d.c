/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD GFX7 / GCN 1.1 (Sea Islands / Liverpool / Gladius) native
 *              3D graphics pipeline, MEC compute shader dispatcher, and
 *              hardware rasterizer + compute smoke test
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4_gfx7.h"
#include "ps4_gfx3d.h"
#include "ps4_gcn_shaders.h"
#include "ps4_gfx7_msaa_probe_address.h"
#include "ps4_gfx7_advanced_probe_shaders.h"
#include "ps4_gfx7_geometry_gs_probe.h"
#include "ps4_gfx7_so_slots_probe.h"
#include "ps4_gfx7_gs_so_probe.h"
#include "ps4_gfx7_tess_probe.h"
#include "ps4_gfx7_tess_gs_probe.h"
#include "ps4_vs_srv_probe_shaders.h"
#include "ps4_vs_so_dxbc_probe.h"
#include "ps4_log.h"
#include <ps4/ps4gpu_model.h>
#include <ps4/ps4gfx7_mip.h>
#include <ps4/ps4gfx7_bc.h>

#define NDEBUG
#include <debug.h>

/* Vertex shader multiplies vertex_id by 48 bytes (sizeof(PS4GPU_VERTEX)) */
C_ASSERT(sizeof(PS4GPU_VERTEX) == 48);
C_ASSERT(sizeof(PS4_WDDM_3D_CMD) == 4376);
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, VsSrvs) == FIELD_OFFSET(PS4_WDDM_3D_CMD, Mrt));
C_ASSERT((PS4_3D_VS_SRV_PATCH_OFFSET(0) & 7UL) == 0);
C_ASSERT(PS4_3D_MAX_RTVS == PS4GPU_MRT_MAX_TARGETS);
C_ASSERT((PS4_3D_MRT_PATCH_OFFSET(0) & 7) == 0);
C_ASSERT((PS4_3D_GS_MRT_PATCH_OFFSET(0) & 7) == 0);
C_ASSERT(sizeof(PS4_WDDM_3D_CMD) == 4376);
C_ASSERT((PS4_3D_CS_COUNTER_PATCH_OFFSET(0) & 7) == 0);
C_ASSERT(PS4_3D_CS_TBL_COUNTER_OFFSET + PS4_3D_MAX_CS_UAVS * 16 == PS4_3D_CS_TBL_CB_EXT_OFFSET);
C_ASSERT(PS4_3D_CS_TBL_CB_EXT_OFFSET + (PS4_3D_MAX_PS_CBS - 4UL) * 16UL ==
         PS4_3D_CS_TBL_SAMP_EXT_OFFSET);
C_ASSERT(PS4_3D_CS_TBL_SAMP_EXT_OFFSET + (PS4_3D_MAX_PS_SAMPLERS - 4UL) * 16UL ==
         PS4_3D_CS_TBL_SRV_EXT_OFFSET);
C_ASSERT(PS4_3D_CS_TBL_SRV_EXT_OFFSET + (PS4_3D_MAX_PS_SRVS - 8UL) * 32UL ==
         PS4_3D_CS_TBL_DIM_EXT_OFFSET);
C_ASSERT(PS4_3D_CS_TBL_DIM_EXT_OFFSET + (PS4_3D_MAX_PS_SRVS - 8UL) * 16UL ==
         PS4_3D_CS_TBL_SIZE);
C_ASSERT((sizeof(PS4_3D_RTV_BINDING) & 7) == 0);

/* ============================================================================
 * Constants & Buffer Layout
 * ============================================================================ */

#define PS4_PCI_DEV_GLADIUS                 PS4GPU_PCI_DEVICE_GLADIUS

#define PS4_GFX3D_IB_SLOT_DWORDS            (PS4_GFX3D_IB_SLOT_BYTES / sizeof(ULONG))
#define PS4_GFX3D_STORE_PROBE_CP_VALUE      0x51A7C0DEUL
#define PS4_GFX3D_STORE_PROBE_WB_VALUE      0xC0117A01UL

#define PS4_GFX3D_VBO_CLEAR_OFFSET          0x0000UL
#define PS4_GFX3D_VBO_DRAW_OFFSET           0x0100UL /* 256-byte aligned after 3 clear verts */
#define PS4_GFX3D_VBO_MVP_OFFSET            0x0F00UL /* 64-byte column-major 4x4 float MVP */

C_ASSERT(PS4_GFX3D_VBO_DRAW_OFFSET + (PS4GPU_GFX3D_MAX_VERTICES * sizeof(PS4GPU_VERTEX)) <= PS4_GFX3D_VBO_MVP_OFFSET);
C_ASSERT(PS4_GFX3D_VBO_MVP_OFFSET + (16UL * sizeof(float)) <= PS4_GFX3D_VBO_SLOT_BYTES);
C_ASSERT(PS4_GCN_VS_COLOR_MVP_OFFSET + sizeof(Ps4GcnVsColorMvp) <= PS4_GCN_VS_TEX_MVP_OFFSET);
C_ASSERT(PS4_GCN_VS_TEX_MVP_OFFSET + sizeof(Ps4GcnVsTexMvp) <= PS4_GCN_CS_CLEAR_RAW_OFFSET);
C_ASSERT(PS4_GCN_CS_CLEAR_RAW_OFFSET + sizeof(Ps4GcnCsClearRaw) <= PS4_GCN_CS_CLEAR_TYPED_BUF_OFFSET);
C_ASSERT(PS4_GCN_CS_CLEAR_TYPED_BUF_OFFSET + sizeof(Ps4GcnCsClearTypedBuf) <= PS4_GCN_CS_CLEAR_IMG_OFFSET);
C_ASSERT(PS4_GCN_CS_CLEAR_IMG_OFFSET + sizeof(Ps4GcnCsClearImg) <= PS4_GCN_CS_CLEAR_IMG_DA_OFFSET);
C_ASSERT(PS4_GCN_CS_CLEAR_IMG_DA_OFFSET + sizeof(Ps4GcnCsClearImgDa) <= PS4_GCN_CS_CLEAR_IMG_1D_DA_OFFSET);
C_ASSERT(PS4_GCN_CS_CLEAR_IMG_1D_DA_OFFSET + sizeof(Ps4GcnCsClearImg1dDa) <= PS4_GCN_PS_VOLUME_BLIT_OFFSET);
C_ASSERT(PS4_GCN_PS_VOLUME_BLIT_OFFSET + sizeof(Ps4GcnPsVolumeBlit) <= PS4_GCN_CS_STORE_PROBE_OFFSET);
C_ASSERT(PS4_GCN_CS_STORE_PROBE_OFFSET + sizeof(Ps4GcnCsStoreProbe) <= PS4_GCN_CS_STATS_PROBE_OFFSET);
C_ASSERT(PS4_GCN_CS_STATS_PROBE_OFFSET + sizeof(Ps4GcnCsStatsProbe) <= PS4_GCN_CS_OCCLUSION_PROBE_OFFSET);
C_ASSERT(PS4_GCN_CS_OCCLUSION_PROBE_OFFSET + sizeof(Ps4GcnCsOcclusionProbe) <= PS4_GCN_VS_OCCLUSION_PROBE_OFFSET);
C_ASSERT(PS4_GCN_VS_OCCLUSION_PROBE_OFFSET + sizeof(Ps4GcnVsOcclusionProbe) <= PS4_GCN_PS_OCCLUSION_PROBE_OFFSET);
C_ASSERT(PS4_GCN_PS_OCCLUSION_PROBE_OFFSET + sizeof(Ps4GcnPsOcclusionProbe) <= PS4_GCN_CS_RESOLVE4_OFFSET);
C_ASSERT(PS4_GCN_CS_RESOLVE4_OFFSET + sizeof(Ps4GcnCsResolve4) <= PS4_GCN_CS_RESOLVE8_OFFSET);
C_ASSERT(PS4_GCN_CS_RESOLVE8_OFFSET + sizeof(Ps4GcnCsResolve8) <= PS4_GCN_CS_MSAA_SAMPLE_OFFSET);
C_ASSERT(PS4_GCN_CS_MSAA_SAMPLE_OFFSET + sizeof(Ps4GcnCsMsaaSample) <= PS4_GCN_CS_FMASK_SAMPLE_OFFSET);
C_ASSERT(PS4_GCN_CS_FMASK_SAMPLE_OFFSET + sizeof(Ps4GcnCsFmaskSample) <= PS4_GCN_CS_SRGB_RESOLVE_OFFSET);
C_ASSERT(PS4_GCN_CS_SRGB_RESOLVE_OFFSET + sizeof(Ps4GcnCsSrgbResolve) <= PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET);
C_ASSERT(PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET + sizeof(Ps4GcnPsMsaaIntegerClear) <= PS4_GCN_VS_SO_PROBE_OFFSET);
C_ASSERT(PS4_GCN_VS_SO_PROBE_OFFSET + sizeof(Ps4GcnVsSoProbe) <= PS4_GCN_CS_MSAA_ARRAY_OFFSET);
C_ASSERT(PS4_GCN_CS_MSAA_ARRAY_OFFSET + sizeof(Ps4GcnCsMsaaArraySample) <= PS4_GCN_VS_SO_DXBC_PROBE_OFFSET);
C_ASSERT(PS4_GCN_VS_SO_DXBC_PROBE_OFFSET + sizeof(Ps4GcnVsSoDxbcProbe) <= PS4_GCN_CS_FMASK_ARRAY_OFFSET);
C_ASSERT(PS4_GCN_CS_FMASK_ARRAY_OFFSET + sizeof(Ps4GcnCsFmaskArraySample) <= PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET);
C_ASSERT(PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET + sizeof(Ps4GcnPsMsaaIntegerDraw) <= PS4_GCN_VS_SO_SLOTS_PROBE_OFFSET);
C_ASSERT(PS4_GCN_VS_SO_SLOTS_PROBE_OFFSET + sizeof(Ps4SoSlotsProbeVsCode) <= PS4_GCN_PS_MSAA_INTEGER32_CLEAR_OFFSET);
C_ASSERT(PS4_GCN_PS_MSAA_INTEGER32_CLEAR_OFFSET + sizeof(Ps4GcnPsMsaaInteger32Clear) <= PS4_GFX3D_SHADER_BO_BYTES);
C_ASSERT(PS4_3D_VS_SO_SLOTS_DESC_OFFSET >= PS4_3D_VS_TBL_SIZE);
C_ASSERT(PS4_WDDM_3D_SLOT_VS_TBL_OFF + PS4_3D_VS_SO_SLOTS_DESC_OFFSET + 4 * 16 <= PS4_WDDM_3D_SLOT_PS_TBL_OFF);
C_ASSERT(PS4_VS_SO_DXBC_DESC_OFFSET >= PS4_3D_VS_TBL_META_OFFSET + 8 * sizeof(ULONG));
C_ASSERT(PS4_VS_SO_DXBC_DESC_OFFSET + 4 * sizeof(ULONG) <= PS4_3D_VS_TBL_SIZE);
C_ASSERT(PS4_3D_CS_TBL_SRV_OFFSET / sizeof(ULONG) == 0x10);
C_ASSERT(PS4_3D_CS_TBL_UAV_OFFSET / sizeof(ULONG) == 0x80);
C_ASSERT(PS4_3D_CS_TBL_UAV_DIM_OFFSET / sizeof(ULONG) == 0xC0);
C_ASSERT(PS4_3D_PS_TBL_SAMP_EXT_OFFSET + (PS4_3D_MAX_PS_SAMPLERS - 4UL) * 16UL ==
         PS4_3D_PS_TBL_SRV_EXT_OFFSET);
C_ASSERT(PS4_3D_PS_TBL_SRV_EXT_OFFSET + (PS4_3D_MAX_PS_SRVS - 8UL) * 32UL ==
         PS4_3D_PS_TBL_DIM_EXT_OFFSET);
C_ASSERT(PS4_3D_PS_TBL_DIM_EXT_OFFSET + (PS4_3D_MAX_PS_SRVS - 8UL) * 16UL ==
         PS4_3D_PS_TBL_SIZE);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SIZE <= PS4_WDDM_3D_SLOT_PS_UAV_OFF);
C_ASSERT(PS4_WDDM_3D_SLOT_SCRATCH_OFF + 0x100UL <= PS4_3D_GS_TBL_OFFSET);
C_ASSERT(PS4_3D_GS_TBL_OFFSET + PS4_3D_PS_TBL_SIZE <= PS4_3D_VS_TBL_VB_EXT_OFFSET);
C_ASSERT(sizeof(PS4_3D_GS_BINDING_MAP) == 48);
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, CopyWidth) == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsBindings) + 48);
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, DstBottom) == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsBindings) + 44);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_VOLUME_OFFSET ==
         PS4_WDDM_3D_SLOT_VOLUME_DATA_OFF);
C_ASSERT(PS4_WDDM_3D_SLOT_CS_TBL_OFF + PS4_3D_CS_TBL_VOLUME_OFFSET ==
         PS4_WDDM_3D_SLOT_VOLUME_DATA_OFF);
C_ASSERT(PS4_WDDM_3D_SLOT_VOLUME_IB_OFF + PS4_WDDM_3D_SLOT_MIN_BYTES <= PS4_GFX3D_IB_SLOT_BYTES);

#define PS4_GFX3D_MAX_DIM                   8192UL
#define PS4_WDDM_RASTER_MAX_DIM             16384UL
#define PS4_GFX3D_MAX_COMPUTE_ELEMENTS      (64UL * 1024UL * 1024UL)
#define PS4_GFX3D_FENCE_TIMEOUT_MS          1000UL

#define PS4_GFX3D_TILE_DEPTH_1D             5UL /* GB_TILE_MODE5: ARRAY_1D_TILED_THIN1 + DEPTH_MICRO_TILING */
#define PS4_GFX3D_TILE_LINEAR_ALIGNED       8UL
#define PS4_GFX3D_TILE_THIN_1D              13UL /* GB_TILE_MODE13: ARRAY_1D_TILED_THIN1, thin microtiles */
#define PS4_GFX3D_TILE_LINEAR_GENERAL       31UL

#define mmTA_BC_BASE_ADDR                   0xA020UL /* gfx7: 0x028080 */
#define mmTA_CS_BC_BASE_ADDR                 0xC380UL /* gfx7: 0x030E00 */

C_ASSERT(2UL * PS4_3D_MAX_PS_SAMPLERS * 4UL * sizeof(ULONG) <= PS4_WDDM_BORDER_TABLE_BYTES);
C_ASSERT((PS4_WDDM_3D_SLOT_IB_OFF & (PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) == 0);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_VOLUME_OFFSET +
         PS4_3D_VOLUME_TABLE_SIZE == PS4_3D_VS_TBL_VB_EXT_OFFSET);
C_ASSERT(PS4_3D_VS_SRV_TABLE_OFFSET + PS4_3D_VS_SRV_TABLE_BYTES <=
         PS4_3D_VS_TBL_VB_EXT_OFFSET);
C_ASSERT(PS4_3D_VS_TBL_VB_EXT_OFFSET +
         PS4_3D_EXTENDED_VBS * sizeof(PS4_3D_BUFFER_BINDING) ==
         PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET);
C_ASSERT(PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET +
         PS4_3D_EXTENDED_VBS * sizeof(ULONG) < PS4_WDDM_3D_SLOT_VOLUME_IB_OFF);
C_ASSERT(PS4_3D_VS_SRV_TABLE_OFFSET + PS4_3D_VS_SRV_TABLE_BYTES <=
         PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF);
C_ASSERT((PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF & (PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) == 0);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_UAV_OFF < PS4_WDDM_3D_SLOT_IB_OFF);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_UAV_OFF + PS4_3D_MAX_CS_UAVS * 32UL <= PS4_WDDM_3D_SLOT_PS_UAV_IB_OFF);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_UAV_IB_OFF + PS4_WDDM_BORDER_TABLE_BYTES +
         PS4_WDDM_3D_SLOT_MIN_BYTES <= PS4_GFX3D_IB_SLOT_BYTES);
C_ASSERT(PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF + PS4_WDDM_BORDER_TABLE_BYTES +
         PS4_WDDM_3D_SLOT_MIN_BYTES <= PS4_GFX3D_IB_SLOT_BYTES);
C_ASSERT((PS4_WDDM_3D_SLOT_VOLUME_IB_OFF & (PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) == 0);
C_ASSERT(PS4_WDDM_3D_SLOT_VOLUME_IB_OFF + PS4_WDDM_BORDER_TABLE_BYTES +
         PS4_WDDM_3D_SLOT_MIN_BYTES <= PS4_GFX3D_IB_SLOT_BYTES);
C_ASSERT(PS4_3D_VS_TBL_SCRATCH >= PS4_3D_VS_SO_SLOTS_DESC_OFFSET + 4 * 16 &&
         PS4_3D_VS_TBL_SCRATCH >= PS4_3D_VS_TBL_SIZE &&
         PS4_3D_VS_TBL_SCRATCH + 16 <= PS4_WDDM_3D_SLOT_PS_TBL_OFF);
C_ASSERT(PS4_3D_PS_TBL_SCRATCH >= PS4_3D_PS_TBL_SIZE &&
         PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SCRATCH + 16 <= PS4_WDDM_3D_SLOT_PS_UAV_OFF &&
         PS4_3D_GS_TBL_OFFSET + PS4_3D_PS_TBL_SCRATCH + 16 <= PS4_3D_VS_TBL_VB_EXT_OFFSET &&
         PS4_3D_TESS_HS_TBL_OFFSET + PS4_3D_PS_TBL_SCRATCH + 16 <= PS4_3D_TESS_HS_VOLUMES);
C_ASSERT(PS4_3D_CS_TBL_SCRATCH >= PS4_3D_CS_TBL_SIZE &&
         PS4_WDDM_3D_SLOT_CS_TBL_OFF + PS4_3D_CS_TBL_SCRATCH + 16 <= PS4_WDDM_3D_SLOT_VOLUME_DATA_OFF);
/* ps4_3d_srv_table.h repeats these offsets, because the shader compiler uses it. */
C_ASSERT(PS4_3D_SRV_EXT_BASE == PS4_WDDM_3D_SLOT_IB_OFF);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SRV_BLOCK == PS4_3D_SRV_EXT_BASE);
C_ASSERT(PS4_3D_GS_TBL_OFFSET + PS4_3D_GS_TBL_SRV_BLOCK == PS4_3D_SRV_EXT_GS_BASE);
C_ASSERT(PS4_3D_SRV_BASE_SLOTS == PS4_3D_MAX_PS_SRVS);
C_ASSERT(PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SIZE <= PS4_3D_TESS_HS_TBL_OFFSET - PS4_3D_TESS_DS_TBL_OFFSET);
C_ASSERT(PS4_3D_VS_TBL_SIZE <= PS4_WDDM_3D_SLOT_PS_TBL_OFF);
C_ASSERT(PS4_3D_VS_SO_SLOTS_DESC_OFFSET + 4 * 16 <= PS4_3D_TESS_HS_TBL_OFFSET - PS4_3D_TESS_DS_TBL_OFFSET);
C_ASSERT(PS4_3D_TESS_HS_TBL_OFFSET + PS4_3D_PS_TBL_SIZE <= PS4_3D_TESS_HS_VOLUMES);
C_ASSERT(PS4_3D_TESS_VOLUME_BYTES == PS4_3D_VOLUME_TABLE_SIZE);
C_ASSERT(PS4_3D_TESS_DS_TBL_OFFSET + PS4_3D_VS_TBL_SRV_BLOCK == PS4_3D_TESS_DS_BLOCK);
C_ASSERT((PS4_3D_TESS_DS_TBL_OFFSET & 255UL) == 0 && (PS4_3D_TESS_HS_TBL_OFFSET & 255UL) == 0 &&
         (PS4_3D_TESS_TBL_END & (PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) == 0 &&
         (PS4_3D_TESS_VOLUME_END & (PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) == 0);
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, Tess) + sizeof(PS4_3D_TESS_DRAW) <= FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs));
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, TessGs.GsSo) == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo) &&
         FIELD_OFFSET(PS4_WDDM_3D_CMD, TessGs.GsSo.Geometry) == FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs));
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, Mrt) + sizeof(PS4_3D_MRT_DRAW) <= FIELD_OFFSET(PS4_WDDM_3D_CMD, TessTail.Tess));
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, GsMrt.Mrt) + sizeof(PS4_3D_MRT_DRAW) <=
         FIELD_OFFSET(PS4_WDDM_3D_CMD, HighTess));
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, TessTail.Tess) + sizeof(PS4_3D_TESS_DRAW) <=
         FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs));
C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, TessGs.Tess) + sizeof(PS4_3D_TESS_DRAW) <=
         FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs));
C_ASSERT((PS4_3D_SRV_EXT_VS_FRAME & 255UL) == 0 &&
         (PS4_3D_SRV_EXT_END & (PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) == 0);
C_ASSERT((PS4_WDDM_3D_SLOT_SCRATCH_OFF & (PS4_3D_TIMESTAMP_BYTES - 1UL)) == 0);
C_ASSERT(PS4_WDDM_3D_SLOT_SCRATCH_OFF + PS4_3D_TIMESTAMP_BYTES <= PS4_WDDM_3D_SLOT_IB_OFF);

/* ============================================================================
 * AMD CIK / GFX v7.2 Register Offsets (DWORD indices)
 * Programmatically verified against Linux amdgpu gfx_7_2_d.h (MIT).
 * ============================================================================ */

/* UCONFIG registers (0xC000..0xC3FF) */
#define mmVGT_PRIMITIVE_TYPE                0xC242UL

/* SH registers (0x2C00..0x2FFF) */
#define mmSPI_SHADER_PGM_RSRC3_PS           0x2C07UL
#define mmSPI_SHADER_PGM_LO_PS              0x2C08UL
#define mmSPI_SHADER_PGM_HI_PS              0x2C09UL
#define mmSPI_SHADER_PGM_RSRC1_PS           0x2C0AUL
#define mmSPI_SHADER_PGM_RSRC2_PS           0x2C0BUL
#define mmSPI_SHADER_USER_DATA_PS_0         0x2C0CUL

#define mmSPI_SHADER_PGM_RSRC3_VS           0x2C46UL
#define mmSPI_SHADER_PGM_LO_VS              0x2C48UL
#define mmSPI_SHADER_PGM_HI_VS              0x2C49UL
#define mmSPI_SHADER_PGM_RSRC1_VS           0x2C4AUL
#define mmSPI_SHADER_PGM_RSRC2_VS           0x2C4BUL
#define mmSPI_SHADER_USER_DATA_VS_0         0x2C4CUL
#define mmSPI_SHADER_PGM_RSRC3_GS           0x2C87UL
#define mmSPI_SHADER_PGM_RSRC3_ES           0x2CC7UL
#define mmSPI_SHADER_PGM_LO_ES              0x2CC8UL
#define mmSPI_SHADER_USER_DATA_ES_0         0x2CCCUL

#define mmCOMPUTE_START_X                   0x2E04UL
#define mmCOMPUTE_START_Y                   0x2E05UL
#define mmCOMPUTE_START_Z                   0x2E06UL
#define mmCOMPUTE_NUM_THREAD_X              0x2E07UL
#define mmCOMPUTE_NUM_THREAD_Y              0x2E08UL
#define mmCOMPUTE_NUM_THREAD_Z              0x2E09UL
#define CIK_COMPUTE_DISPATCH_INITIATOR      (0x00000001UL | 0x00000004UL) /* COMPUTE_SHADER_EN | FORCE_START_AT_000 */
#define mmCOMPUTE_PGM_LO                    0x2E0CUL
#define mmCOMPUTE_PGM_HI                    0x2E0DUL
#define mmCOMPUTE_PGM_RSRC1                 0x2E12UL
#define mmCOMPUTE_PGM_RSRC2                 0x2E13UL
#define mmCOMPUTE_RESOURCE_LIMITS           0x2E15UL
#define mmCOMPUTE_STATIC_THREAD_MGMT_SE0    0x2E16UL
#define mmCOMPUTE_STATIC_THREAD_MGMT_SE1    0x2E17UL
#define mmCOMPUTE_TMPRING_SIZE              0x2E18UL
#define mmCOMPUTE_STATIC_THREAD_MGMT_SE2    0x2E19UL
#define mmCOMPUTE_STATIC_THREAD_MGMT_SE3    0x2E1AUL
#define mmCOMPUTE_USER_DATA_0               0x2E40UL

/* CONTEXT registers (0xA000..0xA3FF) */
#define mmDB_RENDER_CONTROL                 0xA000UL
#define mmDB_COUNT_CONTROL                  0xA001UL
#define mmDB_DEPTH_VIEW                     0xA002UL
#define mmDB_RENDER_OVERRIDE                0xA003UL
#define mmDB_RENDER_OVERRIDE2               0xA004UL
#define mmDB_HTILE_DATA_BASE                0xA005UL
#define mmDB_DEPTH_BOUNDS_MIN               0xA008UL
#define mmDB_DEPTH_BOUNDS_MAX               0xA009UL
#define mmDB_STENCIL_CLEAR                  0xA00AUL
#define mmDB_DEPTH_CLEAR                    0xA00BUL
#define mmPA_SC_SCREEN_SCISSOR_TL           0xA00CUL
#define mmPA_SC_SCREEN_SCISSOR_BR           0xA00DUL
#define mmDB_DEPTH_INFO                     0xA00FUL
#define mmDB_Z_INFO                         0xA010UL
#define mmDB_STENCIL_INFO                   0xA011UL
#define mmDB_Z_READ_BASE                    0xA012UL
#define mmDB_STENCIL_READ_BASE              0xA013UL
#define mmDB_Z_WRITE_BASE                   0xA014UL
#define mmDB_STENCIL_WRITE_BASE             0xA015UL
#define mmDB_DEPTH_SIZE                     0xA016UL
#define mmDB_DEPTH_SLICE                    0xA017UL
#define mmPA_SC_WINDOW_OFFSET               0xA080UL
#define mmPA_SC_WINDOW_SCISSOR_TL           0xA081UL
#define mmPA_SC_WINDOW_SCISSOR_BR           0xA082UL
#define mmPA_SC_CLIPRECT_RULE               0xA083UL
#define mmPA_SC_CLIPRECT_0_TL               0xA084UL
#define mmPA_SC_CLIPRECT_0_BR               0xA085UL
#define mmPA_SC_CLIPRECT_1_TL               0xA086UL
#define mmPA_SC_CLIPRECT_1_BR               0xA087UL
#define mmPA_SC_CLIPRECT_2_TL               0xA088UL
#define mmPA_SC_CLIPRECT_2_BR               0xA089UL
#define mmPA_SC_CLIPRECT_3_TL               0xA08AUL
#define mmPA_SC_CLIPRECT_3_BR               0xA08BUL
#define mmPA_SC_EDGERULE                    0xA08CUL
#define mmCB_TARGET_MASK                    0xA08EUL
#define mmCB_SHADER_MASK                    0xA08FUL
#define mmPA_SC_GENERIC_SCISSOR_TL          0xA090UL
#define mmPA_SC_GENERIC_SCISSOR_BR          0xA091UL
#define mmPA_SC_VPORT_SCISSOR_0_TL          0xA094UL
#define mmPA_SC_VPORT_SCISSOR_0_BR          0xA095UL
#define mmPA_SC_VPORT_ZMIN_0                0xA0B4UL
#define mmPA_SC_VPORT_ZMAX_0                0xA0B5UL
#define mmPA_SC_RASTER_CONFIG               0xA0D4UL
#define mmPA_SC_RASTER_CONFIG_1             0xA0D5UL
#define mmVGT_MAX_VTX_INDX                  0xA100UL
#define mmVGT_MIN_VTX_INDX                  0xA101UL
#define mmVGT_INDX_OFFSET                   0xA102UL
#define mmCB_BLEND_RED                      0xA105UL
#define mmCB_BLEND_GREEN                    0xA106UL
#define mmCB_BLEND_BLUE                     0xA107UL
#define mmCB_BLEND_ALPHA                    0xA108UL
#define mmDB_STENCIL_CONTROL                0xA10BUL
#define mmDB_STENCILREFMASK                 0xA10CUL
#define mmDB_STENCILREFMASK_BF              0xA10DUL
#define mmPA_CL_VPORT_XSCALE                0xA10FUL
#define mmPA_CL_VPORT_XOFFSET               0xA110UL
#define mmPA_CL_VPORT_YSCALE                0xA111UL
#define mmPA_CL_VPORT_YOFFSET               0xA112UL
#define mmPA_CL_VPORT_ZSCALE                0xA113UL
#define mmPA_CL_VPORT_ZOFFSET               0xA114UL
#define mmSPI_PS_INPUT_CNTL_0               0xA191UL
#define mmSPI_PS_INPUT_CNTL_1               0xA192UL
#define mmSPI_VS_OUT_CONFIG                 0xA1B1UL
#define mmSPI_PS_INPUT_ENA                  0xA1B3UL
#define mmSPI_PS_INPUT_ADDR                 0xA1B4UL
#define mmSPI_INTERP_CONTROL_0              0xA1B5UL
#define mmSPI_PS_IN_CONTROL                 0xA1B6UL
#define mmSPI_BARYC_CNTL                    0xA1B8UL
#define mmSPI_TMPRING_SIZE                  0xA1BAUL
#define mmSPI_SHADER_POS_FORMAT             0xA1C3UL
#define mmSPI_SHADER_Z_FORMAT               0xA1C4UL
#define mmSPI_SHADER_COL_FORMAT             0xA1C5UL
#define mmCB_BLEND0_CONTROL                 0xA1E0UL
#define mmDB_DEPTH_CONTROL                  0xA200UL
#define mmCB_COLOR_CONTROL                  0xA202UL
#define mmDB_SHADER_CONTROL                 0xA203UL
#define mmPA_CL_CLIP_CNTL                   0xA204UL
#define mmPA_CL_VS_OUT_CNTL                 0xA207UL
#define mmPA_SU_SC_MODE_CNTL                0xA205UL
#define mmPA_SU_POLY_OFFSET_DB_FMT_CNTL     0xA2DEUL
#define CIK_PA_SU_POLY_OFFSET_FRONT_ENABLE (1UL << 11)
#define CIK_PA_SU_POLY_OFFSET_BACK_ENABLE  (1UL << 12)
#define CIK_PA_SU_POLY_OFFSET_DB_IS_FLOAT  (1UL << 8)
#define mmPA_CL_VTE_CNTL                    0xA206UL
#define mmPA_SC_MODE_CNTL_0                 0xA292UL
#define mmPA_SC_MODE_CNTL_1                 0xA293UL
#define mmVGT_MULTI_PRIM_IB_RESET_INDX      0xA103UL
#define mmVGT_MULTI_PRIM_IB_RESET_EN        0xA2A5UL
#define mmIA_MULTI_VGT_PARAM                0xA2AAUL
#define mmVGT_GS_MODE                       0xA290UL
#define mmVGT_PRIMITIVEID_EN                0xA2A1UL
#define mmVGT_REUSE_OFF                     0xA2ADUL
#define mmVGT_VTX_CNT_EN                    0xA2AEUL
#define mmPA_SU_LINE_CNTL                   0xA282UL
#define mmDB_HTILE_SURFACE                  0xA2AFUL
#define mmVGT_SHADER_STAGES_EN              0xA2D5UL
#define mmPA_SC_LINE_CNTL                   0xA2F7UL
#define mmPA_SC_AA_CONFIG                   0xA2F8UL
#define mmDB_ALPHA_TO_MASK                  0xA2DCUL
#define mmPA_SU_VTX_CNTL                    0xA2F9UL
#define mmPA_CL_GB_VERT_CLIP_ADJ            0xA2FAUL
#define mmPA_CL_GB_VERT_DISC_ADJ            0xA2FBUL
#define mmPA_CL_GB_HORZ_CLIP_ADJ            0xA2FCUL
#define mmPA_CL_GB_HORZ_DISC_ADJ            0xA2FDUL
#define mmPA_SC_AA_MASK_X0Y0_X1Y0           0xA30EUL
#define mmPA_SC_AA_MASK_X0Y1_X1Y1           0xA30FUL
#define mmVGT_VERTEX_REUSE_BLOCK_CNTL       0xA316UL
#define mmVGT_OUT_DEALLOC_CNTL              0xA317UL
#define mmCB_COLOR0_BASE                    0xA318UL
#define mmCB_COLOR0_PITCH                   0xA319UL
#define mmCB_COLOR0_SLICE                   0xA31AUL
#define mmCB_COLOR0_VIEW                    0xA31BUL
#define mmCB_COLOR0_INFO                    0xA31CUL
#define mmCB_COLOR0_ATTRIB                  0xA31DUL
#define mmCB_COLOR0_CMASK                   0xA31FUL
#define mmCB_COLOR0_FMASK                   0xA321UL
#define mmCB_COLOR1_INFO                    0xA32BUL
#define mmCB_COLOR2_INFO                    0xA33AUL
#define mmCB_COLOR3_INFO                    0xA349UL
#define mmCB_COLOR4_INFO                    0xA358UL
#define mmCB_COLOR5_INFO                    0xA367UL
#define mmCB_COLOR6_INFO                    0xA376UL
#define mmCB_COLOR7_INFO                    0xA385UL
#define PS4_CB_COLOR_REG_STRIDE             (mmCB_COLOR1_INFO - mmCB_COLOR0_INFO)

/* ============================================================================
 * AMD CIK PM4 Packet Definitions (verified against Linux cikd.h)
 * ============================================================================ */

#define PM4_PACKET3(Op, N)                  (0xC0000000UL | (((ULONG)(Op) & 0xFFUL) << 8) | (((ULONG)(N) & 0x3FFFUL) << 16))
#define PM4_PACKET3_COMPUTE(Op, N)          (PM4_PACKET3((Op), (N)) | (1UL << 1))

#define PM4_SET_BASE                        0x11UL
#define PM4_CLEAR_STATE                     0x12UL
#define PM4_INDEX_BUFFER_SIZE               0x13UL
#define PM4_DISPATCH_DIRECT                 0x15UL
#define PM4_DISPATCH_INDIRECT               0x16UL
#define PM4_DRAW_INDIRECT                   0x24UL
#define PM4_DRAW_INDEX_INDIRECT             0x25UL
#define PM4_INDEX_BASE                      0x26UL
#define PM4_COND_EXEC                       0x22UL /* AMD CIK packet3 */
#define PM4_DRAW_INDEX_2                    0x27UL
#define PM4_CONTEXT_CONTROL                 0x28UL
#define PM4_INDEX_TYPE                      0x2AUL
#define PM4_DRAW_INDEX_AUTO                 0x2DUL
#define PM4_NUM_INSTANCES                   0x2FUL
#define PM4_WRITE_DATA                      0x37UL
#define PM4_PFP_SYNC_ME                     0x42UL
#define PM4_SURFACE_SYNC                    0x43UL
#define PM4_EVENT_WRITE                     0x46UL
#define PM4_EVENT_WRITE_EOP                 0x47UL
#define PM4_ACQUIRE_MEM                     0x58UL
#define PM4_SET_CONTEXT_REG                 0x69UL
#define PM4_SET_SH_REG                      0x76UL
#define PM4_SET_UCONFIG_REG                 0x79UL

#define PM4_SET_SH_REG_START                0x2C00UL
#define PM4_SET_CONTEXT_REG_START           0xA000UL
#define PM4_SET_UCONFIG_REG_START           0xC000UL

/* SURFACE_SYNC / ACQUIRE_MEM coherency bits */
#define PM4_CB0_DEST_BASE_ENA               (1UL << 6)
#define PM4_DB_DEST_BASE_ENA                (1UL << 14)
#define PM4_TC_WB_ACTION_ENA                (1UL << 18)
#define PM4_TCL1_ACTION_ENA                 (1UL << 22)
#define PM4_TC_ACTION_ENA                   (1UL << 23)
#define PM4_CB_ACTION_ENA                   (1UL << 25)
#define PM4_DB_ACTION_ENA                   (1UL << 26)
#define PM4_SH_KCACHE_ACTION_ENA            (1UL << 27)
#define PM4_SH_ICACHE_ACTION_ENA            (1UL << 29)

/* EVENT_WRITE types & indices */
#define PM4_EVENT_CS_PARTIAL_FLUSH          0x07UL
#define PM4_EVENT_VS_PARTIAL_FLUSH          0x0FUL /* gfx_7_2_enum.h */
#define PM4_EVENT_PS_PARTIAL_FLUSH          0x10UL
#define PM4_EVENT_ZPASS_DONE                0x15UL
#define PM4_EVENT_CACHE_FLUSH_AND_INV       0x16UL
#define PM4_EVENT_PIPELINESTAT_START        0x19UL /* gfx7.json, VGT_EVENT_TYPE */
#define PM4_EVENT_PIPELINESTAT_STOP         0x1AUL
#define PM4_EVENT_SAMPLE_PIPELINESTAT       0x1EUL
#define PM4_EVENT_BOTTOM_OF_PIPE_TS         0x28UL
#define PM4_EVENT_INDEX_GENERIC             0UL
#define PM4_EVENT_INDEX_ZPASS               1UL
#define PM4_EVENT_INDEX_PIPELINESTAT        2UL
#define PM4_EVENT_INDEX_STREAMOUTSTATS      3UL
#define PM4_EVENT_INDEX_PARTIAL_FLUSH       4UL
#define PM4_EVENT_INDEX_EOP                 5UL
#define PM4_EOP_CONFIRM_NO_INTERRUPT        (3UL << 24)
#define PM4_EOP_DATA_GPU_CLOCK              (3UL << 29)

/* gfx_7_2 DB_COUNT_CONTROL: exact ZPASS counts, with SAMPLE_RATE added for MSAA. */
#define CIK_DB_COUNT_OCCLUSION              ((1UL << 1) | (1UL << 8) | (1UL << 24) | (1UL << 28))
#define CIK_DB_SHADER_Z_EXPORT_ENABLE       (1UL << 0)
#define CIK_DB_SHADER_EARLY_Z_THEN_LATE_Z   (1UL << 4)
#define CIK_DB_SHADER_KILL_ENABLE           (1UL << 6)
#define CIK_DB_SHADER_MASK_EXPORT_ENABLE    (1UL << 8)
#define CIK_DB_SHADER_EXEC_ON_NOOP          (1UL << 10) /* gfx_7_2_sh_mask.h */
#define CIK_DB_SHADER_DEPTH_BEFORE_SHADER   (1UL << 12)
#define CIK_PA_CL_DX_RASTERIZATION_KILL     (1UL << 22) /* gfx_7_2_sh_mask.h */

/* VGT / Draw enums */
#define CIK_DI_PT_POINTLIST                 0x01UL
#define CIK_DI_PT_LINELIST                  0x02UL
#define CIK_DI_PT_LINESTRIP                 0x03UL
#define CIK_DI_PT_TRILIST                   0x04UL
#define CIK_DI_PT_TRISTRIP                  0x06UL
#define CIK_DI_PT_LINELIST_ADJ              0x0AUL
#define CIK_DI_PT_LINESTRIP_ADJ             0x0BUL
#define CIK_DI_PT_TRILIST_ADJ               0x0CUL
#define CIK_DI_PT_TRISTRIP_ADJ              0x0DUL
#define CIK_LINE_WIDTH_ONE_PIXEL           8UL /* 12.4 fixed-point half width */
#define CIK_DI_SRC_SEL_DMA                  0x00UL
#define CIK_DI_SRC_SEL_AUTO_INDEX           0x02UL

/* SPI / CB enums (verified against gfx_7_2_enum.h & gfx_7_2_sh_mask.h) */
#define CIK_SPI_SHADER_ZERO                 0x00UL
#define CIK_SPI_SHADER_32_R                 0x01UL
#define CIK_SPI_SHADER_4COMP                0x04UL
#define CIK_SPI_SHADER_32_ABGR              0x09UL
#define CIK_SPI_SHADER_FP16_ABGR            0x04UL
#define CIK_SPI_SHADER_UINT16_ABGR          0x07UL
#define CIK_SPI_SHADER_SINT16_ABGR          0x08UL
#define CIK_SPI_PS_PERSP_CENTER_ENA         (1UL << 1)

#define CIK_COLOR_INVALID                   0x00UL
#define CIK_COLOR_8                         0x01UL
#define CIK_COLOR_16                        0x02UL
#define CIK_COLOR_8_8                       0x03UL
#define CIK_COLOR_32                        0x04UL
#define CIK_COLOR_16_16                     0x05UL
#define CIK_COLOR_10_11_11                  0x06UL
#define CIK_COLOR_2_10_10_10                0x09UL
#define CIK_COLOR_8_8_8_8                   0x0AUL
#define CIK_COLOR_32_32                     0x0BUL
#define CIK_COLOR_16_16_16_16               0x0CUL
#define CIK_COLOR_32_32_32_32               0x0EUL
#define CIK_COLOR_5_6_5                     0x10UL
#define CIK_COLOR_1_5_5_5                   0x11UL
#define CIK_COLOR_4_4_4_4                   0x12UL

#define CIK_NUMBER_UNORM                    0x00UL
#define CIK_NUMBER_SNORM                    0x01UL
#define CIK_NUMBER_UINT                     0x04UL
#define CIK_NUMBER_SINT                     0x05UL
#define CIK_NUMBER_SRGB                     0x06UL
#define CIK_NUMBER_FLOAT                    0x07UL

#define CIK_SWAP_STD                        0x00UL /* R, G, B, A */
#define CIK_SWAP_ALT                        0x01UL /* RGBA shader -> BGRA mem (LE 0xAARRGGBB) */
#define CIK_SWAP_STD_REV                    0x02UL /* A, B, G, R */
#define CIK_SWAP_ALT_REV                    0x03UL /* A, R, G, B (A8 maps alpha to byte 0) */

#define CIK_CB_INFO_LINEAR_GENERAL          (1UL << 7)
#define CIK_CB_INFO_BLEND_CLAMP             (1UL << 15)
#define CIK_CB_INFO_BLEND_BYPASS            (1UL << 16)
#define CIK_CB_INFO_FMASK_COMP_DISABLE      (1UL << 26)

#define CIK_CB_MODE_DISABLE                 0x00UL
#define CIK_CB_MODE_NORMAL                  (1UL << 4)
#define CIK_CB_ROP3_COPY                    (0xCCUL << 16)

/* DB encodings from GFX7.2 ZFormat; Z_24 is not qualified on Liverpool. */
#define CIK_Z_INVALID                       0x00UL
#define CIK_Z_16                            0x01UL
#define CIK_Z_24                            0x02UL
#define CIK_Z_32_FLOAT                      0x03UL
#define CIK_STENCIL_INVALID                 0x00UL
#define CIK_STENCIL_8                       0x01UL
#define CIK_DB_Z_INFO_ZRANGE_PRECISION      (1UL << 31)

/* Blend factor & comb enums (V_028780_*) */
#define CIK_BLEND_ZERO                      0x00UL
#define CIK_BLEND_ONE                       0x01UL
#define CIK_BLEND_SRC_COLOR                 0x02UL
#define CIK_BLEND_ONE_MINUS_SRC_COLOR       0x03UL
#define CIK_BLEND_SRC_ALPHA                 0x04UL
#define CIK_BLEND_ONE_MINUS_SRC_ALPHA       0x05UL
#define CIK_BLEND_DST_ALPHA                 0x06UL
#define CIK_BLEND_ONE_MINUS_DST_ALPHA       0x07UL
#define CIK_BLEND_DST_COLOR                 0x08UL
#define CIK_BLEND_ONE_MINUS_DST_COLOR       0x09UL
#define CIK_BLEND_SRC_ALPHA_SATURATE        0x0AUL
#define CIK_BLEND_CONSTANT_COLOR            0x0DUL
#define CIK_BLEND_ONE_MINUS_CONSTANT_COLOR  0x0EUL
#define CIK_BLEND_SRC1_COLOR                0x0FUL
#define CIK_BLEND_ONE_MINUS_SRC1_COLOR      0x10UL
#define CIK_BLEND_SRC1_ALPHA                0x11UL
#define CIK_BLEND_ONE_MINUS_SRC1_ALPHA      0x12UL
#define CIK_BLEND_CONSTANT_ALPHA            0x13UL
#define CIK_BLEND_ONE_MINUS_CONSTANT_ALPHA  0x14UL

#define CIK_COMB_DST_PLUS_SRC               0x00UL
#define CIK_COMB_SRC_MINUS_DST              0x01UL
#define CIK_COMB_MIN_DST_SRC                0x02UL
#define CIK_COMB_MAX_DST_SRC                0x03UL
#define CIK_COMB_DST_MINUS_SRC              0x04UL
#define CIK_CB_BLEND_ENABLE                 (1UL << 30)

#define CIK_CB_BLEND0_ALPHA_OVER            ((CIK_BLEND_SRC_ALPHA << 0) | \
                                             (CIK_COMB_DST_PLUS_SRC << 5) | \
                                             (CIK_BLEND_ONE_MINUS_SRC_ALPHA << 8) | \
                                             (CIK_BLEND_SRC_ALPHA << 16) | \
                                             (CIK_COMB_DST_PLUS_SRC << 21) | \
                                             (CIK_BLEND_ONE_MINUS_SRC_ALPHA << 24) | \
                                             (1UL << 29) | /* SEPARATE_ALPHA_BLEND */ \
                                             CIK_CB_BLEND_ENABLE)

/* SQ Buffer / Image / Sampler descriptor enums (gfx_7_2_enum.h) */
#define CIK_SQ_RSRC_BUF                     0x00UL
#define CIK_SQ_RSRC_IMG_1D                  0x08UL
#define CIK_SQ_RSRC_IMG_2D                  0x09UL
#define CIK_SQ_RSRC_IMG_3D                  0x0AUL
#define CIK_SQ_RSRC_IMG_CUBE                0x0BUL
#define CIK_SQ_RSRC_IMG_1D_ARRAY            0x0CUL
#define CIK_SQ_RSRC_IMG_2D_ARRAY            0x0DUL
#define CIK_SQ_SEL_0                        0x00UL
#define CIK_SQ_SEL_1                        0x01UL
#define CIK_SQ_SEL_X                        0x04UL
#define CIK_SQ_SEL_Y                        0x05UL
#define CIK_SQ_SEL_Z                        0x06UL
#define CIK_SQ_SEL_W                        0x07UL
#define CIK_BUF_DATA_FORMAT_32              0x04UL
#define CIK_BUF_DATA_FORMAT_32_32_32        0x0DUL
#define CIK_BUF_NUM_FORMAT_UINT             0x04UL
#define CIK_BUF_NUM_FORMAT_FLOAT            0x07UL
#define CIK_IMG_DATA_FORMAT_8               0x01UL
#define CIK_IMG_DATA_FORMAT_16              0x02UL
#define CIK_IMG_DATA_FORMAT_8_8             0x03UL
#define CIK_IMG_DATA_FORMAT_32              0x04UL
#define CIK_IMG_DATA_FORMAT_16_16           0x05UL
#define CIK_IMG_DATA_FORMAT_10_11_11        0x06UL
#define CIK_IMG_DATA_FORMAT_2_10_10_10      0x09UL
#define CIK_IMG_DATA_FORMAT_8_8_8_8         0x0AUL
#define CIK_IMG_DATA_FORMAT_32_32           0x0BUL
#define CIK_IMG_DATA_FORMAT_16_16_16_16     0x0CUL
#define CIK_IMG_DATA_FORMAT_32_32_32_32     0x0EUL
#define CIK_IMG_DATA_FORMAT_5_6_5           0x10UL
#define CIK_IMG_DATA_FORMAT_1_5_5_5         0x11UL
#define CIK_IMG_DATA_FORMAT_4_4_4_4         0x12UL
#define CIK_IMG_DATA_FORMAT_8_24            0x14UL
#define CIK_IMG_DATA_FORMAT_5_9_9_9         0x22UL
#define CIK_IMG_DATA_FORMAT_BC1             0x23UL
#define CIK_IMG_DATA_FORMAT_BC2             0x24UL
#define CIK_IMG_DATA_FORMAT_BC3             0x25UL
#define CIK_IMG_DATA_FORMAT_BC4             0x26UL
#define CIK_IMG_DATA_FORMAT_BC5             0x27UL
#define CIK_IMG_DATA_FORMAT_BC6             0x28UL
#define CIK_IMG_DATA_FORMAT_BC7             0x29UL
#define CIK_IMG_NUM_FORMAT_UNORM            0x00UL
#define CIK_IMG_NUM_FORMAT_SNORM            0x01UL
#define CIK_IMG_NUM_FORMAT_UINT             0x04UL
#define CIK_IMG_NUM_FORMAT_SINT             0x05UL
#define CIK_IMG_NUM_FORMAT_FLOAT            0x07UL
#define CIK_IMG_NUM_FORMAT_SRGB             0x09UL
#define CIK_SQ_TEX_WRAP                     0x00UL
#define CIK_SQ_TEX_MIRROR                   0x01UL
#define CIK_SQ_TEX_CLAMP_LAST_TEXEL         0x02UL
#define CIK_SQ_TEX_MIRROR_ONCE_LAST_TEXEL   0x03UL
#define CIK_SQ_TEX_CLAMP_BORDER             0x06UL
#define CIK_SQ_TEX_XY_FILTER_POINT          0x00UL
#define CIK_SQ_TEX_XY_FILTER_BILINEAR       0x01UL
#define CIK_SQ_TEX_XY_FILTER_ANISO_POINT    0x02UL
#define CIK_SQ_TEX_XY_FILTER_ANISO_BILINEAR 0x03UL
#define CIK_SQ_TEX_Z_FILTER_LINEAR          0x02UL
#define CIK_SQ_TEX_MIP_FILTER_NONE          0x00UL
#define CIK_SQ_TEX_MIP_FILTER_POINT         0x01UL
#define CIK_SQ_TEX_MIP_FILTER_LINEAR        0x02UL

#define CIK_PA_SC_VPORT_SCISSOR_ENABLE      (1UL << 1)
#define CIK_PA_SU_PROVOKING_VTX_LAST        (1UL << 19)
#define CIK_SPI_INTERP_FLAT_SHADE_ENA       (1UL << 0)

/* ============================================================================
 * Helpers & PM4 Indirect Buffer Builder
 * ============================================================================ */

typedef struct _PS4_IB_BUILDER
{
    PULONG  Base;
    ULONG   Pos;
    ULONG   MaxDwords;
    BOOLEAN Overflow;
} PS4_IB_BUILDER, *PPS4_IB_BUILDER;

static __inline ULONG
Ps4FloatToBits(
    _In_ float Value)
{
    union
    {
        float f;
        ULONG u;
    } Conv;

    Conv.f = Value;
    return Conv.u;
}

static __inline VOID
Ps4IbInit(
    _Out_ PPS4_IB_BUILDER Ib,
    _In_ PULONG Base,
    _In_ ULONG MaxDwords)
{
    Ib->Base = Base;
    Ib->Pos = 0;
    Ib->MaxDwords = MaxDwords;
    Ib->Overflow = FALSE;
}

static __inline VOID
Ps4IbWrite(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Value)
{
    if (Ib->Pos < Ib->MaxDwords)
    {
        Ib->Base[Ib->Pos++] = Value;
    }
    else
    {
        Ib->Overflow = TRUE;
    }
}

static VOID
Ps4IbWriteConfirmedDword(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Address,
    _In_ ULONG Value)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_WRITE_DATA, 3UL));
    Ps4IbWrite(Ib, (5UL << 8) | (1UL << 20)); /* MEM_ASYNC, WR_CONFIRM, ME */
    Ps4IbWrite(Ib, (ULONG)Address);
    Ps4IbWrite(Ib, (ULONG)(Address >> 32));
    Ps4IbWrite(Ib, Value);
}

static ULONG
Ps4IbBeginConditional(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Condition)
{
    ULONG Length;

    Ps4IbWrite(Ib, PM4_PACKET3(PM4_COND_EXEC, 3UL));
    Ps4IbWrite(Ib, (ULONG)Condition);
    Ps4IbWrite(Ib, (ULONG)(Condition >> 32));
    Ps4IbWrite(Ib, 0UL);
    Length = Ib->Pos;
    Ps4IbWrite(Ib, 0UL);
    return Length;
}

static VOID
Ps4IbEndConditional(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Length)
{
    ULONG Dwords;

    if (Ib->Overflow)
        return;
    Dwords = Ib->Pos - Length - 1UL;
    if (Dwords == 0UL || Dwords > 0x3FFFUL)
        Ib->Overflow = TRUE;
    else
        Ib->Base[Length] = Dwords;
}

static VOID
Ps4IbConditionalDword(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Condition,
    _In_ ULONGLONG Address,
    _In_ ULONG Value)
{
    ULONG Length = Ps4IbBeginConditional(Ib, Condition);
    Ps4IbWriteConfirmedDword(Ib, Address, Value);
    Ps4IbEndConditional(Ib, Length);
}

static BOOLEAN
Ps4ValidPredicateAddress(
    _In_ ULONGLONG Address)
{
    return Address != 0ULL && Address < (1ULL << 48) && (Address & (sizeof(ULONG) - 1UL)) == 0ULL;
}

static VOID
Ps4Gfx3dBuildConditionalProbeIb(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Scratch,
    _In_ BOOLEAN GpuWrites)
{
    ULONG i;

    if (GpuWrites)
    {
        /* Change both preinitialized conditions on the GPU before the PFP reads them. */
        Ps4IbWriteConfirmedDword(Ib, Scratch, 0UL);
        Ps4IbWriteConfirmedDword(Ib, Scratch + sizeof(ULONG), 1UL);
    }
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_PFP_SYNC_ME, 0UL));
    Ps4IbWrite(Ib, 0UL);

    for (i = 0; i < 2UL; ++i)
        Ps4IbConditionalDword(Ib, Scratch + i * sizeof(ULONG),
                               Scratch + (2UL + i) * sizeof(ULONG), 10UL + i);

    Ps4IbWriteConfirmedDword(Ib, Scratch + 4UL * sizeof(ULONG), 12UL);
}

static __inline VOID
Ps4IbSetContextRegSeq(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG StartReg,
    _In_ ULONG Count)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_CONTEXT_REG, Count));
    Ps4IbWrite(Ib, StartReg - PM4_SET_CONTEXT_REG_START);
}

static __inline VOID
Ps4IbSetContextReg(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Reg,
    _In_ ULONG Value)
{
    Ps4IbSetContextRegSeq(Ib, Reg, 1UL);
    Ps4IbWrite(Ib, Value);
}

static VOID
Ps4IbSetColorBlend(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Control0,
    _In_ BOOLEAN DualSource)
{
    Ps4IbSetContextRegSeq(Ib, mmCB_BLEND0_CONTROL, 2UL);
    Ps4IbWrite(Ib, Control0);
    /* CIK dual source consumes the slot-1 export without a second RTV. */
    Ps4IbWrite(Ib, DualSource ? CIK_CB_BLEND_ENABLE : 0UL);
}

static __inline VOID
Ps4IbSetShRegSeq(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG StartReg,
    _In_ ULONG Count,
    _In_ BOOLEAN GfxComputeShaderType)
{
    ULONG Header = GfxComputeShaderType ?
        PM4_PACKET3_COMPUTE(PM4_SET_SH_REG, Count) :
        PM4_PACKET3(PM4_SET_SH_REG, Count);

    Ps4IbWrite(Ib, Header);
    Ps4IbWrite(Ib, StartReg - PM4_SET_SH_REG_START);
}

static __inline VOID
Ps4IbSetShReg(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Reg,
    _In_ ULONG Value,
    _In_ BOOLEAN GfxComputeShaderType)
{
    Ps4IbSetShRegSeq(Ib, Reg, 1UL, GfxComputeShaderType);
    Ps4IbWrite(Ib, Value);
}

static __inline VOID
Ps4IbSetUconfigReg(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Reg,
    _In_ ULONG Value)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_UCONFIG_REG, 1UL));
    Ps4IbWrite(Ib, Reg - PM4_SET_UCONFIG_REG_START);
    Ps4IbWrite(Ib, Value);
}

static __inline VOID
Ps4IbEventWrite(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG EventType,
    _In_ ULONG EventIndex)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_EVENT_WRITE, 0UL));
    Ps4IbWrite(Ib, (EventType & 0x3FUL) | ((EventIndex & 0xFUL) << 8));
}

static __inline VOID
Ps4IbSurfaceSync(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG CoherCntl)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SURFACE_SYNC, 3UL));
    Ps4IbWrite(Ib, CoherCntl);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x0000000AUL);
}

static ULONG
Ps4IbBeginPredicate(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Condition)
{
    Ps4IbSurfaceSync(Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_PFP_SYNC_ME, 0UL));
    Ps4IbWrite(Ib, 0UL);
    return Ps4IbBeginConditional(Ib, Condition);
}

static __inline VOID
Ps4IbAcquireMem(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG CoherCntl)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_ACQUIRE_MEM, 5UL));
    Ps4IbWrite(Ib, CoherCntl);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbWrite(Ib, 0x000000FFUL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x0000000AUL);
}

static ULONG
Ps4ElapsedUs(
    _In_ LARGE_INTEGER Start,
    _In_ LARGE_INTEGER End,
    _In_ LARGE_INTEGER Freq)
{
    if (Freq.QuadPart <= 0 || End.QuadPart <= Start.QuadPart)
        return 0;

    return (ULONG)(((ULONGLONG)(End.QuadPart - Start.QuadPart) * 1000000ULL) /
                   (ULONGLONG)Freq.QuadPart);
}

static VOID
Ps4WaitRingIdleBeforeReuse(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _In_ BOOLEAN IsCompute)
{
    PPS4_GFX7_RING Ring;
    ULONGLONG PendingFence;

    if (Gfx == NULL || !Gfx->Initialized)
        return;

    Ring = IsCompute ? &Gfx->ComputeRing : &Gfx->GfxRing;
    if (!Ring->Ready)
        return;

    PendingFence = (ULONGLONG)InterlockedCompareExchange64((volatile LONG64 *)&Ring->NextFence, 0, 0);
    if (PendingFence != 0 && Ps4Gfx7QueryCompletedFence(Gfx, IsCompute) < PendingFence)
    {
        (VOID)Ps4Gfx7WaitFence(Gfx, IsCompute, PendingFence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    }
}

/* ============================================================================
 * GCN 1.1 Descriptor Builders (V# / T# / S#)
 * ============================================================================ */

static VOID
Ps4Gfx3dBuildBufDesc(
    _In_ ULONGLONG BaseMcAddr,
    _In_ ULONG ByteSize,
    _In_ BOOLEAN IsFloat,
    _Out_writes_(4) PULONG Desc)
{
    ULONG NumFmt = IsFloat ? CIK_BUF_NUM_FORMAT_FLOAT : CIK_BUF_NUM_FORMAT_UINT;

    /* Raw byte-addressed buffer (STRIDE=0) for MUBUF offen loads/stores */
    Desc[0] = (ULONG)(BaseMcAddr & 0xFFFFFFFFULL);
    Desc[1] = (ULONG)((BaseMcAddr >> 32) & 0xFFFFULL);
    Desc[2] = ByteSize;
    Desc[3] = (CIK_SQ_SEL_X << 0) |
              (CIK_SQ_SEL_Y << 3) |
              (CIK_SQ_SEL_Z << 6) |
              (CIK_SQ_SEL_W << 9) |
              (NumFmt << 12) |
              (CIK_BUF_DATA_FORMAT_32 << 15) |
              (CIK_SQ_RSRC_BUF << 30);
}

/* The offline packet tests share these builders and the low-level IB writers. */
#include "ps4_gfx7_advanced_packets.h"
#include "ps4_gfx7_tess_packets.h"
#include "ps4_gfx7_scratch.h"

static VOID
Ps4Gfx3dBuildImgDesc(
    _In_ ULONGLONG TexMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _Out_writes_(8) PULONG Desc)
{
    ULONG TileIdx = ((PitchPixels & 63UL) == 0) ?
        PS4_GFX3D_TILE_LINEAR_ALIGNED : PS4_GFX3D_TILE_LINEAR_GENERAL;

    /* Linear 32-bit B8G8R8A8_UNORM (little-endian 0xAARRGGBB -> shader RGBA) */
    Desc[0] = (ULONG)(TexMcAddr >> 8);
    Desc[1] = (ULONG)((TexMcAddr >> 40) & 0xFFULL) |
              (CIK_IMG_DATA_FORMAT_8_8_8_8 << 20) |
              (CIK_IMG_NUM_FORMAT_UNORM << 26);
    Desc[2] = ((Width - 1UL) & 0x3FFFUL) |
              (((Height - 1UL) & 0x3FFFUL) << 14);
    Desc[3] = (CIK_SQ_SEL_Z << 0) |  /* R <- byte 2 */
              (CIK_SQ_SEL_Y << 3) |  /* G <- byte 1 */
              (CIK_SQ_SEL_X << 6) |  /* B <- byte 0 */
              (CIK_SQ_SEL_W << 9) |  /* A <- byte 3 */
              (TileIdx << 20) |
              (CIK_SQ_RSRC_IMG_2D << 28);
    Desc[4] = ((PitchPixels - 1UL) & 0x3FFFUL) << 13;
    Desc[5] = 0UL;
    Desc[6] = 0UL;
    Desc[7] = 0UL;
}

static VOID
Ps4Gfx3dBuildSampDesc(
    _In_ BOOLEAN TexNearest,
    _In_ BOOLEAN TexRepeat,
    _Out_writes_(4) PULONG Desc)
{
    ULONG ClampMode = TexRepeat ? CIK_SQ_TEX_WRAP : CIK_SQ_TEX_CLAMP_LAST_TEXEL;
    ULONG FilterMode = TexNearest ? CIK_SQ_TEX_XY_FILTER_POINT : CIK_SQ_TEX_XY_FILTER_BILINEAR;

    Desc[0] = (ClampMode << 0) |
              (ClampMode << 3) |
              (CIK_SQ_TEX_CLAMP_LAST_TEXEL << 6);
    Desc[1] = 0UL;
    Desc[2] = (FilterMode << 20) |
              (FilterMode << 22);
    Desc[3] = 0UL;
}

static VOID
Ps4Gfx3dFillClearTriVertices(
    _Out_writes_(3) PPS4GPU_VERTEX Verts,
    _In_ ULONG ArgbColor)
{
    float A = (float)((ArgbColor >> 24) & 0xFFUL) / 255.0f;
    float R = (float)((ArgbColor >> 16) & 0xFFUL) / 255.0f;
    float G = (float)((ArgbColor >> 8)  & 0xFFUL) / 255.0f;
    float B = (float)((ArgbColor >> 0)  & 0xFFUL) / 255.0f;
    ULONG i;

    RtlZeroMemory(Verts, 3 * sizeof(PS4GPU_VERTEX));

    /* Oversized fullscreen clip-space triangle covering [-1, +1] x [-1, +1] */
    Verts[0].X = -1.0f; Verts[0].Y = -1.0f;
    Verts[1].X =  3.0f; Verts[1].Y = -1.0f;
    Verts[2].X = -1.0f; Verts[2].Y =  3.0f;

    for (i = 0; i < 3; i++)
    {
        Verts[i].Z = 0.0f;
        Verts[i].W = 1.0f;
        Verts[i].R = R;
        Verts[i].G = G;
        Verts[i].B = B;
        Verts[i].A = A;
    }
}

/* ============================================================================
 * GFX7 3D Hardware Pipeline Emission Helpers
 * ============================================================================ */

static NTSTATUS
Ps4Gfx3dAcquireSlotLocked(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _Out_ PULONG OutSlot)
{
    ULONG Slot = Gfx3d->NextSlot;

    if (Gfx3d->SlotFence[Slot] != 0ULL)
    {
        NTSTATUS Status = Ps4Gfx7WaitFence(Gfx3d->Gfx,
                                           Gfx3d->SlotIsCompute[Slot],
                                           Gfx3d->SlotFence[Slot],
                                           PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            return Status;
        Gfx3d->SlotFence[Slot] = 0ULL;
    }

    Gfx3d->NextSlot = (Slot + 1UL) % PS4_GFX3D_RING_SLOTS;
    *OutSlot = Slot;
    return STATUS_SUCCESS;
}

static VOID
Ps4Gfx3dEmitViewport(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ LONG ViewportX,
    _In_ LONG ViewportY,
    _In_ ULONG ViewportWidth,
    _In_ ULONG ViewportHeight,
    _In_ BOOLEAN YUp)
{
    float HalfW = (float)ViewportWidth * 0.5f;
    float HalfH = (float)ViewportHeight * 0.5f;
    float XOffset = (float)ViewportX + HalfW;
    float YScale = YUp ? HalfH : -HalfH;
    float YOffset = (float)ViewportY + HalfH;

    /*
     * Viewport transform:
     *   !YUp (top-down scanout): NDC y=+1 -> VpY, y=-1 -> VpY + VpH
     *   YUp  (OpenGL bottom-up): NDC y=-1 -> VpY, y=+1 -> VpY + VpH
     */
    Ps4IbSetContextRegSeq(Ib, mmPA_CL_VPORT_XSCALE, 6UL);
    Ps4IbWrite(Ib, Ps4FloatToBits(HalfW));
    Ps4IbWrite(Ib, Ps4FloatToBits(XOffset));
    Ps4IbWrite(Ib, Ps4FloatToBits(YScale));
    Ps4IbWrite(Ib, Ps4FloatToBits(YOffset));
    Ps4IbWrite(Ib, Ps4FloatToBits(0.5f));
    Ps4IbWrite(Ib, Ps4FloatToBits(0.5f));
}

static VOID
Ps4Gfx3dEmitBase3dState(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ LONG ViewportX,
    _In_ LONG ViewportY,
    _In_ ULONG ViewportWidth,
    _In_ ULONG ViewportHeight,
    _In_ BOOLEAN YUp,
    _In_ ULONG ScissorTl,
    _In_ ULONG ScissorBr,
    _In_ ULONG CbTargetMask)
{
    ULONG FullScissorBr = ((Height & 0x7FFFUL) << 16) | (Width & 0x7FFFUL);
    ULONG HeightAligned = (Height + 7UL) & ~7UL;
    ULONG PitchTileMax = ((PitchPixels / 8UL) - 1UL) & 0x7FFUL;
    ULONG SliceTileMax = (((PitchPixels * HeightAligned) / 64UL) - 1UL) & 0x3FFFFFUL;
    BOOLEAN UseLinearGeneral = ((PitchPixels & 63UL) != 0);
    ULONG CbColor0Info;
    ULONG CbColor0Attrib;
    ULONG RasterCfg = 0x2A00161AUL;
    ULONG RasterCfg1 = (Gfx3d->Gmc->PciDeviceId == PS4_PCI_DEV_GLADIUS) ?
        0x0000002EUL : 0x00000000UL;

    /* Always emit lightweight context control; emit heavy CLEAR_STATE + I$/K$ flush only once */
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_CONTEXT_CONTROL, 1UL));
    Ps4IbWrite(Ib, 0x80000001UL);
    Ps4IbWrite(Ib, 0x80000000UL);

    if (InterlockedCompareExchange(&Gfx3d->BaseStateInitialized, 0, 0) == 0)
    {
        Ps4IbWrite(Ib, PM4_PACKET3(PM4_CLEAR_STATE, 0UL));
        Ps4IbWrite(Ib, 0UL);

        Ps4IbSurfaceSync(Ib,
                         PM4_SH_ICACHE_ACTION_ENA |
                         PM4_SH_KCACHE_ACTION_ENA |
                         PM4_TC_ACTION_ENA |
                         PM4_TCL1_ACTION_ENA);
    }
    else
    {
        /* Invalidate K$/L1/L2 caches so newly uploaded MVP matrices, vertices, and textures are visible */
        Ps4IbSurfaceSync(Ib,
                         PM4_SH_KCACHE_ACTION_ENA |
                         PM4_TC_ACTION_ENA |
                         PM4_TCL1_ACTION_ENA);
    }

    /* Rasterizer config (Liverpool / Gladius RB/SE tiling geometry) */
    Ps4IbSetContextRegSeq(Ib, mmPA_SC_RASTER_CONFIG, 2UL);
    Ps4IbWrite(Ib, RasterCfg);
    Ps4IbWrite(Ib, RasterCfg1);

    /* Screen and window scissors cover full target; generic + vport0 apply active scissor */
    Ps4IbSetContextRegSeq(Ib, mmPA_SC_SCREEN_SCISSOR_TL, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, FullScissorBr);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_WINDOW_OFFSET, 13UL);
    Ps4IbWrite(Ib, 0UL);            /* PA_SC_WINDOW_OFFSET */
    Ps4IbWrite(Ib, (1UL << 31));    /* PA_SC_WINDOW_SCISSOR_TL (WINDOW_OFFSET_DISABLE) */
    Ps4IbWrite(Ib, FullScissorBr);  /* PA_SC_WINDOW_SCISSOR_BR */
    Ps4IbWrite(Ib, 0x0000FFFFUL);   /* PA_SC_CLIPRECT_RULE */
    Ps4IbWrite(Ib, 0UL);            /* PA_SC_CLIPRECT_0_TL */
    Ps4IbWrite(Ib, 0x40004000UL);   /* PA_SC_CLIPRECT_0_BR */
    Ps4IbWrite(Ib, 0UL);            /* PA_SC_CLIPRECT_1_TL */
    Ps4IbWrite(Ib, 0x40004000UL);   /* PA_SC_CLIPRECT_1_BR */
    Ps4IbWrite(Ib, 0UL);            /* PA_SC_CLIPRECT_2_TL */
    Ps4IbWrite(Ib, 0x40004000UL);   /* PA_SC_CLIPRECT_2_BR */
    Ps4IbWrite(Ib, 0UL);            /* PA_SC_CLIPRECT_3_TL */
    Ps4IbWrite(Ib, 0x40004000UL);   /* PA_SC_CLIPRECT_3_BR */
    Ps4IbWrite(Ib, 0xAA99AAAAUL);   /* PA_SC_EDGERULE */

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_GENERIC_SCISSOR_TL, 2UL);
    Ps4IbWrite(Ib, ScissorTl);
    Ps4IbWrite(Ib, ScissorBr);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_VPORT_SCISSOR_0_TL, 2UL);
    Ps4IbWrite(Ib, ScissorTl);
    Ps4IbWrite(Ib, ScissorBr);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_VPORT_ZMIN_0, 2UL);
    Ps4IbWrite(Ib, Ps4FloatToBits(0.0f));
    Ps4IbWrite(Ib, Ps4FloatToBits(1.0f));

    Ps4Gfx3dEmitViewport(Ib, ViewportX, ViewportY, ViewportWidth, ViewportHeight, YUp);

    /* Clip, setup, vertex transform engine, guardband, and AA masks */
    Ps4IbSetContextRegSeq(Ib, mmPA_CL_CLIP_CNTL, 3UL);
    Ps4IbWrite(Ib, (1UL << 24));    /* PA_CL_CLIP_CNTL: DX_LINEAR_ATTR_CLIP_ENA, OpenGL Z [-W,+W] */
    Ps4IbWrite(Ib, 0UL);            /* PA_SU_SC_MODE_CNTL: solid fill, no face culling */
    Ps4IbWrite(Ib, 0x0000043FUL);   /* PA_CL_VTE_CNTL: XYZ scale+offset + VTX_W0_FMT */
    Ps4IbSetContextReg(Ib, mmPA_CL_VS_OUT_CNTL, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_MODE_CNTL_0, 2UL);
    Ps4IbWrite(Ib, CIK_PA_SC_VPORT_SCISSOR_ENABLE);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_LINE_CNTL, 7UL);
    Ps4IbWrite(Ib, 0x00001000UL);   /* PA_SC_LINE_CNTL */
    Ps4IbWrite(Ib, 0UL);            /* PA_SC_AA_CONFIG (1x MSAA off) */
    Ps4IbWrite(Ib, 0x00000005UL);   /* PA_SU_VTX_CNTL: PIX_CENTER=1, ROUND_TO_EVEN */
    Ps4IbWrite(Ib, 0x3F800000UL);   /* PA_CL_GB_VERT_CLIP_ADJ = 1.0f */
    Ps4IbWrite(Ib, 0x3F800000UL);   /* PA_CL_GB_VERT_DISC_ADJ = 1.0f */
    Ps4IbWrite(Ib, 0x3F800000UL);   /* PA_CL_GB_HORZ_CLIP_ADJ = 1.0f */
    Ps4IbWrite(Ib, 0x3F800000UL);   /* PA_CL_GB_HORZ_DISC_ADJ = 1.0f */

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_AA_MASK_X0Y0_X1Y0, 2UL);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);

    /* Depth/stencil disabled */
    Ps4IbSetContextRegSeq(Ib, mmDB_RENDER_CONTROL, 5UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmDB_Z_INFO, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextReg(Ib, mmDB_DEPTH_CONTROL, 0UL);
    Ps4IbSetContextReg(Ib, mmDB_SHADER_CONTROL, 0UL);
    Ps4IbSetContextRegSeq(Ib, mmDB_STENCIL_CONTROL, 3UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    /* Color Buffer MRT0: linear 32-bit B8G8R8A8_UNORM (LE 0xAARRGGBB) */
    Ps4IbSetContextRegSeq(Ib, mmCB_TARGET_MASK, 2UL);
    Ps4IbWrite(Ib, CbTargetMask & 0x0000000FUL);
    Ps4IbWrite(Ib, 0x0000000FUL);

    Ps4IbSetColorBlend(Ib, 0UL, FALSE);

    Ps4IbSetContextRegSeq(Ib, mmCB_BLEND_RED, 4UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextReg(Ib, mmCB_COLOR_CONTROL, CIK_CB_MODE_NORMAL | CIK_CB_ROP3_COPY);

    CbColor0Info = (CIK_COLOR_8_8_8_8 << 2) |
                   (CIK_NUMBER_UNORM << 8) |
                   (CIK_SWAP_ALT << 11) |
                   CIK_CB_INFO_BLEND_CLAMP |
                   CIK_CB_INFO_FMASK_COMP_DISABLE |
                   (UseLinearGeneral ? CIK_CB_INFO_LINEAR_GENERAL : 0UL);

    CbColor0Attrib = UseLinearGeneral ?
        PS4_GFX3D_TILE_LINEAR_GENERAL : PS4_GFX3D_TILE_LINEAR_ALIGNED;

    Ps4IbSetContextRegSeq(Ib, mmCB_COLOR0_BASE, 6UL);
    Ps4IbWrite(Ib, (ULONG)(TargetMcAddr >> 8));
    Ps4IbWrite(Ib, PitchTileMax);
    Ps4IbWrite(Ib, SliceTileMax);
    Ps4IbWrite(Ib, 0UL);            /* CB_COLOR0_VIEW */
    Ps4IbWrite(Ib, CbColor0Info);
    Ps4IbWrite(Ib, CbColor0Attrib);

    Ps4IbSetContextReg(Ib, mmCB_COLOR0_CMASK, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR0_FMASK, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR1_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR2_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR3_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR4_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR5_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR6_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR7_INFO, 0UL);

    /* VGT / IA fixed-function pipeline setup */
    Ps4IbSetContextRegSeq(Ib, mmVGT_MAX_VTX_INDX, 3UL);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextReg(Ib, mmVGT_MULTI_PRIM_IB_RESET_EN, 0UL);
    Ps4IbSetContextReg(Ib, mmIA_MULTI_VGT_PARAM, 0x000000FFUL);
    Ps4IbSetContextReg(Ib, mmVGT_GS_MODE, 0UL);
    Ps4IbSetContextReg(Ib, mmVGT_PRIMITIVEID_EN, 0UL);
    Ps4IbSetContextRegSeq(Ib, mmVGT_REUSE_OFF, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbSetContextReg(Ib, mmVGT_SHADER_STAGES_EN, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmVGT_VERTEX_REUSE_BLOCK_CNTL, 2UL);
    Ps4IbWrite(Ib, 0x0000000EUL);
    Ps4IbWrite(Ib, 0x00000010UL);

    /* Common SPI shader export / interpolator formats */
    Ps4IbSetContextReg(Ib, mmSPI_TMPRING_SIZE, 0UL);
    Ps4IbSetContextRegSeq(Ib, mmSPI_SHADER_POS_FORMAT, 3UL);
    Ps4IbWrite(Ib, CIK_SPI_SHADER_4COMP);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, CIK_SPI_SHADER_32_ABGR);

    Ps4IbSetContextRegSeq(Ib, mmSPI_PS_INPUT_ENA, 3UL);
    Ps4IbWrite(Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
    Ps4IbWrite(Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
    Ps4IbWrite(Ib, 0UL);            /* SPI_INTERP_CONTROL_0 */

    Ps4IbSetContextReg(Ib, mmSPI_BARYC_CNTL, 0UL);

    /* Enable all CUs per SH for both VS and PS */
    Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_VS, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
    Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_PS, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
}

static VOID
Ps4Gfx3dEmitDrawPass(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG VboMcAddr,
    _In_ ULONG VertexCount,
    _In_ ULONG PrimType,
    _In_ BOOLEAN AlphaBlend,
    _In_ BOOLEAN Textured,
    _In_ BOOLEAN TexNearest,
    _In_ BOOLEAN TexRepeat,
    _In_ ULONGLONG TextureMcAddr,
    _In_ ULONG TextureWidth,
    _In_ ULONG TextureHeight,
    _In_ ULONG TexturePitchPixels,
    _In_ ULONGLONG MvpMcAddr)
{
    ULONG VbDesc[4];
    ULONG ImgDesc[8];
    ULONG SampDesc[4];
    BOOLEAN UseMvp = (MvpMcAddr != 0ULL);
    ULONGLONG VsMcAddr = UseMvp
        ? (Textured ? Gfx3d->VsTexMvpMcAddr : Gfx3d->VsColorMvpMcAddr)
        : (Textured ? Gfx3d->VsTexMcAddr : Gfx3d->VsColorMcAddr);
    ULONGLONG PsMcAddr = Textured ? Gfx3d->PsTexMcAddr : Gfx3d->PsColorMcAddr;
    ULONG VsRsrc1 = UseMvp
        ? (Textured ? PS4_GCN_RSRC1_VS_TEX_MVP : PS4_GCN_RSRC1_VS_COLOR_MVP)
        : (Textured ? PS4_GCN_RSRC1_VS_TEX : PS4_GCN_RSRC1_VS_COLOR);
    ULONG VsRsrc2 = UseMvp
        ? (Textured ? PS4_GCN_RSRC2_VS_TEX_MVP : PS4_GCN_RSRC2_VS_COLOR_MVP)
        : (Textured ? PS4_GCN_RSRC2_VS_TEX : PS4_GCN_RSRC2_VS_COLOR);
    ULONG PsRsrc1 = Textured ? PS4_GCN_RSRC1_PS_TEX : PS4_GCN_RSRC1_PS_COLOR;
    ULONG PsRsrc2 = Textured ? PS4_GCN_RSRC2_PS_TEX : PS4_GCN_RSRC2_PS_COLOR;
    ULONG i;

    Ps4Gfx3dBuildBufDesc(VboMcAddr, VertexCount * (ULONG)sizeof(PS4GPU_VERTEX), TRUE, VbDesc);

    /* Blend state */
    Ps4IbSetColorBlend(Ib, AlphaBlend ? CIK_CB_BLEND0_ALPHA_OVER : 0UL, FALSE);

    /* VS -> PS parameter routing */
    Ps4IbSetContextReg(Ib, mmSPI_VS_OUT_CONFIG, Textured ? (1UL << 1) : 0UL);
    Ps4IbSetContextReg(Ib, mmSPI_PS_IN_CONTROL, Textured ? 2UL : 1UL);
    if (Textured)
    {
        Ps4IbSetContextRegSeq(Ib, mmSPI_PS_INPUT_CNTL_0, 2UL);
        Ps4IbWrite(Ib, 0UL); /* attr0 <- param0 (RGBA) */
        Ps4IbWrite(Ib, 1UL); /* attr1 <- param1 (UV) */
    }
    else
    {
        Ps4IbSetContextReg(Ib, mmSPI_PS_INPUT_CNTL_0, 0UL);
    }

    /* Vertex shader program + V# in s[0:3] (+ 64-byte MVP C# in s[4:7] when UseMvp) */
    if (UseMvp)
    {
        ULONG CbufDesc[4];
        Ps4Gfx3dBuildBufDesc(MvpMcAddr, 64UL, FALSE, CbufDesc);

        Ps4IbSetShRegSeq(Ib, mmSPI_SHADER_PGM_LO_VS, 12UL, FALSE);
        Ps4IbWrite(Ib, (ULONG)(VsMcAddr >> 8));
        Ps4IbWrite(Ib, (ULONG)(VsMcAddr >> 40));
        Ps4IbWrite(Ib, VsRsrc1);
        Ps4IbWrite(Ib, VsRsrc2);
        for (i = 0; i < 4; i++)
            Ps4IbWrite(Ib, VbDesc[i]);
        for (i = 0; i < 4; i++)
            Ps4IbWrite(Ib, CbufDesc[i]);
    }
    else
    {
        Ps4IbSetShRegSeq(Ib, mmSPI_SHADER_PGM_LO_VS, 8UL, FALSE);
        Ps4IbWrite(Ib, (ULONG)(VsMcAddr >> 8));
        Ps4IbWrite(Ib, (ULONG)(VsMcAddr >> 40));
        Ps4IbWrite(Ib, VsRsrc1);
        Ps4IbWrite(Ib, VsRsrc2);
        for (i = 0; i < 4; i++)
            Ps4IbWrite(Ib, VbDesc[i]);
    }

    /* Pixel shader program (+ T# in s[0:7] and S# in s[8:11] when textured) */
    if (Textured)
    {
        Ps4Gfx3dBuildImgDesc(TextureMcAddr, TextureWidth, TextureHeight, TexturePitchPixels, ImgDesc);
        Ps4Gfx3dBuildSampDesc(TexNearest, TexRepeat, SampDesc);

        Ps4IbSetShRegSeq(Ib, mmSPI_SHADER_PGM_LO_PS, 16UL, FALSE);
        Ps4IbWrite(Ib, (ULONG)(PsMcAddr >> 8));
        Ps4IbWrite(Ib, (ULONG)(PsMcAddr >> 40));
        Ps4IbWrite(Ib, PsRsrc1);
        Ps4IbWrite(Ib, PsRsrc2);
        for (i = 0; i < 8; i++)
            Ps4IbWrite(Ib, ImgDesc[i]);
        for (i = 0; i < 4; i++)
            Ps4IbWrite(Ib, SampDesc[i]);
    }
    else
    {
        Ps4IbSetShRegSeq(Ib, mmSPI_SHADER_PGM_LO_PS, 4UL, FALSE);
        Ps4IbWrite(Ib, (ULONG)(PsMcAddr >> 8));
        Ps4IbWrite(Ib, (ULONG)(PsMcAddr >> 40));
        Ps4IbWrite(Ib, PsRsrc1);
        Ps4IbWrite(Ib, PsRsrc2);
    }

    /* Issue auto-indexed draw */
    Ps4IbSetUconfigReg(Ib, mmVGT_PRIMITIVE_TYPE, PrimType);

    Ps4IbWrite(Ib, PM4_PACKET3(PM4_NUM_INSTANCES, 0UL));
    Ps4IbWrite(Ib, 1UL);

    Ps4IbWrite(Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
    Ps4IbWrite(Ib, 0UL);

    Ps4IbWrite(Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
    Ps4IbWrite(Ib, VertexCount);
    Ps4IbWrite(Ib, CIK_DI_SRC_SEL_AUTO_INDEX);
}

static VOID
Ps4Gfx3dEmitPostDrawFlush(
    _Inout_ PPS4_IB_BUILDER Ib)
{
    Ps4IbEventWrite(Ib, PM4_EVENT_PS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
    Ps4IbEventWrite(Ib, PM4_EVENT_CACHE_FLUSH_AND_INV, PM4_EVENT_INDEX_GENERIC);
    Ps4IbSurfaceSync(Ib,
                     PM4_CB0_DEST_BASE_ENA |
                     PM4_CB_ACTION_ENA |
                     PM4_TC_WB_ACTION_ENA |
                     PM4_TC_ACTION_ENA |
                     PM4_TCL1_ACTION_ENA);
}

/* ============================================================================
 * Public API: Lifecycle
 * ============================================================================ */

NTSTATUS
Ps4Gfx3dInit(
    _Out_ PPS4_GFX3D_STATE Gfx3d,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    NTSTATUS Status;
    PUCHAR ShaderBaseVa;

    if (Gfx3d == NULL || Gmc == NULL || Gfx == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Gfx3d, sizeof(*Gfx3d));
    Gfx3d->Gmc = Gmc;
    Gfx3d->Gfx = Gfx;
    Gfx3d->Sdma = Sdma;
    Gfx3d->RenderTestStatus = STATUS_PENDING;
    Gfx3d->ComputeTestStatus = STATUS_PENDING;
    KeInitializeMutex(&Gfx3d->Lock, 0);
    KeInitializeMutex(&Gfx3d->SmokeLock, 0);

    if (!Gmc->Initialized || !Gmc->GartReady || !Gfx->Initialized || !Gfx->GfxRing.Ready)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D skipped (GMC/GFX7 ring not ready)\n");
        return STATUS_DEVICE_NOT_READY;
    }

    Status = Ps4Gmc7GttAlloc(Gmc, PS4_GFX3D_SHADER_BO_BYTES, TRUE, &Gfx3d->ShaderBo);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = Ps4Gmc7GttAlloc(Gmc, PS4_GFX3D_IB_BYTES, TRUE, &Gfx3d->IbBo);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = Ps4Gmc7GttAlloc(Gmc, PS4_GFX3D_VBO_BYTES, TRUE, &Gfx3d->VboBo);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* Upload all verified GCN 1.1 (bonaire/gfx704) shader binaries at 256-byte alignment */
    ShaderBaseVa = (PUCHAR)Gfx3d->ShaderBo.CpuVa;
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_COLOR_OFFSET,           Ps4GcnVsColor,         sizeof(Ps4GcnVsColor));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_COLOR_OFFSET,           Ps4GcnPsColor,         sizeof(Ps4GcnPsColor));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_TEX_OFFSET,             Ps4GcnVsTex,           sizeof(Ps4GcnVsTex));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_TEX_OFFSET,             Ps4GcnPsTex,           sizeof(Ps4GcnPsTex));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_VOLUME_BLIT_OFFSET,     Ps4GcnPsVolumeBlit,    sizeof(Ps4GcnPsVolumeBlit));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_STORE_PROBE_OFFSET,     Ps4GcnCsStoreProbe,    sizeof(Ps4GcnCsStoreProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_STATS_PROBE_OFFSET,     Ps4GcnCsStatsProbe,    sizeof(Ps4GcnCsStatsProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_OCCLUSION_PROBE_OFFSET, Ps4GcnCsOcclusionProbe, sizeof(Ps4GcnCsOcclusionProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET, Ps4GcnVsOcclusionProbe, sizeof(Ps4GcnVsOcclusionProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET, Ps4GcnPsOcclusionProbe, sizeof(Ps4GcnPsOcclusionProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_RESOLVE4_OFFSET, Ps4GcnCsResolve4, sizeof(Ps4GcnCsResolve4));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_RESOLVE8_OFFSET, Ps4GcnCsResolve8, sizeof(Ps4GcnCsResolve8));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_MSAA_SAMPLE_OFFSET, Ps4GcnCsMsaaSample, sizeof(Ps4GcnCsMsaaSample));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_FMASK_SAMPLE_OFFSET, Ps4GcnCsFmaskSample, sizeof(Ps4GcnCsFmaskSample));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_SRGB_RESOLVE_OFFSET, Ps4GcnCsSrgbResolve, sizeof(Ps4GcnCsSrgbResolve));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET, Ps4GcnPsMsaaIntegerClear, sizeof(Ps4GcnPsMsaaIntegerClear));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_MSAA_INTEGER32_CLEAR_OFFSET, Ps4GcnPsMsaaInteger32Clear, sizeof(Ps4GcnPsMsaaInteger32Clear));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_SO_PROBE_OFFSET, Ps4GcnVsSoProbe, sizeof(Ps4GcnVsSoProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_MSAA_ARRAY_OFFSET, Ps4GcnCsMsaaArraySample, sizeof(Ps4GcnCsMsaaArraySample));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_SO_DXBC_PROBE_OFFSET, Ps4GcnVsSoDxbcProbe, sizeof(Ps4GcnVsSoDxbcProbe));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_FMASK_ARRAY_OFFSET, Ps4GcnCsFmaskArraySample, sizeof(Ps4GcnCsFmaskArraySample));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET, Ps4GcnPsMsaaIntegerDraw, sizeof(Ps4GcnPsMsaaIntegerDraw));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_SO_SLOTS_PROBE_OFFSET, Ps4SoSlotsProbeVsCode, sizeof(Ps4SoSlotsProbeVsCode));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_MAD_OFFSET,             Ps4GcnCsMad,           sizeof(Ps4GcnCsMad));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_COLOR_MVP_OFFSET,       Ps4GcnVsColorMvp,      sizeof(Ps4GcnVsColorMvp));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_VS_TEX_MVP_OFFSET,         Ps4GcnVsTexMvp,        sizeof(Ps4GcnVsTexMvp));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_CLEAR_RAW_OFFSET,       Ps4GcnCsClearRaw,      sizeof(Ps4GcnCsClearRaw));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_CLEAR_TYPED_BUF_OFFSET, Ps4GcnCsClearTypedBuf, sizeof(Ps4GcnCsClearTypedBuf));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_CLEAR_IMG_OFFSET,       Ps4GcnCsClearImg,      sizeof(Ps4GcnCsClearImg));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_CLEAR_IMG_DA_OFFSET,    Ps4GcnCsClearImgDa,    sizeof(Ps4GcnCsClearImgDa));
    RtlCopyMemory(ShaderBaseVa + PS4_GCN_CS_CLEAR_IMG_1D_DA_OFFSET, Ps4GcnCsClearImg1dDa,  sizeof(Ps4GcnCsClearImg1dDa));
    KeMemoryBarrier();

    Gfx3d->VsColorMcAddr         = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_COLOR_OFFSET;
    Gfx3d->PsColorMcAddr         = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_COLOR_OFFSET;
    Gfx3d->VsTexMcAddr           = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_TEX_OFFSET;
    Gfx3d->PsTexMcAddr           = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_TEX_OFFSET;
    Gfx3d->CsMadMcAddr           = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_MAD_OFFSET;
    Gfx3d->VsColorMvpMcAddr      = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_COLOR_MVP_OFFSET;
    Gfx3d->VsTexMvpMcAddr        = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_TEX_MVP_OFFSET;
    Gfx3d->CsClearRawMcAddr      = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_CLEAR_RAW_OFFSET;
    Gfx3d->CsClearTypedBufMcAddr = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_CLEAR_TYPED_BUF_OFFSET;
    Gfx3d->CsClearImgMcAddr      = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_CLEAR_IMG_OFFSET;
    Gfx3d->CsClearImgDaMcAddr    = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_CLEAR_IMG_DA_OFFSET;
    Gfx3d->CsClearImg1dDaMcAddr  = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_CLEAR_IMG_1D_DA_OFFSET;

    Gfx3d->Initialized = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: GFX3D ready (ShaderBO=0x%I64X IbBO=0x%I64X VboBO=0x%I64X ComputeRing=%u)\n",
              Gfx3d->ShaderBo.GpuMcAddr,
              Gfx3d->IbBo.GpuMcAddr,
              Gfx3d->VboBo.GpuMcAddr,
              Gfx->ComputeRing.Ready ? 1UL : 0UL);

    return STATUS_SUCCESS;

Fail:
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D init failed (status=0x%08lX)\n", Status);
    Ps4Gfx3dShutdown(Gfx3d);
    return Status;
}

VOID
Ps4Gfx3dShutdown(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    if (Gfx3d == NULL)
        return;

    Gfx3d->Initialized = FALSE;

    if (Gfx3d->Gfx != NULL && Gfx3d->Gfx->Initialized)
    {
        Ps4WaitRingIdleBeforeReuse(Gfx3d->Gfx, FALSE);
        Ps4WaitRingIdleBeforeReuse(Gfx3d->Gfx, TRUE);
    }

    if (Gfx3d->Gmc != NULL)
    {
        if (Gfx3d->SmokeRenderBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->SmokeRenderBo);
        if (Gfx3d->SmokeSrcBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->SmokeSrcBo);
        if (Gfx3d->SmokeDstBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->SmokeDstBo);

        if (Gfx3d->ResolveProbeBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->ResolveProbeBo);

        if (Gfx3d->VboBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->VboBo);

        if (Gfx3d->IbBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->IbBo);

        if (Gfx3d->ShaderBo.Size != 0)
            Ps4Gmc7GttFree(Gfx3d->Gmc, &Gfx3d->ShaderBo);
    }
}

/* ============================================================================
 * Public API: Clear Render Target
 * ============================================================================ */

NTSTATUS
Ps4Gfx3dClearEx(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ ULONG ArgbColor,
    _In_ BOOLEAN WaitIdle,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence)
{
    NTSTATUS Status;
    ULONGLONG Fence = 0;

    if (OutFence != NULL)
        *OutFence = 0;

    if (Gfx3d == NULL || !Gfx3d->Initialized || Gfx3d->Gmc == NULL || Gfx3d->Gfx == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (TargetMcAddr == 0 ||
        Width == 0 || Width > PS4_GFX3D_MAX_DIM ||
        Height == 0 || Height > PS4_GFX3D_MAX_DIM ||
        PitchPixels < Width || PitchPixels > PS4_GFX3D_MAX_DIM)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * Preferred path: clear via GFX7 3D fullscreen triangle on GFX Ring 0 so
     * clears are strictly FIFO-ordered with subsequent Ps4Gfx3dDraw calls and
     * return a valid GFX Ring 0 fence.
     */
    if (Gfx3d->Gfx->GfxRing.Ready &&
        (TargetMcAddr & 0xFFULL) == 0 &&
        (PitchPixels & 7UL) == 0)
    {
        PS4_GFX3D_DRAW_PARAMS Params;

        RtlZeroMemory(&Params, sizeof(Params));
        Params.TargetMcAddr = TargetMcAddr;
        Params.Width = Width;
        Params.Height = Height;
        Params.PitchPixels = PitchPixels;
        Params.ClearColorArgb = ArgbColor;
        Params.Flags = PS4GPU_DRAW_FLAG_CLEAR_ONLY |
                       (WaitIdle ? PS4GPU_DRAW_FLAG_WAIT_IDLE : 0UL);
        Params.WaitMemGpuAddr = WaitMemGpuAddr;
        Params.WaitMemRef = WaitMemRef;

        return Ps4Gfx3dDrawEx2(Gfx3d, &Params, OutFence, NULL);
    }

    /* Fallback path: sDMA constant fill for non-CB-aligned pitches/addresses */
    if (Gfx3d->Sdma != NULL && Gfx3d->Sdma->Initialized && (TargetMcAddr & 3ULL) == 0)
    {
        if (PitchPixels == Width)
        {
            Status = Ps4SdmaFill(Gfx3d->Sdma,
                                 TargetMcAddr,
                                 ArgbColor,
                                 Width * Height * 4UL,
                                 &Fence);
        }
        else
        {
            ULONG y;
            Status = STATUS_SUCCESS;
            for (y = 0; y < Height; y++)
            {
                ULONGLONG RowAddr = TargetMcAddr + ((ULONGLONG)y * (ULONGLONG)PitchPixels * 4ULL);
                Status = Ps4SdmaFill(Gfx3d->Sdma, RowAddr, ArgbColor, Width * 4UL, &Fence);
                if (!NT_SUCCESS(Status))
                    break;
            }
        }

        if (NT_SUCCESS(Status))
        {
            /* Wait on sDMA completion so cross-ring ordering with GFX7 is preserved */
            Status = Ps4SdmaWaitFence(Gfx3d->Sdma, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            KeMemoryBarrier();
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        }

        if (NT_SUCCESS(Status))
            InterlockedIncrement64(&Gfx3d->ClearCount);

        if (OutFence != NULL)
            *OutFence = Fence;

        return Status;
    }

    return STATUS_INVALID_PARAMETER;
}

NTSTATUS
Ps4Gfx3dClear(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ ULONG ArgbColor,
    _In_ BOOLEAN WaitIdle,
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4Gfx3dClearEx(Gfx3d,
                           TargetMcAddr,
                           Width,
                           Height,
                           PitchPixels,
                           ArgbColor,
                           WaitIdle,
                           0ULL,
                           0UL,
                           OutFence);
}

/* ============================================================================
 * Public API: Hardware 3D Triangle Draw (inline vertices or user BO vertices)
 * ============================================================================ */

NTSTATUS
Ps4Gfx3dDrawEx2(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_GFX3D_DRAW_PARAMS *Params,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs)
{
    ULONG Flags;
    BOOLEAN ClearOnly;
    BOOLEAN ClearFirst;
    BOOLEAN DoClear;
    BOOLEAN DoDraw;
    BOOLEAN AlphaBlend;
    BOOLEAN Textured;
    BOOLEAN TriStrip;
    BOOLEAN WaitIdle;
    BOOLEAN UseMvp;
    BOOLEAN YUp;
    BOOLEAN UseCustomViewport;
    BOOLEAN UseScissor;
    BOOLEAN UseColorMask;
    BOOLEAN TexNearest;
    BOOLEAN TexRepeat;
    ULONG DrawVertexCount = 0;
    ULONG ScX = 0;
    ULONG ScY = 0;
    ULONG ScRight;
    ULONG ScBottom;
    ULONG ScissorTl;
    ULONG ScissorBr;
    ULONG CbTargetMask;
    LONG DrawVpX;
    LONG DrawVpY;
    ULONG DrawVpW;
    ULONG DrawVpH;
    PS4_IB_BUILDER Ib;
    PULONG IbCpu;
    ULONGLONG IbGpu;
    ULONGLONG VboDrawGpu = 0ULL;
    ULONGLONG MvpMcAddr = 0ULL;
    ULONG Slot;
    SIZE_T IbOff;
    SIZE_T VboOff;
    LARGE_INTEGER Freq, Start, End;
    ULONGLONG Fence = 0;
    NTSTATUS Status;

    if (OutFence != NULL)
        *OutFence = 0;
    if (OutDurationUs != NULL)
        *OutDurationUs = 0;

    if (Gfx3d == NULL || !Gfx3d->Initialized || Gfx3d->Gmc == NULL || Gfx3d->Gfx == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (!Gfx3d->Gfx->GfxRing.Ready)
        return STATUS_DEVICE_NOT_READY;

    if (Params == NULL)
        return STATUS_INVALID_PARAMETER;

    Flags = Params->Flags;
    ClearOnly = ((Flags & PS4GPU_DRAW_FLAG_CLEAR_ONLY) != 0);
    ClearFirst = ((Flags & PS4GPU_DRAW_FLAG_CLEAR_FIRST) != 0);
    DoClear = ClearOnly || ClearFirst;
    DoDraw = !ClearOnly;
    AlphaBlend = ((Flags & PS4GPU_DRAW_FLAG_ALPHA_BLEND) != 0);
    Textured = DoDraw && ((Flags & PS4GPU_DRAW_FLAG_TEXTURED) != 0);
    TriStrip = ((Flags & PS4GPU_DRAW_FLAG_TRIANGLE_STRIP) != 0);
    WaitIdle = ((Flags & PS4GPU_DRAW_FLAG_WAIT_IDLE) != 0);
    UseMvp = DoDraw && ((Flags & PS4GPU_DRAW_FLAG_USE_MVP) != 0) && (Params->MvpMatrix16 != NULL);
    YUp = ((Flags & PS4GPU_DRAW_FLAG_Y_UP) != 0);
    UseCustomViewport = ((Flags & PS4GPU_DRAW_FLAG_VIEWPORT) != 0) &&
                        (Params->ViewportWidth > 0UL) &&
                        (Params->ViewportHeight > 0UL);
    UseScissor = ((Flags & PS4GPU_DRAW_FLAG_SCISSOR) != 0);
    UseColorMask = ((Flags & PS4GPU_DRAW_FLAG_COLOR_MASK) != 0);
    TexNearest = ((Flags & PS4GPU_DRAW_FLAG_TEX_NEAREST) != 0);
    TexRepeat = ((Flags & PS4GPU_DRAW_FLAG_TEX_REPEAT) != 0);

    if (Params->TargetMcAddr == 0 || (Params->TargetMcAddr & 0xFFULL) != 0 ||
        Params->Width == 0 || Params->Width > PS4_GFX3D_MAX_DIM ||
        Params->Height == 0 || Params->Height > PS4_GFX3D_MAX_DIM ||
        Params->PitchPixels < Params->Width || Params->PitchPixels > PS4_GFX3D_MAX_DIM ||
        (Params->PitchPixels & 7UL) != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (DoDraw)
    {
        if (Params->InlineVertices != NULL)
        {
            if (Params->VertexCount < 3UL || Params->VertexCount > PS4GPU_GFX3D_MAX_VERTICES)
                return STATUS_INVALID_PARAMETER;
        }
        else
        {
            if (Params->ExternalVertexMcAddr == 0 || (Params->ExternalVertexMcAddr & 3ULL) != 0 ||
                Params->VertexCount < 3UL || Params->VertexCount > PS4GPU_GFX3D_MAX_BO_VERTICES)
            {
                return STATUS_INVALID_PARAMETER;
            }
        }

        DrawVertexCount = TriStrip ?
            Params->VertexCount :
            (Params->VertexCount - (Params->VertexCount % 3UL));
        if (DrawVertexCount < 3UL)
            return STATUS_INVALID_PARAMETER;
    }

    if (Textured)
    {
        if (Params->TextureMcAddr == 0 || (Params->TextureMcAddr & 0xFFULL) != 0 ||
            Params->TextureWidth == 0 || Params->TextureWidth > PS4_GFX3D_MAX_DIM ||
            Params->TextureHeight == 0 || Params->TextureHeight > PS4_GFX3D_MAX_DIM ||
            Params->TexturePitchPixels < Params->TextureWidth ||
            Params->TexturePitchPixels > PS4_GFX3D_MAX_DIM)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    ScRight = Params->Width;
    ScBottom = Params->Height;
    if (UseScissor)
    {
        ULONGLONG Right64 = (ULONGLONG)Params->ScissorX + (ULONGLONG)Params->ScissorWidth;
        ULONGLONG Bottom64 = (ULONGLONG)Params->ScissorY + (ULONGLONG)Params->ScissorHeight;

        ScX = (Params->ScissorX > Params->Width) ? Params->Width : Params->ScissorX;
        ScY = (Params->ScissorY > Params->Height) ? Params->Height : Params->ScissorY;
        ScRight = (Right64 > (ULONGLONG)Params->Width) ? Params->Width : (ULONG)Right64;
        ScBottom = (Bottom64 > (ULONGLONG)Params->Height) ? Params->Height : (ULONG)Bottom64;

        if (ScRight <= ScX || ScBottom <= ScY)
        {
            if (WaitIdle)
            {
                Ps4WaitRingIdleBeforeReuse(Gfx3d->Gfx, FALSE);
                KeMemoryBarrier();
                Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            }
            return STATUS_SUCCESS;
        }
    }

    ScissorTl = (1UL << 31) | ((ScY & 0x7FFFUL) << 16) | (ScX & 0x7FFFUL);
    ScissorBr = ((ScBottom & 0x7FFFUL) << 16) | (ScRight & 0x7FFFUL);
    CbTargetMask = UseColorMask ? (Params->ColorMask & 0x0000000FUL) : 0x0000000FUL;

    DrawVpX = UseCustomViewport ? Params->ViewportX : 0L;
    DrawVpY = UseCustomViewport ? Params->ViewportY : 0L;
    DrawVpW = UseCustomViewport ? Params->ViewportWidth : Params->Width;
    DrawVpH = UseCustomViewport ? Params->ViewportHeight : Params->Height;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
    {
        KeReleaseMutex(&Gfx3d->Lock, FALSE);
        return Status;
    }
    IbOff = (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    VboOff = (SIZE_T)Slot * PS4_GFX3D_VBO_SLOT_BYTES;

    if (DoClear)
    {
        PPS4GPU_VERTEX ClearVerts =
            (PPS4GPU_VERTEX)((PUCHAR)Gfx3d->VboBo.CpuVa + VboOff + PS4_GFX3D_VBO_CLEAR_OFFSET);
        Ps4Gfx3dFillClearTriVertices(ClearVerts, Params->ClearColorArgb);
    }

    if (DoDraw)
    {
        if (Params->InlineVertices != NULL)
        {
            PPS4GPU_VERTEX VboDraw =
                (PPS4GPU_VERTEX)((PUCHAR)Gfx3d->VboBo.CpuVa + VboOff + PS4_GFX3D_VBO_DRAW_OFFSET);
            VboDrawGpu = Gfx3d->VboBo.GpuMcAddr + (ULONGLONG)VboOff + PS4_GFX3D_VBO_DRAW_OFFSET;
            RtlCopyMemory(VboDraw, Params->InlineVertices, (SIZE_T)DrawVertexCount * sizeof(PS4GPU_VERTEX));
        }
        else
        {
            VboDrawGpu = Params->ExternalVertexMcAddr;
        }

        if (UseMvp)
        {
            PVOID MvpDst = (PUCHAR)Gfx3d->VboBo.CpuVa + VboOff + PS4_GFX3D_VBO_MVP_OFFSET;
            RtlCopyMemory(MvpDst, Params->MvpMatrix16, 16UL * sizeof(float));
            MvpMcAddr = Gfx3d->VboBo.GpuMcAddr + (ULONGLONG)VboOff + PS4_GFX3D_VBO_MVP_OFFSET;
        }
    }

    IbCpu = (PULONG)((PUCHAR)Gfx3d->IbBo.CpuVa + IbOff);
    IbGpu = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)IbOff;
    Ps4IbInit(&Ib, IbCpu, PS4_GFX3D_IB_SLOT_DWORDS);

    /*
     * Clear pass always uses the full-target viewport (0, 0, W, H) so the
     * oversized clear triangle covers the entire target and is clipped purely
     * by PA_SC_GENERIC_SCISSOR / PA_SC_VPORT_SCISSOR_0.
     */
    Ps4Gfx3dEmitBase3dState(&Ib,
                            Gfx3d,
                            Params->TargetMcAddr,
                            Params->Width,
                            Params->Height,
                            Params->PitchPixels,
                            DoClear ? 0L : DrawVpX,
                            DoClear ? 0L : DrawVpY,
                            DoClear ? Params->Width : DrawVpW,
                            DoClear ? Params->Height : DrawVpH,
                            DoClear ? FALSE : YUp,
                            ScissorTl,
                            ScissorBr,
                            CbTargetMask);

    if (DoClear)
    {
        Ps4Gfx3dEmitDrawPass(&Ib,
                             Gfx3d,
                             Gfx3d->VboBo.GpuMcAddr + (ULONGLONG)VboOff + PS4_GFX3D_VBO_CLEAR_OFFSET,
                             3UL,
                             CIK_DI_PT_TRILIST,
                             FALSE,
                             FALSE,
                             FALSE,
                             FALSE,
                             0ULL,
                             0UL,
                             0UL,
                             0UL,
                             0ULL);
        if (DoDraw)
        {
            Ps4IbEventWrite(&Ib, PM4_EVENT_PS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
            Ps4IbSurfaceSync(&Ib, PM4_CB0_DEST_BASE_ENA | PM4_CB_ACTION_ENA);
            if (UseCustomViewport || YUp)
            {
                Ps4Gfx3dEmitViewport(&Ib, DrawVpX, DrawVpY, DrawVpW, DrawVpH, YUp);
            }
        }
    }

    if (DoDraw)
    {
        Ps4Gfx3dEmitDrawPass(&Ib,
                             Gfx3d,
                             VboDrawGpu,
                             DrawVertexCount,
                             TriStrip ? CIK_DI_PT_TRISTRIP : CIK_DI_PT_TRILIST,
                             AlphaBlend,
                             Textured,
                             TexNearest,
                             TexRepeat,
                             Params->TextureMcAddr,
                             Params->TextureWidth,
                             Params->TextureHeight,
                             Params->TexturePitchPixels,
                             MvpMcAddr);
    }

    Ps4Gfx3dEmitPostDrawFlush(&Ib);

    if (Ib.Overflow)
    {
        KeReleaseMutex(&Gfx3d->Lock, FALSE);
        return STATUS_BUFFER_TOO_SMALL;
    }

    KeMemoryBarrier();

    Start = KeQueryPerformanceCounter(&Freq);

    Status = Ps4Gfx7SubmitIbWithWait(Gfx3d->Gfx,
                                     FALSE,
                                     IbGpu,
                                     Ib.Pos,
                                     0UL,
                                     Params->WaitMemGpuAddr,
                                     Params->WaitMemRef,
                                     &Fence);
    if (NT_SUCCESS(Status))
    {
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        InterlockedExchange(&Gfx3d->BaseStateInitialized, 1);
        InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    }

    KeReleaseMutex(&Gfx3d->Lock, FALSE);

    if (NT_SUCCESS(Status) && WaitIdle)
    {
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    }

    End = KeQueryPerformanceCounter(NULL);

    if (NT_SUCCESS(Status))
    {
        if (DoDraw)
            InterlockedIncrement64(&Gfx3d->DrawCount);
        if (DoClear)
            InterlockedIncrement64(&Gfx3d->ClearCount);
    }

    if (OutFence != NULL)
        *OutFence = Fence;
    if (OutDurationUs != NULL)
        *OutDurationUs = Ps4ElapsedUs(Start, End, Freq);

    return Status;
}

NTSTATUS
Ps4Gfx3dDraw(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ ULONGLONG TextureMcAddr,
    _In_ ULONG TextureWidth,
    _In_ ULONG TextureHeight,
    _In_ ULONG TexturePitchPixels,
    _In_ ULONG ClearColorArgb,
    _In_ ULONG Flags,
    _In_reads_(VertexCount) const PS4GPU_VERTEX *Vertices,
    _In_ ULONG VertexCount,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs)
{
    PS4_GFX3D_DRAW_PARAMS Params;

    if (Vertices == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.TargetMcAddr = TargetMcAddr;
    Params.Width = Width;
    Params.Height = Height;
    Params.PitchPixels = PitchPixels;
    Params.TextureMcAddr = TextureMcAddr;
    Params.TextureWidth = TextureWidth;
    Params.TextureHeight = TextureHeight;
    Params.TexturePitchPixels = TexturePitchPixels;
    Params.InlineVertices = Vertices;
    Params.VertexCount = VertexCount;
    Params.ClearColorArgb = ClearColorArgb;
    Params.Flags = Flags;

    return Ps4Gfx3dDrawEx2(Gfx3d, &Params, OutFence, OutDurationUs);
}

NTSTATUS
Ps4Gfx3dDrawFromBoEx(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ ULONGLONG TextureMcAddr,
    _In_ ULONG TextureWidth,
    _In_ ULONG TextureHeight,
    _In_ ULONG TexturePitchPixels,
    _In_ ULONGLONG VertexMcAddr,
    _In_ ULONG VertexCount,
    _In_ ULONG ClearColorArgb,
    _In_ ULONG Flags,
    _In_reads_opt_(16) const float *MvpMatrix16,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs)
{
    PS4_GFX3D_DRAW_PARAMS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.TargetMcAddr = TargetMcAddr;
    Params.Width = Width;
    Params.Height = Height;
    Params.PitchPixels = PitchPixels;
    Params.TextureMcAddr = TextureMcAddr;
    Params.TextureWidth = TextureWidth;
    Params.TextureHeight = TextureHeight;
    Params.TexturePitchPixels = TexturePitchPixels;
    Params.ExternalVertexMcAddr = VertexMcAddr;
    Params.VertexCount = VertexCount;
    Params.ClearColorArgb = ClearColorArgb;
    Params.Flags = Flags;
    Params.MvpMatrix16 = MvpMatrix16;

    return Ps4Gfx3dDrawEx2(Gfx3d, &Params, OutFence, OutDurationUs);
}

NTSTATUS
Ps4Gfx3dDrawFromBo(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ ULONGLONG TextureMcAddr,
    _In_ ULONG TextureWidth,
    _In_ ULONG TextureHeight,
    _In_ ULONG TexturePitchPixels,
    _In_ ULONGLONG VertexMcAddr,
    _In_ ULONG VertexCount,
    _In_ ULONG ClearColorArgb,
    _In_ ULONG Flags,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs)
{
    return Ps4Gfx3dDrawFromBoEx(Gfx3d,
                                TargetMcAddr,
                                Width,
                                Height,
                                PitchPixels,
                                TextureMcAddr,
                                TextureWidth,
                                TextureHeight,
                                TexturePitchPixels,
                                VertexMcAddr,
                                VertexCount,
                                ClearColorArgb,
                                Flags,
                                NULL,
                                OutFence,
                                OutDurationUs);
}

VOID
Ps4Gfx3dInvalidateState(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    if (Gfx3d == NULL || !Gfx3d->Initialized)
        return;

    InterlockedExchange(&Gfx3d->BaseStateInitialized, 0);
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
}

/* ============================================================================
 * Public API: Hardware Compute Shader (Dst[i] = Src[i] * Scale + Bias)
 * ============================================================================ */

static NTSTATUS
Ps4Gfx3dComputeMadInternal(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG ElementCount,
    _In_ float Scale,
    _In_ float Bias,
    _In_ BOOLEAN WaitIdle,
    _In_ BOOLEAN ForceGfxRing,
    _In_ ULONGLONG StoreProbeWbMcAddr,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs,
    _Out_opt_ PBOOLEAN OutIsCompute)
{
    const BOOLEAN StoreProbe = StoreProbeWbMcAddr != 0;
    BOOLEAN UseComputeRing;
    BOOLEAN GfxShaderTypeFlag;
    PS4_IB_BUILDER Ib;
    PULONG IbCpu;
    ULONGLONG IbGpu;
    ULONG SrcDesc[4];
    ULONG DstDesc[4];
    ULONG GroupsX;
    ULONG ByteSize;
    ULONGLONG ShaderMcAddr;
    LARGE_INTEGER Freq, Start, End;
    ULONGLONG Fence = 0;
    NTSTATUS Status;
    ULONG i;

    if (OutFence != NULL)
        *OutFence = 0;
    if (OutDurationUs != NULL)
        *OutDurationUs = 0;
    if (OutIsCompute != NULL)
        *OutIsCompute = FALSE;

    if (Gfx3d == NULL || !Gfx3d->Initialized || Gfx3d->Gmc == NULL || Gfx3d->Gfx == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (SrcMcAddr == 0 || DstMcAddr == 0 ||
        (SrcMcAddr & 3ULL) != 0 || (DstMcAddr & 3ULL) != 0 ||
        ElementCount == 0 || ElementCount > PS4_GFX3D_MAX_COMPUTE_ELEMENTS)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!ForceGfxRing && Gfx3d->Gfx->ComputeRing.Ready)
    {
        UseComputeRing = TRUE;
        GfxShaderTypeFlag = FALSE; /* MEC ring uses plain PACKET3 without shader-type bit */
    }
    else if (Gfx3d->Gfx->GfxRing.Ready)
    {
        UseComputeRing = FALSE;
        GfxShaderTypeFlag = TRUE;  /* GFX ring uses PACKET3_COMPUTE (bit 1 = compute) */
    }
    else
    {
        return STATUS_DEVICE_NOT_READY;
    }

    ByteSize = ElementCount * (ULONG)sizeof(float);
    GroupsX = (ElementCount + 63UL) / 64UL;
    ShaderMcAddr = StoreProbe ? Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_STORE_PROBE_OFFSET
                              : Gfx3d->CsMadMcAddr;
    Ps4Gfx3dBuildBufDesc(SrcMcAddr, ByteSize, TRUE, SrcDesc);
    Ps4Gfx3dBuildBufDesc(DstMcAddr, ByteSize, TRUE, DstDesc);

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    {
        ULONG Slot;
        SIZE_T IbOff;

        Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
        if (!NT_SUCCESS(Status))
        {
            KeReleaseMutex(&Gfx3d->Lock, FALSE);
            return Status;
        }
        IbOff = (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;

        IbCpu = (PULONG)((PUCHAR)Gfx3d->IbBo.CpuVa + IbOff);
        IbGpu = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)IbOff;
        Ps4IbInit(&Ib, IbCpu, PS4_GFX3D_IB_SLOT_DWORDS);

        /* Invalidate I$/K$/L1/L2 before dispatch */
        if (UseComputeRing)
        {
            Ps4IbAcquireMem(&Ib,
                            PM4_SH_ICACHE_ACTION_ENA |
                            PM4_SH_KCACHE_ACTION_ENA |
                            PM4_TC_ACTION_ENA |
                            PM4_TCL1_ACTION_ENA);
        }
        else
        {
            Ps4IbSurfaceSync(&Ib,
                             PM4_SH_ICACHE_ACTION_ENA |
                             PM4_SH_KCACHE_ACTION_ENA |
                             PM4_TC_ACTION_ENA |
                             PM4_TCL1_ACTION_ENA);
        }

        /* Program compute shader address, resources, workgroup dimensions, and SE masks */
        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_LO, 2UL, GfxShaderTypeFlag);
        Ps4IbWrite(&Ib, (ULONG)(ShaderMcAddr >> 8));
        Ps4IbWrite(&Ib, (ULONG)(ShaderMcAddr >> 40));

        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_RSRC1, 2UL, GfxShaderTypeFlag);
        Ps4IbWrite(&Ib, PS4_GCN_RSRC1_CS_MAD);
        Ps4IbWrite(&Ib, PS4_GCN_RSRC2_CS_MAD);

        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_START_X, 3UL, GfxShaderTypeFlag);
        Ps4IbWrite(&Ib, 0UL);
        Ps4IbWrite(&Ib, 0UL);
        Ps4IbWrite(&Ib, 0UL);

        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_NUM_THREAD_X, 3UL, GfxShaderTypeFlag);
        Ps4IbWrite(&Ib, StoreProbe ? 1UL : 64UL);
        Ps4IbWrite(&Ib, 1UL);
        Ps4IbWrite(&Ib, 1UL);

        Ps4IbSetShReg(&Ib, mmCOMPUTE_RESOURCE_LIMITS, 0UL, GfxShaderTypeFlag);
        Ps4IbSetShReg(&Ib, mmCOMPUTE_TMPRING_SIZE, 0UL, GfxShaderTypeFlag);

        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_STATIC_THREAD_MGMT_SE0, 2UL, GfxShaderTypeFlag);
        Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
        Ps4IbWrite(&Ib, 0xFFFFFFFFUL);

        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_STATIC_THREAD_MGMT_SE2, 2UL, GfxShaderTypeFlag);
        Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
        Ps4IbWrite(&Ib, 0xFFFFFFFFUL);

        /* User SGPRs s[0:10]: Src V#, Dst V#, ElementCount, Scale, Bias */
        Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_USER_DATA_0, 11UL, GfxShaderTypeFlag);
        for (i = 0; i < 4; i++)
            Ps4IbWrite(&Ib, SrcDesc[i]);
        for (i = 0; i < 4; i++)
            Ps4IbWrite(&Ib, DstDesc[i]);
        Ps4IbWrite(&Ib, ElementCount);
        Ps4IbWrite(&Ib, Ps4FloatToBits(Scale));
        Ps4IbWrite(&Ib, Ps4FloatToBits(Bias));

        /* Dispatch 1D grid of 64-lane wavefronts */
        Ps4IbWrite(&Ib, GfxShaderTypeFlag ?
                   PM4_PACKET3_COMPUTE(PM4_DISPATCH_DIRECT, 3UL) :
                   PM4_PACKET3(PM4_DISPATCH_DIRECT, 3UL));
        Ps4IbWrite(&Ib, GroupsX);
        Ps4IbWrite(&Ib, 1UL);
        Ps4IbWrite(&Ib, 1UL);
        Ps4IbWrite(&Ib, CIK_COMPUTE_DISPATCH_INITIATOR);

        /* Wait for all compute waves to retire and flush L1/L2 writeback to memory */
        Ps4IbEventWrite(&Ib, PM4_EVENT_CS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
        if (UseComputeRing)
        {
            Ps4IbAcquireMem(&Ib,
                            PM4_TC_WB_ACTION_ENA |
                            PM4_TC_ACTION_ENA |
                            PM4_TCL1_ACTION_ENA);
        }
        else
        {
            Ps4IbSurfaceSync(&Ib,
                             PM4_TC_WB_ACTION_ENA |
                             PM4_TC_ACTION_ENA |
                             PM4_TCL1_ACTION_ENA);
        }

        /* Use the same CP opcode and flags on the persistent WB page and the fresh GART page. */
        if (StoreProbe)
        {
            Ps4IbWriteConfirmedDword(&Ib, StoreProbeWbMcAddr, PS4_GFX3D_STORE_PROBE_WB_VALUE);
            Ps4IbWriteConfirmedDword(&Ib, DstMcAddr + sizeof(ULONG),
                                     PS4_GFX3D_STORE_PROBE_CP_VALUE);
        }

        if (Ib.Overflow)
        {
            KeReleaseMutex(&Gfx3d->Lock, FALSE);
            return STATUS_BUFFER_TOO_SMALL;
        }

        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);

        Start = KeQueryPerformanceCounter(&Freq);

        if (StoreProbe)
        {
            /* Do not publish against a known failed invalidate, or refresh the mapping under test. */
            KeWaitForSingleObject(&Gfx3d->Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
            Status = (!Gfx3d->Gmc->GartReady || Gfx3d->Gmc->GartMdlInvalidationFailed) ?
                STATUS_DEVICE_NOT_READY :
                Ps4Gfx7SubmitIb(Gfx3d->Gfx, UseComputeRing, IbGpu, Ib.Pos, 0UL, &Fence);
            KeReleaseMutex(&Gfx3d->Gmc->AllocLock, FALSE);
        }
        else
        {
            Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, UseComputeRing, IbGpu, Ib.Pos, 0UL, &Fence);
        }
        if (NT_SUCCESS(Status))
        {
            Gfx3d->SlotFence[Slot] = Fence;
            Gfx3d->SlotIsCompute[Slot] = UseComputeRing;
        }

        KeReleaseMutex(&Gfx3d->Lock, FALSE);

        if (NT_SUCCESS(Status) && WaitIdle)
        {
            Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, UseComputeRing, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            KeMemoryBarrier();
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        }

        End = KeQueryPerformanceCounter(NULL);
    }

    if (NT_SUCCESS(Status))
        InterlockedIncrement64(&Gfx3d->ComputeCount);

    if (OutFence != NULL)
        *OutFence = Fence;
    if (OutDurationUs != NULL)
        *OutDurationUs = Ps4ElapsedUs(Start, End, Freq);
    if (OutIsCompute != NULL && Fence != 0)
        *OutIsCompute = UseComputeRing;

    return Status;
}

NTSTATUS
Ps4Gfx3dComputeMad(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG ElementCount,
    _In_ float Scale,
    _In_ float Bias,
    _In_ BOOLEAN WaitIdle,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs,
    _Out_opt_ PBOOLEAN OutIsCompute)
{
    return Ps4Gfx3dComputeMadInternal(Gfx3d,
                                      SrcMcAddr,
                                      DstMcAddr,
                                      ElementCount,
                                      Scale,
                                      Bias,
                                      WaitIdle,
                                      FALSE,
                                      0ULL,
                                      OutFence,
                                      OutDurationUs,
                                      OutIsCompute);
}

/* ============================================================================
 * Public API: Hardware 3D Rasterizer + Compute Smoke Test
 * ============================================================================ */

static BOOLEAN
Ps4ChannelNear(
    _In_ ULONG Actual,
    _In_ ULONG Expected,
    _In_ ULONG Tolerance)
{
    ULONG Diff = (Actual >= Expected) ? (Actual - Expected) : (Expected - Actual);
    return (Diff <= Tolerance);
}

static BOOLEAN
Ps4Gfx3dLogStoreProbe(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_GPU_ALLOC *Src,
    _In_ const PS4_GPU_ALLOC *Dst,
    _In_ BOOLEAN ForceGfxRing)
{
    PPS4_GMC7_STATE Gmc = Gfx3d->Gmc;
    volatile ULONG *Word = (volatile ULONG *)Dst->CpuVa;
    NTSTATUS Status;
    ULONG WbSlot, ShaderValue = 0, CpValue = 0, WbValue = 0;
    ULONGLONG WbMcAddr;
    ULONGLONG Fence;
    BOOLEAN Unretired;

    /* Borrow a private word on the same long-lived GART page used by ring fences. */
    Status = Ps4Gmc7WbAlloc(Gmc, &WbSlot);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D constant-store probe skipped: no WB slot (0x%08lX)\n", Status);
        return FALSE;
    }
    WbMcAddr = Ps4Gmc7WbGpuAddr(Gmc, WbSlot);
    if (WbMcAddr == 0)
    {
        Ps4Gmc7WbFree(Gmc, WbSlot);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D constant-store probe skipped: no WB GPU address\n");
        return FALSE;
    }

    Word[0] = 0xDEADBEEFUL;
    Word[1] = 0xDEADBEEFUL;
    Ps4Gmc7WbWrite32(Gmc, WbSlot, 0xDEADBEEFUL);
    KeInvalidateRangeAllCaches(Dst->CpuVa, 2 * sizeof(ULONG));
    Status = Ps4Gfx3dComputeMadInternal(Gfx3d, Src->GpuMcAddr, Dst->GpuMcAddr,
                                       1UL, 0.0f, 0.0f, TRUE, ForceGfxRing,
                                       WbMcAddr, &Fence, NULL, NULL);
    Unretired = !NT_SUCCESS(Status) && Fence != 0;
    if (NT_SUCCESS(Status))
    {
        KeInvalidateRangeAllCaches(Dst->CpuVa, 2 * sizeof(ULONG));
        ShaderValue = Word[0];
        CpValue = Word[1];
        WbValue = Ps4Gmc7WbRead32(Gmc, WbSlot);
        if (ShaderValue != PS4_GCN_CS_STORE_PROBE_VALUE ||
            CpValue != PS4_GFX3D_STORE_PROBE_CP_VALUE ||
            WbValue != PS4_GFX3D_STORE_PROBE_WB_VALUE)
        {
            Status = STATUS_DATA_ERROR;
        }
    }
    /* On an unknown fence the slot stays reserved until GMC teardown, like the smoke BOs. */
    if (!Unretired)
        Ps4Gmc7WbFree(Gmc, WbSlot);

    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX3D %s constant-store probe status=0x%08lX fence=%I64u "
              "shader=0x%08lX expected=0x%08lX cp=0x%08lX expected=0x%08lX "
              "wb=0x%08lX expected=0x%08lX dstMC=0x%I64X wbMC=0x%I64X wbHeld=%u\n",
              (ForceGfxRing || !Gfx3d->Gfx->ComputeRing.Ready) ? "GFX" : "MEC",
              Status, Fence, ShaderValue, PS4_GCN_CS_STORE_PROBE_VALUE, CpValue,
              PS4_GFX3D_STORE_PROBE_CP_VALUE, WbValue, PS4_GFX3D_STORE_PROBE_WB_VALUE,
              Dst->GpuMcAddr, WbMcAddr, (ULONG)Unretired);
    return Unretired;
}

NTSTATUS
Ps4Gfx3dSmokeTest(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _Out_opt_ PPS4GPU_ESCAPE_GFX3D_TEST OutReport)
{
    const ULONG RtDim = 64UL;
    const ULONG ClearArgb = 0xFF102040UL;
    const ULONG ComputeCount = 1024UL;
    const float Scale = 2.5f;
    const float Bias = -3.75f;
    PS4_GPU_ALLOC RtBo;
    PS4_GPU_ALLOC SrcBo;
    PS4_GPU_ALLOC DstBo;
    NTSTATUS RenderStatus = STATUS_UNSUCCESSFUL;
    NTSTATUS ComputeStatus = STATUS_UNSUCCESSFUL;
    ULONG RenderDurationUs = 0;
    ULONG ComputeDurationUs = 0;
    ULONGLONG RenderFence = 0;
    ULONGLONG ComputeFence = 0;
    ULONG CornerPixel = 0;
    ULONG CenterPixel = 0;
    ULONG ComputeErrors = 0;
    ULONG i;
    BOOLEAN ComputePending = FALSE;

    if (OutReport != NULL)
    {
        OutReport->RenderStatus = STATUS_DEVICE_NOT_READY;
        OutReport->ComputeStatus = STATUS_DEVICE_NOT_READY;
        OutReport->RenderDurationUs = 0;
        OutReport->ComputeDurationUs = 0;
        OutReport->CornerPixelArgb = 0;
        OutReport->CenterPixelArgb = 0;
        OutReport->ComputeErrors = 0;
        OutReport->ComputeElements = 0;
        OutReport->RenderFence = 0;
        OutReport->ComputeFence = 0;
    }

    if (Gfx3d == NULL || !Gfx3d->Initialized || Gfx3d->Gmc == NULL || Gfx3d->Gfx == NULL)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Gfx3d->SmokeLock, Executive, KernelMode, FALSE, NULL);
    if (Gfx3d->SmokeRenderBo.Size != 0 || Gfx3d->SmokeSrcBo.Size != 0 ||
        Gfx3d->SmokeDstBo.Size != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D smoke skipped: previous probe backing retained\n");
        KeReleaseMutex(&Gfx3d->SmokeLock, FALSE);
        return STATUS_DEVICE_BUSY;
    }

    RtlZeroMemory(&RtBo, sizeof(RtBo));
    RtlZeroMemory(&SrcBo, sizeof(SrcBo));
    RtlZeroMemory(&DstBo, sizeof(DstBo));

    /* --------------------------------------------------------------------
     * Part 1: Hardware 3D Clear + Gouraud RGB Triangle Rasterization
     * -------------------------------------------------------------------- */
    RenderStatus = Ps4Gmc7GttAlloc(Gfx3d->Gmc, RtDim * RtDim * sizeof(ULONG), TRUE, &RtBo);
    if (NT_SUCCESS(RenderStatus))
    {
        PULONG Pixels = (PULONG)RtBo.CpuVa;
        PS4GPU_VERTEX TriVerts[3];

        for (i = 0; i < RtDim * RtDim; i++)
            Pixels[i] = 0xDEADBEEFUL;
        KeMemoryBarrier();

        RtlZeroMemory(TriVerts, sizeof(TriVerts));
        /* Top: Red */
        TriVerts[0].X =  0.00f; TriVerts[0].Y =  0.75f; TriVerts[0].Z = 0.0f; TriVerts[0].W = 1.0f;
        TriVerts[0].R =  1.00f; TriVerts[0].G =  0.00f; TriVerts[0].B = 0.0f; TriVerts[0].A = 1.0f;
        /* Bottom-Left: Green */
        TriVerts[1].X = -0.75f; TriVerts[1].Y = -0.75f; TriVerts[1].Z = 0.0f; TriVerts[1].W = 1.0f;
        TriVerts[1].R =  0.00f; TriVerts[1].G =  1.00f; TriVerts[1].B = 0.0f; TriVerts[1].A = 1.0f;
        /* Bottom-Right: Blue */
        TriVerts[2].X =  0.75f; TriVerts[2].Y = -0.75f; TriVerts[2].Z = 0.0f; TriVerts[2].W = 1.0f;
        TriVerts[2].R =  0.00f; TriVerts[2].G =  0.00f; TriVerts[2].B = 1.0f; TriVerts[2].A = 1.0f;

        RenderStatus = Ps4Gfx3dDraw(Gfx3d,
                                    RtBo.GpuMcAddr,
                                    RtDim,
                                    RtDim,
                                    RtDim,
                                    0,
                                    0,
                                    0,
                                    0,
                                    ClearArgb,
                                    PS4GPU_DRAW_FLAG_CLEAR_FIRST | PS4GPU_DRAW_FLAG_WAIT_IDLE,
                                    TriVerts,
                                    3UL,
                                    &RenderFence,
                                    &RenderDurationUs);

        if (!NT_SUCCESS(RenderStatus) && RenderFence != 0)
        {
            Gfx3d->SmokeRenderBo = RtBo;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D render smoke fence=%I64u unretired; retaining target\n", RenderFence);
            ComputeStatus = STATUS_DEVICE_NOT_READY;
            goto Report;
        }

        if (NT_SUCCESS(RenderStatus))
        {
            KeMemoryBarrier();
            CornerPixel = Pixels[(2UL * RtDim) + 2UL];
            CenterPixel = Pixels[(32UL * RtDim) + 32UL];

            ULONG cA = (CornerPixel >> 24) & 0xFFUL;
            ULONG cR = (CornerPixel >> 16) & 0xFFUL;
            ULONG cG = (CornerPixel >> 8)  & 0xFFUL;
            ULONG cB = (CornerPixel >> 0)  & 0xFFUL;

            ULONG mA = (CenterPixel >> 24) & 0xFFUL;
            ULONG mR = (CenterPixel >> 16) & 0xFFUL;
            ULONG mG = (CenterPixel >> 8)  & 0xFFUL;
            ULONG mB = (CenterPixel >> 0)  & 0xFFUL;

            BOOLEAN CornerOk = Ps4ChannelNear(cA, 0xFFUL, 2UL) &&
                               Ps4ChannelNear(cR, 0x10UL, 2UL) &&
                               Ps4ChannelNear(cG, 0x20UL, 2UL) &&
                               Ps4ChannelNear(cB, 0x40UL, 2UL);

            /* Center (32.5, 32.5) sits inside the RGB triangle (~R=0x7D, G=0x40, B=0x43) */
            BOOLEAN CenterOk = (CenterPixel != 0xDEADBEEFUL) &&
                               (CenterPixel != CornerPixel) &&
                               (mA >= 0xFEUL) &&
                               (mR >= 0x50UL) &&
                               (mG >= 0x28UL) &&
                               (mB >= 0x28UL);

            if (!CornerOk || !CenterOk)
                RenderStatus = STATUS_DATA_ERROR;
        }

        Ps4Gmc7GttFree(Gfx3d->Gmc, &RtBo);
        if (RtBo.Size != 0)
        {
            Gfx3d->SmokeRenderBo = RtBo;
            if (NT_SUCCESS(RenderStatus))
                RenderStatus = STATUS_DEVICE_NOT_READY;
            ComputeStatus = STATUS_DEVICE_NOT_READY;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D render smoke retained target after unconfirmed GART invalidate\n");
            goto Report;
        }
    }

    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX3D 3D smoke test %s (status=0x%08lX corner=0x%08lX center=0x%08lX fence=%I64u time=%lu us)\n",
              NT_SUCCESS(RenderStatus) ? "PASSED" : "FAILED",
              RenderStatus,
              CornerPixel,
              CenterPixel,
              RenderFence,
              RenderDurationUs);

    /* --------------------------------------------------------------------
     * Part 2: Hardware GCN 1.1 Compute Shader (Dst[i] = Src[i] * 2.5 - 3.75)
     * -------------------------------------------------------------------- */
    {
        ULONG Dst0Sample = 0;
        ULONG Exp0Sample = 0;
        BOOLEAN UsedMecRing = Gfx3d->Gfx->ComputeRing.Ready;

        ComputeStatus = Ps4Gmc7GttAlloc(Gfx3d->Gmc, ComputeCount * sizeof(float), TRUE, &SrcBo);
        if (NT_SUCCESS(ComputeStatus))
        {
            ComputeStatus = Ps4Gmc7GttAlloc(Gfx3d->Gmc, ComputeCount * sizeof(float), TRUE, &DstBo);
        }

        if (NT_SUCCESS(ComputeStatus))
        {
            float *Src = (float *)SrcBo.CpuVa;
            PULONG DstRaw = (PULONG)DstBo.CpuVa;

            for (i = 0; i < ComputeCount; i++)
            {
                Src[i] = ((float)i * 0.25f) - 100.0f;
                DstRaw[i] = 0xDEADBEEFUL;
            }
            {
                volatile float Prod0 = Src[0] * Scale;
                Exp0Sample = Ps4FloatToBits(Prod0 + Bias);
            }
            /* Publish the cached test data before submit and discard the CPU
             * view of the result only once the corresponding fence retires. */
            KeInvalidateRangeAllCaches(SrcBo.CpuVa, ComputeCount * sizeof(float));
            KeInvalidateRangeAllCaches(DstBo.CpuVa, ComputeCount * sizeof(float));

            ComputeStatus = Ps4Gfx3dComputeMadInternal(Gfx3d,
                                                       SrcBo.GpuMcAddr,
                                                       DstBo.GpuMcAddr,
                                                       ComputeCount,
                                                       Scale,
                                                       Bias,
                                                       TRUE,
                                                       FALSE,
                                                       0ULL,
                                                       &ComputeFence,
                                                       &ComputeDurationUs,
                                                       NULL);

            ComputePending = !NT_SUCCESS(ComputeStatus) && ComputeFence != 0;

            if (NT_SUCCESS(ComputeStatus))
            {
                KeInvalidateRangeAllCaches(DstBo.CpuVa, ComputeCount * sizeof(float));
                Dst0Sample = DstRaw[0];

                for (i = 0; i < ComputeCount; i++)
                {
                    /* Separate mul + add prevents FMA contraction to match v_mul_f32 + v_add_f32 */
                    volatile float Prod = Src[i] * Scale;
                    float Expected = Prod + Bias;
                    ULONG ExpBits = Ps4FloatToBits(Expected);

                    if (DstRaw[i] != ExpBits)
                        ComputeErrors++;
                }

                if (ComputeErrors != 0)
                    ComputeStatus = STATUS_DATA_ERROR;
            }

            if (ComputeErrors != 0)
                ComputePending = Ps4Gfx3dLogStoreProbe(Gfx3d, &SrcBo, &DstBo, FALSE);

            if (!ComputePending && !NT_SUCCESS(ComputeStatus) && UsedMecRing && Gfx3d->Gfx->GfxRing.Ready)
            {
                ULONG GfxErrors = 0;
                ULONGLONG GfxFence = 0;
                ULONG GfxDurUs = 0;
                NTSTATUS GfxStatus;

                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D MEC compute smoke failed (status=0x%08lX errors=%lu dst0=0x%08lX exp0=0x%08lX time=%lu us srcMC=0x%I64X/p=0x%I64X dstMC=0x%I64X/p=0x%I64X shP=0x%I64X); probing GFX compute fallback\n",
                          ComputeStatus, ComputeErrors, Dst0Sample, Exp0Sample, ComputeDurationUs,
                          SrcBo.GpuMcAddr, SrcBo.CpuPhys,
                          DstBo.GpuMcAddr, DstBo.CpuPhys,
                          Gfx3d->ShaderBo.CpuPhys);

                for (i = 0; i < ComputeCount; i++)
                    DstRaw[i] = 0xDEADBEEFUL;
                KeInvalidateRangeAllCaches(DstBo.CpuVa, ComputeCount * sizeof(float));

                GfxStatus = Ps4Gfx3dComputeMadInternal(Gfx3d,
                                                       SrcBo.GpuMcAddr,
                                                       DstBo.GpuMcAddr,
                                                       ComputeCount,
                                                       Scale,
                                                       Bias,
                                                       TRUE,
                                                       TRUE,
                                                       0ULL,
                                                       &GfxFence,
                                                       &GfxDurUs,
                                                       NULL);
                ComputePending = !NT_SUCCESS(GfxStatus) && GfxFence != 0;

                if (NT_SUCCESS(GfxStatus))
                {
                    KeInvalidateRangeAllCaches(DstBo.CpuVa, ComputeCount * sizeof(float));
                    Dst0Sample = DstRaw[0];

                    for (i = 0; i < ComputeCount; i++)
                    {
                        volatile float Prod = Src[i] * Scale;
                        float Expected = Prod + Bias;
                        ULONG ExpBits = Ps4FloatToBits(Expected);

                        if (DstRaw[i] != ExpBits)
                            GfxErrors++;
                    }
                    if (GfxErrors != 0)
                        GfxStatus = STATUS_DATA_ERROR;
                }

                if (NT_SUCCESS(GfxStatus))
                {
                    UsedMecRing = FALSE;
                    ComputeStatus = STATUS_SUCCESS;
                    ComputeErrors = 0;
                    ComputeFence = GfxFence;
                    ComputeDurationUs = GfxDurUs;
                    if (OutReport == NULL)
                    {
                        ComputeStatus = Ps4Gfx7CheckDrained(Gfx3d->Gfx);
                        if (ComputeStatus == STATUS_SUCCESS)
                            ComputeStatus = Ps4Gfx7StopComputeQueue(Gfx3d->Gfx);
                        if (ComputeStatus != STATUS_SUCCESS)
                            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D startup fallback could not retire MEC (0x%08lx)\n",
                                      (ULONG)ComputeStatus);
                    }
                }
                else
                {
                    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D GFX compute fallback also failed (status=0x%08lX errors=%lu dst0=0x%08lX exp0=0x%08lX time=%lu us)\n",
                              GfxStatus, GfxErrors, Dst0Sample, Exp0Sample, GfxDurUs);
                    if (GfxErrors != 0)
                        ComputePending = Ps4Gfx3dLogStoreProbe(Gfx3d, &SrcBo, &DstBo, TRUE);
                }
            }
        }

        if (ComputePending)
        {
            Gfx3d->SmokeSrcBo = SrcBo;
            Gfx3d->SmokeDstBo = DstBo;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D compute smoke has unretired DMA; retaining source and destination\n");
        }
        else
        {
            if (DstBo.Size != 0)
                Ps4Gmc7GttFree(Gfx3d->Gmc, &DstBo);
            if (SrcBo.Size != 0)
                Ps4Gmc7GttFree(Gfx3d->Gmc, &SrcBo);
            if (DstBo.Size != 0 || SrcBo.Size != 0)
            {
                Gfx3d->SmokeSrcBo = SrcBo;
                Gfx3d->SmokeDstBo = DstBo;
                if (NT_SUCCESS(ComputeStatus))
                    ComputeStatus = STATUS_DEVICE_NOT_READY;
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX3D compute smoke retained backing after unconfirmed GART invalidate\n");
            }
        }

        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX3D compute smoke test %s (status=0x%08lX elems=%lu errors=%lu dst0=0x%08lX exp0=0x%08lX ring=%s fence=%I64u time=%lu us)\n",
                  NT_SUCCESS(ComputeStatus) ? "PASSED" : "FAILED",
                  ComputeStatus,
                  ComputeCount,
                  ComputeErrors,
                  Dst0Sample,
                  Exp0Sample,
                  UsedMecRing ? "MEC" : "GFX",
                  ComputeFence,
                  ComputeDurationUs);
    }

Report:
    /* Store telemetry on state struct and optional escape report */
    Gfx3d->RenderTestStatus = RenderStatus;
    Gfx3d->ComputeTestStatus = ComputeStatus;
    Gfx3d->RenderTestDurationUs = RenderDurationUs;
    Gfx3d->ComputeTestDurationUs = ComputeDurationUs;
    Gfx3d->TestCornerPixel = CornerPixel;
    Gfx3d->TestCenterPixel = CenterPixel;
    Gfx3d->ComputeTestErrors = ComputeErrors;
    Gfx3d->ComputeTestElements = ComputeCount;
    Gfx3d->RenderTestFence = RenderFence;
    Gfx3d->ComputeTestFence = ComputeFence;

    if (OutReport != NULL)
    {
        OutReport->RenderStatus = RenderStatus;
        OutReport->ComputeStatus = ComputeStatus;
        OutReport->RenderDurationUs = RenderDurationUs;
        OutReport->ComputeDurationUs = ComputeDurationUs;
        OutReport->CornerPixelArgb = CornerPixel;
        OutReport->CenterPixelArgb = CenterPixel;
        OutReport->ComputeErrors = ComputeErrors;
        OutReport->ComputeElements = ComputeCount;
        OutReport->RenderFence = RenderFence;
        OutReport->ComputeFence = ComputeFence;
    }

    KeReleaseMutex(&Gfx3d->SmokeLock, FALSE);
    if (!NT_SUCCESS(RenderStatus))
        return RenderStatus;

    return ComputeStatus;
}

/* ============================================================================
 * Programmable WDDM 3D GFX7 Command Builder (DISPATCH_LEVEL-safe)
 *
 * Strictly zero-allocation, zero-blocking, zero-mutex. Operates solely on
 * caller-supplied GTT IB slot memory and immutable shader addresses inside
 * Gfx3d->ShaderBo.
 * ============================================================================ */

BOOLEAN
Ps4Gfx3dFormatIsBlockCompressed(
    _In_ ULONG Format)
{
    return Ps4WddmIsBlockCompressedFormat(Format);
}

ULONG
Ps4Gfx3dFormatBytesPerPixel(
    _In_ ULONG Format)
{
    switch ((PS4_3D_FORMAT)Format)
    {
        case PS4_3D_FMT_R8_UNORM:
        case PS4_3D_FMT_R8_SNORM:
        case PS4_3D_FMT_R8_UINT:
        case PS4_3D_FMT_R8_SINT:
        case PS4_3D_FMT_A8_UNORM:
        case PS4_3D_FMT_S8_UINT_IN_Y:
            return 1UL;

        case PS4_3D_FMT_R8G8_UNORM:
        case PS4_3D_FMT_R8G8_SNORM:
        case PS4_3D_FMT_R8G8_UINT:
        case PS4_3D_FMT_R8G8_SINT:
        case PS4_3D_FMT_R16_UNORM:
        case PS4_3D_FMT_R16_SNORM:
        case PS4_3D_FMT_R16_FLOAT:
        case PS4_3D_FMT_R16_UINT:
        case PS4_3D_FMT_R16_SINT:
        case PS4_3D_FMT_D16_UNORM:
        case PS4_3D_FMT_B5G6R5_UNORM:
        case PS4_3D_FMT_B5G5R5A1_UNORM:
        case PS4_3D_FMT_B4G4R4A4_UNORM:
        case PS4_3D_FMT_B4G4R4A4_SRGB:
            return 2UL;

        case PS4_3D_FMT_B8G8R8A8_UNORM:
        case PS4_3D_FMT_B8G8R8X8_UNORM:
        case PS4_3D_FMT_B8G8R8X8_SRGB:
        case PS4_3D_FMT_R8G8B8A8_UNORM:
        case PS4_3D_FMT_R8G8B8A8_SNORM:
        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
        case PS4_3D_FMT_B8G8R8A8_SRGB:
        case PS4_3D_FMT_R8G8B8A8_SRGB:
        case PS4_3D_FMT_R16G16_UNORM:
        case PS4_3D_FMT_R16G16_SNORM:
        case PS4_3D_FMT_R16G16_FLOAT:
        case PS4_3D_FMT_R16G16_UINT:
        case PS4_3D_FMT_R16G16_SINT:
        case PS4_3D_FMT_R10G10B10A2_UNORM:
        case PS4_3D_FMT_R10G10B10A2_UINT:
        case PS4_3D_FMT_R11G11B10_FLOAT:
        case PS4_3D_FMT_R9G9B9E5_SHAREDEXP:
        case PS4_3D_FMT_R32_FLOAT:
        case PS4_3D_FMT_R32_UINT:
        case PS4_3D_FMT_R32_SINT:
        case PS4_3D_FMT_D32_FLOAT:
        case PS4_3D_FMT_D24_UNORM_S8_UINT:
        case PS4_3D_FMT_D32_FLOAT_S8X24_UINT:
            return 4UL;

        case PS4_3D_FMT_R16G16B16A16_FLOAT:
        case PS4_3D_FMT_R16G16B16A16_UNORM:
        case PS4_3D_FMT_R16G16B16A16_SNORM:
        case PS4_3D_FMT_R16G16B16A16_UINT:
        case PS4_3D_FMT_R16G16B16A16_SINT:
        case PS4_3D_FMT_R32G32_FLOAT:
        case PS4_3D_FMT_R32G32_UINT:
        case PS4_3D_FMT_R32G32_SINT:
        case PS4_3D_FMT_BC1_UNORM:
        case PS4_3D_FMT_BC1_SRGB:
        case PS4_3D_FMT_BC4_UNORM:
        case PS4_3D_FMT_BC4_SNORM:
            return 8UL;

        case PS4_3D_FMT_R32G32B32A32_FLOAT:
        case PS4_3D_FMT_R32G32B32A32_UINT:
        case PS4_3D_FMT_R32G32B32A32_SINT:
        case PS4_3D_FMT_BC2_UNORM:
        case PS4_3D_FMT_BC2_SRGB:
        case PS4_3D_FMT_BC3_UNORM:
        case PS4_3D_FMT_BC3_SRGB:
        case PS4_3D_FMT_BC5_UNORM:
        case PS4_3D_FMT_BC5_SNORM:
        case PS4_3D_FMT_BC6H_UF16:
        case PS4_3D_FMT_BC6H_SF16:
        case PS4_3D_FMT_BC7_UNORM:
        case PS4_3D_FMT_BC7_SRGB:
            return 16UL;

        default:
            return 0UL;
    }
}

typedef struct _PS4_WDDM_CB_FMT
{
    ULONG   CbFormat;
    ULONG   NumberType;
    ULONG   CompSwap;
    ULONG   Bpp;
    BOOLEAN BlendClamp;
    BOOLEAN BlendBypass;
} PS4_WDDM_CB_FMT;

static BOOLEAN
Ps4WddmMapCbFormat(
    _In_ ULONG Format,
    _Out_ PS4_WDDM_CB_FMT *Out)
{
    RtlZeroMemory(Out, sizeof(*Out));

    switch ((PS4_3D_FORMAT)Format)
    {
        case PS4_3D_FMT_B8G8R8A8_UNORM:
        case PS4_3D_FMT_B8G8R8X8_UNORM:
            Out->CbFormat = CIK_COLOR_8_8_8_8;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_ALT;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_UNORM:
            Out->CbFormat = CIK_COLOR_8_8_8_8;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_B8G8R8A8_SRGB:
            Out->CbFormat = CIK_COLOR_8_8_8_8;
            Out->NumberType = CIK_NUMBER_SRGB;
            Out->CompSwap = CIK_SWAP_ALT;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_SRGB:
            Out->CbFormat = CIK_COLOR_8_8_8_8;
            Out->NumberType = CIK_NUMBER_SRGB;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8_UNORM:
            Out->CbFormat = CIK_COLOR_8;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 1UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_A8_UNORM:
            Out->CbFormat = CIK_COLOR_8;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_ALT_REV;
            Out->Bpp = 1UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8G8_UNORM:
            Out->CbFormat = CIK_COLOR_8_8;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16_UNORM:
            Out->CbFormat = CIK_COLOR_16;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16_FLOAT:
            Out->CbFormat = CIK_COLOR_16;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R16G16_UNORM:
            Out->CbFormat = CIK_COLOR_16_16;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16G16_FLOAT:
            Out->CbFormat = CIK_COLOR_16_16;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R10G10B10A2_UNORM:
            Out->CbFormat = CIK_COLOR_2_10_10_10;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R32_FLOAT:
            Out->CbFormat = CIK_COLOR_32;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R32_UINT:
        case PS4_3D_FMT_R32_SINT:
            Out->CbFormat = CIK_COLOR_32;
            Out->NumberType = Format == PS4_3D_FMT_R32_UINT ? CIK_NUMBER_UINT : CIK_NUMBER_SINT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendBypass = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8_UINT:
        case PS4_3D_FMT_R8_SINT:
            Out->CbFormat = CIK_COLOR_8;
            break;
        case PS4_3D_FMT_R8G8_UINT:
        case PS4_3D_FMT_R8G8_SINT:
            Out->CbFormat = CIK_COLOR_8_8;
            break;
        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
            Out->CbFormat = CIK_COLOR_8_8_8_8;
            break;
        case PS4_3D_FMT_R16_UINT:
        case PS4_3D_FMT_R16_SINT:
            Out->CbFormat = CIK_COLOR_16;
            break;
        case PS4_3D_FMT_R16G16_UINT:
        case PS4_3D_FMT_R16G16_SINT:
            Out->CbFormat = CIK_COLOR_16_16;
            break;
        case PS4_3D_FMT_R16G16B16A16_UINT:
        case PS4_3D_FMT_R16G16B16A16_SINT:
            Out->CbFormat = CIK_COLOR_16_16_16_16;
            break;
        case PS4_3D_FMT_R10G10B10A2_UINT:
            Out->CbFormat = CIK_COLOR_2_10_10_10;
            break;

        case PS4_3D_FMT_R32G32_FLOAT:
            Out->CbFormat = CIK_COLOR_32_32;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R32G32_UINT:
        case PS4_3D_FMT_R32G32_SINT:
            Out->CbFormat = CIK_COLOR_32_32;
            Out->NumberType = Format == PS4_3D_FMT_R32G32_UINT ? CIK_NUMBER_UINT : CIK_NUMBER_SINT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 8UL;
            Out->BlendBypass = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_FLOAT:
            Out->CbFormat = CIK_COLOR_16_16_16_16;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_UNORM:
            Out->CbFormat = CIK_COLOR_16_16_16_16;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 8UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R32G32B32A32_FLOAT:
            Out->CbFormat = CIK_COLOR_32_32_32_32;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 16UL;
            return TRUE;

        case PS4_3D_FMT_R32G32B32A32_UINT:
        case PS4_3D_FMT_R32G32B32A32_SINT:
            Out->CbFormat = CIK_COLOR_32_32_32_32;
            Out->NumberType = Format == PS4_3D_FMT_R32G32B32A32_UINT ? CIK_NUMBER_UINT : CIK_NUMBER_SINT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 16UL;
            Out->BlendBypass = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8_SNORM:
            Out->CbFormat = CIK_COLOR_8;
            Out->NumberType = CIK_NUMBER_SNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 1UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8G8_SNORM:
            Out->CbFormat = CIK_COLOR_8_8;
            Out->NumberType = CIK_NUMBER_SNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_SNORM:
            Out->CbFormat = CIK_COLOR_8_8_8_8;
            Out->NumberType = CIK_NUMBER_SNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16_SNORM:
            Out->CbFormat = CIK_COLOR_16;
            Out->NumberType = CIK_NUMBER_SNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16G16_SNORM:
            Out->CbFormat = CIK_COLOR_16_16;
            Out->NumberType = CIK_NUMBER_SNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_SNORM:
            Out->CbFormat = CIK_COLOR_16_16_16_16;
            Out->NumberType = CIK_NUMBER_SNORM;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 8UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_R11G11B10_FLOAT:
            Out->CbFormat = CIK_COLOR_10_11_11;
            Out->NumberType = CIK_NUMBER_FLOAT;
            Out->CompSwap = CIK_SWAP_STD;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_B5G6R5_UNORM:
            Out->CbFormat = CIK_COLOR_5_6_5;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_ALT;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_B5G5R5A1_UNORM:
            Out->CbFormat = CIK_COLOR_1_5_5_5;
            Out->NumberType = CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_ALT;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        case PS4_3D_FMT_B4G4R4A4_UNORM:
        case PS4_3D_FMT_B4G4R4A4_SRGB:
            Out->CbFormat = CIK_COLOR_4_4_4_4;
            Out->NumberType = Ps4WddmFormatIsSrgb(Format)
                ? CIK_NUMBER_SRGB : CIK_NUMBER_UNORM;
            Out->CompSwap = CIK_SWAP_ALT;
            Out->Bpp = 2UL;
            Out->BlendClamp = TRUE;
            return TRUE;

        default:
            return FALSE;
    }

    Out->NumberType = (Format == PS4_3D_FMT_R8_SINT || Format == PS4_3D_FMT_R8G8_SINT ||
                       Format == PS4_3D_FMT_R8G8B8A8_SINT || Format == PS4_3D_FMT_R16_SINT ||
                       Format == PS4_3D_FMT_R16G16_SINT || Format == PS4_3D_FMT_R16G16B16A16_SINT)
                    ? CIK_NUMBER_SINT : CIK_NUMBER_UINT;
    Out->CompSwap = CIK_SWAP_STD;
    Out->Bpp = Ps4Gfx3dFormatBytesPerPixel(Format);
    Out->BlendBypass = TRUE;
    return TRUE;
}

static ULONG
Ps4WddmNarrowIntegerExport(
    _In_ ULONG Format)
{
    PS4_WDDM_CB_FMT Cb;

    if (!Ps4WddmMapCbFormat(Format, &Cb) ||
        (Cb.NumberType != CIK_NUMBER_UINT && Cb.NumberType != CIK_NUMBER_SINT) ||
        Cb.CbFormat == CIK_COLOR_32 || Cb.CbFormat == CIK_COLOR_32_32 ||
        Cb.CbFormat == CIK_COLOR_32_32_32_32)
        return 0UL;
    return Cb.NumberType == CIK_NUMBER_SINT ? CIK_SPI_SHADER_SINT16_ABGR : CIK_SPI_SHADER_UINT16_ABGR;
}

typedef struct _PS4_WDDM_IMG_FMT
{
    ULONG   DataFormat;
    ULONG   NumFormat;
    ULONG   SelX;
    ULONG   SelY;
    ULONG   SelZ;
    ULONG   SelW;
    ULONG   Bpp;            /* Bytes per pixel (or per 4x4 block if BlockCompressed) */
    BOOLEAN Depth1dTiled;
    BOOLEAN BlockCompressed;
} PS4_WDDM_IMG_FMT;

static BOOLEAN
Ps4WddmMapImgFormat(
    _In_ ULONG Format,
    _Out_ PS4_WDDM_IMG_FMT *Out)
{
    RtlZeroMemory(Out, sizeof(*Out));

    switch ((PS4_3D_FORMAT)Format)
    {
        case PS4_3D_FMT_B8G8R8A8_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_Z; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_X; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_B8G8R8X8_UNORM:
        case PS4_3D_FMT_B8G8R8X8_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = (Format == PS4_3D_FMT_B8G8R8X8_SRGB)
                ? CIK_IMG_NUM_FORMAT_SRGB : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_Z; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_X; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_B8G8R8A8_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SRGB;
            Out->SelX = CIK_SQ_SEL_Z; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_X; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SRGB;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R8_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 1UL;
            return TRUE;

        case PS4_3D_FMT_A8_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_0; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_X;
            Out->Bpp = 1UL;
            return TRUE;

        case PS4_3D_FMT_R8G8_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R16_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R16_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R16G16_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R16G16_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16_16_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16_16_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R10G10B10A2_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_2_10_10_10;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R32_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R32_UINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R32G32_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32_32;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R32G32B32A32_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32_32_32_32;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 16UL;
            return TRUE;

        case PS4_3D_FMT_D32_FLOAT:
        case PS4_3D_FMT_D24_UNORM_S8_UINT:
            /* Both D32F and D24S8 are stored as 1D depth micro-tiled Z_32_FLOAT on CIK */
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            Out->Depth1dTiled = TRUE;
            return TRUE;

        case PS4_3D_FMT_D16_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            Out->Depth1dTiled = TRUE;
            return TRUE;

        /* Hardware BC1-BC7 4x4 block-compressed textures (verified against gfx_7_2_enum.h) */
        case PS4_3D_FMT_BC1_UNORM:
        case PS4_3D_FMT_BC1_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC1;
            Out->NumFormat = (Format == PS4_3D_FMT_BC1_SRGB) ? CIK_IMG_NUM_FORMAT_SRGB : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 8UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        case PS4_3D_FMT_BC2_UNORM:
        case PS4_3D_FMT_BC2_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC2;
            Out->NumFormat = (Format == PS4_3D_FMT_BC2_SRGB) ? CIK_IMG_NUM_FORMAT_SRGB : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 16UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        case PS4_3D_FMT_BC3_UNORM:
        case PS4_3D_FMT_BC3_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC3;
            Out->NumFormat = (Format == PS4_3D_FMT_BC3_SRGB) ? CIK_IMG_NUM_FORMAT_SRGB : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 16UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        case PS4_3D_FMT_BC4_UNORM:
        case PS4_3D_FMT_BC4_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC4;
            Out->NumFormat = (Format == PS4_3D_FMT_BC4_SNORM) ? CIK_IMG_NUM_FORMAT_SNORM : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 8UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        case PS4_3D_FMT_BC5_UNORM:
        case PS4_3D_FMT_BC5_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC5;
            Out->NumFormat = (Format == PS4_3D_FMT_BC5_SNORM) ? CIK_IMG_NUM_FORMAT_SNORM : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 16UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        case PS4_3D_FMT_BC6H_UF16:
        case PS4_3D_FMT_BC6H_SF16:
            /* CIK BC6H uses IMG_NUM_FORMAT_UNORM for unsigned float16, SNORM for signed float16 */
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC6;
            Out->NumFormat = (Format == PS4_3D_FMT_BC6H_SF16) ? CIK_IMG_NUM_FORMAT_SNORM : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 16UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        case PS4_3D_FMT_BC7_UNORM:
        case PS4_3D_FMT_BC7_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_BC7;
            Out->NumFormat = (Format == PS4_3D_FMT_BC7_SRGB) ? CIK_IMG_NUM_FORMAT_SRGB : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 16UL;
            Out->BlockCompressed = TRUE;
            return TRUE;

        /* SNORM and packed HDR/16-bit formats */
        case PS4_3D_FMT_R8_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 1UL;
            return TRUE;

        case PS4_3D_FMT_R8G8_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R16_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R16G16_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_SNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16_16_16;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SNORM;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R11G11B10_FLOAT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_10_11_11;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_B5G6R5_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_5_6_5;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_Z; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_X; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_B5G5R5A1_UNORM:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_1_5_5_5;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_Z; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_X; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_B4G4R4A4_UNORM:
        case PS4_3D_FMT_B4G4R4A4_SRGB:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_4_4_4_4;
            Out->NumFormat = Ps4WddmFormatIsSrgb(Format)
                ? CIK_IMG_NUM_FORMAT_SRGB : CIK_IMG_NUM_FORMAT_UNORM;
            Out->SelX = CIK_SQ_SEL_Z; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_X; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R9G9B9E5_SHAREDEXP:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_5_9_9_9;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_FLOAT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R32_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_SINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R32G32_UINT:
        case PS4_3D_FMT_R32G32_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32_32;
            Out->NumFormat = (Format == PS4_3D_FMT_R32G32_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_R32G32B32A32_UINT:
        case PS4_3D_FMT_R32G32B32A32_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_32_32_32_32;
            Out->NumFormat = (Format == PS4_3D_FMT_R32G32B32A32_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 16UL;
            return TRUE;

        case PS4_3D_FMT_R16_UINT:
        case PS4_3D_FMT_R16_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16;
            Out->NumFormat = (Format == PS4_3D_FMT_R16_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R16G16_UINT:
        case PS4_3D_FMT_R16G16_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16;
            Out->NumFormat = (Format == PS4_3D_FMT_R16G16_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R16G16B16A16_UINT:
        case PS4_3D_FMT_R16G16B16A16_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_16_16_16_16;
            Out->NumFormat = (Format == PS4_3D_FMT_R16G16B16A16_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 8UL;
            return TRUE;

        case PS4_3D_FMT_S8_UINT_IN_Y:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_0; Out->SelY = CIK_SQ_SEL_X;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_0;
            Out->Bpp = 1UL;
            Out->Depth1dTiled = TRUE;
            return TRUE;

        case PS4_3D_FMT_R8_UINT:
        case PS4_3D_FMT_R8_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8;
            Out->NumFormat = (Format == PS4_3D_FMT_R8_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_0;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 1UL;
            return TRUE;

        case PS4_3D_FMT_R8G8_UINT:
        case PS4_3D_FMT_R8G8_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8;
            Out->NumFormat = (Format == PS4_3D_FMT_R8G8_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_0; Out->SelW = CIK_SQ_SEL_1;
            Out->Bpp = 2UL;
            return TRUE;

        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_8_8_8_8;
            Out->NumFormat = (Format == PS4_3D_FMT_R8G8B8A8_SINT) ? CIK_IMG_NUM_FORMAT_SINT : CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        case PS4_3D_FMT_R10G10B10A2_UINT:
            Out->DataFormat = CIK_IMG_DATA_FORMAT_2_10_10_10;
            Out->NumFormat = CIK_IMG_NUM_FORMAT_UINT;
            Out->SelX = CIK_SQ_SEL_X; Out->SelY = CIK_SQ_SEL_Y;
            Out->SelZ = CIK_SQ_SEL_Z; Out->SelW = CIK_SQ_SEL_W;
            Out->Bpp = 4UL;
            return TRUE;

        default:
            return FALSE;
    }
}

static ULONG
Ps4WddmMapBlendFactor(
    _In_ ULONG Factor)
{
    switch (Factor)
    {
        case PS4_3D_BLEND_ZERO:             return CIK_BLEND_ZERO;
        case PS4_3D_BLEND_ONE:              return CIK_BLEND_ONE;
        case PS4_3D_BLEND_SRC_COLOR:        return CIK_BLEND_SRC_COLOR;
        case PS4_3D_BLEND_INV_SRC_COLOR:    return CIK_BLEND_ONE_MINUS_SRC_COLOR;
        case PS4_3D_BLEND_SRC_ALPHA:        return CIK_BLEND_SRC_ALPHA;
        case PS4_3D_BLEND_INV_SRC_ALPHA:    return CIK_BLEND_ONE_MINUS_SRC_ALPHA;
        case PS4_3D_BLEND_DEST_ALPHA:       return CIK_BLEND_DST_ALPHA;
        case PS4_3D_BLEND_INV_DEST_ALPHA:   return CIK_BLEND_ONE_MINUS_DST_ALPHA;
        case PS4_3D_BLEND_DEST_COLOR:       return CIK_BLEND_DST_COLOR;
        case PS4_3D_BLEND_INV_DEST_COLOR:   return CIK_BLEND_ONE_MINUS_DST_COLOR;
        case PS4_3D_BLEND_SRC_ALPHA_SAT:    return CIK_BLEND_SRC_ALPHA_SATURATE;
        case PS4_3D_BLEND_BLEND_FACTOR:     return CIK_BLEND_CONSTANT_COLOR;
        case PS4_3D_BLEND_INV_BLEND_FACTOR: return CIK_BLEND_ONE_MINUS_CONSTANT_COLOR;
        case PS4_3D_BLEND_SRC1_COLOR:       return CIK_BLEND_SRC1_COLOR;
        case PS4_3D_BLEND_INV_SRC1_COLOR:   return CIK_BLEND_ONE_MINUS_SRC1_COLOR;
        case PS4_3D_BLEND_SRC1_ALPHA:       return CIK_BLEND_SRC1_ALPHA;
        case PS4_3D_BLEND_INV_SRC1_ALPHA:   return CIK_BLEND_ONE_MINUS_SRC1_ALPHA;
        case PS4_3D_BLEND_CONSTANT_ALPHA:  return CIK_BLEND_CONSTANT_ALPHA;
        case PS4_3D_BLEND_INV_CONSTANT_ALPHA: return CIK_BLEND_ONE_MINUS_CONSTANT_ALPHA;
        default:                            return CIK_BLEND_ONE;
    }
}

static ULONG
Ps4WddmMapBlendOp(
    _In_ ULONG Op)
{
    switch (Op)
    {
        case PS4_3D_BLEND_OP_ADD:          return CIK_COMB_DST_PLUS_SRC;
        case PS4_3D_BLEND_OP_SUBTRACT:     return CIK_COMB_SRC_MINUS_DST;
        case PS4_3D_BLEND_OP_REV_SUBTRACT: return CIK_COMB_DST_MINUS_SRC;
        case PS4_3D_BLEND_OP_MIN:          return CIK_COMB_MIN_DST_SRC;
        case PS4_3D_BLEND_OP_MAX:          return CIK_COMB_MAX_DST_SRC;
        default:                           return CIK_COMB_DST_PLUS_SRC;
    }
}

static ULONG
Ps4WddmMapCompareFunc(
    _In_ ULONG Cmp)
{
    if (Cmp >= PS4_3D_CMP_NEVER && Cmp <= PS4_3D_CMP_ALWAYS)
        return (Cmp - 1UL) & 0x7UL;
    return 7UL; /* ALWAYS */
}

static ULONG
Ps4WddmMapStencilOp(
    _In_ ULONG Op)
{
    /* CIK gfx_7_2_enum.h StencilOp:
     * 0=KEEP, 1=ZERO, 2=ONES, 3=REPLACE_TEST, 4=REPLACE_OP,
     * 5=ADD_CLAMP, 6=SUB_CLAMP, 7=INVERT, 8=ADD_WRAP, 9=SUB_WRAP */
    switch (Op)
    {
        case PS4_3D_STENCIL_OP_KEEP:     return 0UL;
        case PS4_3D_STENCIL_OP_ZERO:     return 1UL;
        case PS4_3D_STENCIL_OP_REPLACE:  return 3UL;
        case PS4_3D_STENCIL_OP_INCR_SAT: return 5UL;
        case PS4_3D_STENCIL_OP_DECR_SAT: return 6UL;
        case PS4_3D_STENCIL_OP_INVERT:   return 7UL;
        case PS4_3D_STENCIL_OP_INCR:     return 8UL;
        case PS4_3D_STENCIL_OP_DECR:     return 9UL;
        default:                         return 0UL;
    }
}

static BOOLEAN
Ps4WddmValidStencilFace(
    _In_ const PS4_3D_STENCIL_FACE *Face)
{
    return Face->Func >= PS4_3D_CMP_NEVER && Face->Func <= PS4_3D_CMP_ALWAYS &&
           Face->FailOp >= PS4_3D_STENCIL_OP_KEEP && Face->FailOp <= PS4_3D_STENCIL_OP_DECR &&
           Face->DepthFailOp >= PS4_3D_STENCIL_OP_KEEP && Face->DepthFailOp <= PS4_3D_STENCIL_OP_DECR &&
           Face->PassOp >= PS4_3D_STENCIL_OP_KEEP && Face->PassOp <= PS4_3D_STENCIL_OP_DECR;
}

static ULONG
Ps4WddmStencilOps(
    _In_ const PS4_3D_STENCIL_FACE *Face)
{
    return Ps4WddmMapStencilOp(Face->FailOp) |
           (Ps4WddmMapStencilOp(Face->PassOp) << 4) |
           (Ps4WddmMapStencilOp(Face->DepthFailOp) << 8);
}

static VOID
Ps4WddmBuildStencilState(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ BOOLEAN TwoSided,
    _Inout_ PULONG DepthControl,
    _Out_ PULONG StencilControl)
{
    const PS4_3D_STENCIL_FACE *Front = &Cmd->FrontStencil;
    const PS4_3D_STENCIL_FACE *Back = TwoSided ? &Cmd->BackStencil : Front;

    *DepthControl |= 1UL | /* STENCIL_ENABLE */
                     (TwoSided ? (1UL << 7) : 0UL) | /* BACKFACE_ENABLE */
                     (Ps4WddmMapCompareFunc(Front->Func) << 8) |
                     (Ps4WddmMapCompareFunc(Back->Func) << 20);
    *StencilControl = Ps4WddmStencilOps(Front) | (Ps4WddmStencilOps(Back) << 12);
}

static BOOLEAN
Ps4WddmEmitDepthBias(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ BOOLEAN HasDsv)
{
    ULONG Format;
    float Units = (float)Cmd->DepthBias.Constant;
    float Scale = Cmd->DepthBias.Slope * 16.0f;

    if (!PS4_3D_TOPO_IS_TRIANGLE(Ps4WddmStageTopology(Cmd)))
        return FALSE;

    if (!HasDsv && Cmd->DepthBias.Constant != 0)
        return FALSE;

    /* Without a DSV only slope bias is supported, so the fixed-point unit is immaterial. */
    switch (HasDsv ? Cmd->DsvFormat : PS4_3D_FMT_D24_UNORM_S8_UINT)
    {
        case PS4_3D_FMT_D16_UNORM:
            Format = (ULONG)-16 & 0xFFUL;
            Units *= 65536.0f / 65535.0f;
            break;
        case PS4_3D_FMT_D24_UNORM_S8_UINT:
            /* D24 uses float storage on CIK, but the bias still has UNORM units. */
            Format = (ULONG)-24 & 0xFFUL;
            Units *= (float)(16777216.0 / 16777215.0);
            break;
        case PS4_3D_FMT_D32_FLOAT:
        case PS4_3D_FMT_D32_FLOAT_S8X24_UINT:
            Format = ((ULONG)-23 & 0xFFUL) | CIK_PA_SU_POLY_OFFSET_DB_IS_FLOAT;
            break;
        default:
            return FALSE;
    }

    Ps4IbSetContextRegSeq(Ib, mmPA_SU_POLY_OFFSET_DB_FMT_CNTL, 6UL);
    Ps4IbWrite(Ib, Format);
    Ps4IbWrite(Ib, Ps4FloatToBits(Cmd->DepthBias.Clamp));
    Ps4IbWrite(Ib, Ps4FloatToBits(Scale));
    Ps4IbWrite(Ib, Ps4FloatToBits(Units));
    Ps4IbWrite(Ib, Ps4FloatToBits(Scale));
    Ps4IbWrite(Ib, Ps4FloatToBits(Units));
    return TRUE;
}

static ULONG
Ps4WddmMapTopology(
    _In_ ULONG Topo)
{
    switch (Topo)
    {
        case PS4_3D_TOPO_POINTLIST: return CIK_DI_PT_POINTLIST;
        case PS4_3D_TOPO_LINELIST:  return CIK_DI_PT_LINELIST;
        case PS4_3D_TOPO_LINESTRIP: return CIK_DI_PT_LINESTRIP;
        case PS4_3D_TOPO_TRILIST:   return CIK_DI_PT_TRILIST;
        case PS4_3D_TOPO_TRISTRIP:  return CIK_DI_PT_TRISTRIP;
        case PS4_3D_TOPO_LINELIST_ADJ:  return CIK_DI_PT_LINELIST_ADJ;
        case PS4_3D_TOPO_LINESTRIP_ADJ: return CIK_DI_PT_LINESTRIP_ADJ;
        case PS4_3D_TOPO_TRILIST_ADJ:   return CIK_DI_PT_TRILIST_ADJ;
        case PS4_3D_TOPO_TRISTRIP_ADJ:  return CIK_DI_PT_TRISTRIP_ADJ;
        default:                    return CIK_DI_PT_TRILIST;
    }
}

static ULONG
Ps4WddmMapTexClamp(
    _In_ ULONG AddrMode)
{
    switch (AddrMode)
    {
        case PS4_3D_ADDR_WRAP:        return CIK_SQ_TEX_WRAP;
        case PS4_3D_ADDR_MIRROR:      return CIK_SQ_TEX_MIRROR;
        case PS4_3D_ADDR_CLAMP:       return CIK_SQ_TEX_CLAMP_LAST_TEXEL;
        case PS4_3D_ADDR_BORDER:      return CIK_SQ_TEX_CLAMP_BORDER;
        case PS4_3D_ADDR_MIRROR_ONCE: return CIK_SQ_TEX_MIRROR_ONCE_LAST_TEXEL;
        default:                      return CIK_SQ_TEX_CLAMP_LAST_TEXEL;
    }
}

BOOLEAN
Ps4Gfx3dVolumeBlitSpans(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PULONGLONG SrcBytes,
    _Out_ PULONGLONG DstBytes)
{
    const BOOLEAN Native = (Cmd->BltVolume.SrcDepth & PS4_3D_BLT_VOLUME_NATIVE) != 0UL;
    const ULONG SrcDepth = Cmd->BltVolume.SrcDepth & ~PS4_3D_BLT_VOLUME_NATIVE;
    const ULONG PitchAlign = Native ? 64UL : 256UL, PixelAlign = Native ? 8UL : 64UL;
    const PS4_3D_SRV_BINDING Src = {.Flags = Native ? PS4_3D_SRV_FLAG_PADDED_ROWS : 0UL};
    PS4_WDDM_IMG_FMT ImgFmt;
    ULONG SrcPitchPixels, DstPitchPixels;

    if (Cmd->SrcWidth == 0 || Cmd->SrcWidth > PS4_GFX3D_MAX_DIM ||
        Cmd->SrcHeight == 0 || Cmd->SrcHeight > PS4_GFX3D_MAX_DIM ||
        Cmd->DstWidth == 0 || Cmd->DstWidth > PS4_GFX3D_MAX_DIM ||
        Cmd->DstHeight == 0 || Cmd->DstHeight > PS4_GFX3D_MAX_DIM ||
        SrcDepth == 0 || SrcDepth > 2048UL ||
        Cmd->BltVolume.DstDepth == 0 || Cmd->BltVolume.DstDepth > SrcDepth ||
        Cmd->BltVolume.DstSlice >= Cmd->BltVolume.DstDepth ||
        Cmd->RtvFormat != Cmd->CopyFormat ||
        !Ps4WddmMapImgFormat(Cmd->CopyFormat, &ImgFmt) || ImgFmt.BlockCompressed ||
        ImgFmt.Depth1dTiled || ImgFmt.Bpp == 0UL ||
        (Cmd->SrcPitchBytes % PitchAlign) != 0 || (Cmd->DstPitchBytes % PitchAlign) != 0 ||
        (Cmd->SrcPitchBytes % ImgFmt.Bpp) != 0 || (Cmd->DstPitchBytes % ImgFmt.Bpp) != 0)
    {
        return FALSE;
    }

    SrcPitchPixels = Cmd->SrcPitchBytes / ImgFmt.Bpp;
    DstPitchPixels = Cmd->DstPitchBytes / ImgFmt.Bpp;
    if (SrcPitchPixels < Cmd->SrcWidth || SrcPitchPixels > 16384UL ||
        DstPitchPixels < Cmd->DstWidth || DstPitchPixels > 16384UL ||
        (SrcPitchPixels % PixelAlign) != 0 || (DstPitchPixels % PixelAlign) != 0)
    {
        return FALSE;
    }

    *SrcBytes = (ULONGLONG)Cmd->SrcPitchBytes * Ps4WddmSliceRows(&Src, Cmd->SrcHeight) * SrcDepth;
    *DstBytes = (ULONGLONG)Cmd->DstPitchBytes * Cmd->DstHeight;
    return TRUE;
}

static BOOLEAN
Ps4WddmMapBufferSrvFormat(
    _In_ ULONG Format,
    _Out_ PS4_WDDM_IMG_FMT *Out)
{
    ULONG NumFormat;

    switch (Format)
    {
        case PS4_3D_FMT_R32G32B32_FLOAT: NumFormat = CIK_IMG_NUM_FORMAT_FLOAT; break;
        case PS4_3D_FMT_R32G32B32_UINT:  NumFormat = CIK_IMG_NUM_FORMAT_UINT;  break;
        case PS4_3D_FMT_R32G32B32_SINT:  NumFormat = CIK_IMG_NUM_FORMAT_SINT;  break;
        default:
            return Ps4WddmMapImgFormat(Format, Out) && !Out->BlockCompressed &&
                   Out->DataFormat <= 15UL && Out->NumFormat <= 7UL;
    }

    RtlZeroMemory(Out, sizeof(*Out));
    Out->DataFormat = CIK_BUF_DATA_FORMAT_32_32_32;
    Out->NumFormat = NumFormat;
    Out->SelX = CIK_SQ_SEL_X;
    Out->SelY = CIK_SQ_SEL_Y;
    Out->SelZ = CIK_SQ_SEL_Z;
    Out->SelW = CIK_SQ_SEL_1;
    Out->Bpp = 12UL;
    return TRUE;
}

/* The size and slice count of a native mip view and the levels it needs. */
static BOOLEAN
Ps4WddmNativeMipsLayout(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PS4_WDDM_IMG_FMT *Format,
    _Out_writes_(PS4_GFX7_MIP_MAX_LEVELS) PS4_GFX7_MIP_LEVEL *Levels)
{
    const ULONG Dim = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags);
    const ULONG Layers = PS4_3D_SRV_NATIVE_LAYERS(Srv->PitchBytes);
    const ULONG FirstSlice = PS4_3D_SRV_NATIVE_FIRST_SLICE(Srv->PitchBytes);
    const ULONG FirstLevel = PS4_3D_SRV_MIP2D_FIRST(Srv->Flags);
    const ULONG Slices = Srv->DepthOrArray;
    PS4_GFX7_MIP_DESC Desc = {0};
    ULONG Span;

    if ((Srv->Flags & ~(PS4_3D_SRV_FLAG_DIM_MASK | PS4_3D_SRV_MIP2D_FIRST_MASK |
                        PS4_3D_SRV_MIP2D_MINLOD_MASK)) != PS4_3D_SRV_FLAG_NATIVE_MIPS ||
        !Ps4WddmValidResourceMinLod(Srv) ||
        !Ps4WddmMapImgFormat(Srv->Format, Format) || Format->Depth1dTiled ||
        Srv->MipLevels == 0UL || Srv->MipLevels > PS4_GFX7_MIP_MAX_LEVELS ||
        FirstLevel > PS4_GFX7_MIP_MAX_LEVELS - Srv->MipLevels ||
        Layers == 0UL || Layers > PS4_GFX7_MIP_MAX_SLICES || Slices == 0UL)
        return FALSE;

    Desc.Depth = 1UL;
    switch (Dim)
    {
        case PS4_3D_SRV_DIM_3D:
            if (Layers != 1UL || FirstSlice != 0UL || Srv->Width > 2048UL || Srv->Height > 2048UL)
                return FALSE;
            Desc.Depth = Slices;
            break;
        case PS4_3D_SRV_DIM_CUBE:
            if (Srv->Width != Srv->Height || Slices % 6UL != 0UL || Layers % 6UL != 0UL)
                return FALSE;
            /* fall through */
        case PS4_3D_SRV_DIM_1D_ARRAY:
        case PS4_3D_SRV_DIM_2D_ARRAY:
            if (FirstSlice >= Layers || Slices > Layers - FirstSlice)
                return FALSE;
            break;
        case PS4_3D_SRV_DIM_1D:
        case PS4_3D_SRV_DIM_2D:
            if (Layers != 1UL || FirstSlice != 0UL || Slices != 1UL)
                return FALSE;
            break;
        default:
            return FALSE;
    }
    if ((Dim == PS4_3D_SRV_DIM_1D || Dim == PS4_3D_SRV_DIM_1D_ARRAY) && Srv->Height != 1UL)
        return FALSE;

    Desc.Width = Srv->Width;
    Desc.Height = Srv->Height;
    Desc.Layers = Layers;
    Desc.Levels = FirstLevel + Srv->MipLevels;
    Desc.ElementBytes = Format->Bpp;
    Desc.BlockCompressed = Format->BlockCompressed != 0;
    return Ps4Gfx7MipLayout(&Desc, Levels, &Span) && Srv->ByteSize == Span;
}

BOOLEAN
Ps4Gfx3dNativeMipsSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes)
{
    PS4_GFX7_MIP_LEVEL Levels[PS4_GFX7_MIP_MAX_LEVELS];
    PS4_WDDM_IMG_FMT Format;

    if (!Ps4WddmNativeMipsLayout(Srv, &Format, Levels))
        return FALSE;
    *Bytes = Srv->ByteSize;
    return TRUE;
}

/* Describes the levels First to Last of a native mip chain. The texture unit computes
 * their place from level 0 and the slice count of the resource, as in radeonsi. */
static BOOLEAN
Ps4WddmBuildNativeMipsDesc(
    _In_ ULONGLONG McAddr,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONG First,
    _In_ ULONG Last,
    _Out_writes_(8) PULONG Desc)
{
    PS4_GFX7_MIP_LEVEL Levels[PS4_GFX7_MIP_MAX_LEVELS];
    PS4_WDDM_IMG_FMT Format;
    const ULONG Layers = PS4_3D_SRV_NATIVE_LAYERS(Srv->PitchBytes);
    const ULONG FirstSlice = PS4_3D_SRV_NATIVE_FIRST_SLICE(Srv->PitchBytes);
    ULONG Type, Pitch, Depth = 0UL, LastSlice = 0UL;

    RtlZeroMemory(Desc, 8 * sizeof(ULONG));
    if (McAddr == 0ULL || (McAddr & 255ULL) != 0ULL || !Ps4WddmNativeMipsLayout(Srv, &Format, Levels))
        return FALSE;

    switch (PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags))
    {
        case PS4_3D_SRV_DIM_1D:
            Type = CIK_SQ_RSRC_IMG_1D;
            break;
        case PS4_3D_SRV_DIM_1D_ARRAY:
            Type = CIK_SQ_RSRC_IMG_1D_ARRAY;
            break;
        case PS4_3D_SRV_DIM_2D_ARRAY:
            Type = CIK_SQ_RSRC_IMG_2D_ARRAY;
            break;
        case PS4_3D_SRV_DIM_CUBE:
            Type = CIK_SQ_RSRC_IMG_CUBE;
            break;
        case PS4_3D_SRV_DIM_3D:
            Type = CIK_SQ_RSRC_IMG_3D;
            Depth = Srv->DepthOrArray - 1UL;
            break;
        default:
            Type = CIK_SQ_RSRC_IMG_2D;
            break;
    }
    if (Type != CIK_SQ_RSRC_IMG_3D)
    {
        Depth = (Type == CIK_SQ_RSRC_IMG_CUBE ? Layers / 6UL : Layers) - 1UL;
        LastSlice = FirstSlice + Srv->DepthOrArray - 1UL;
    }

    /* The pitch counts texels, also for BC. */
    Pitch = Levels[0].PitchBytes / Format.Bpp * (Format.BlockCompressed ? 4UL : 1UL);
    Desc[0] = (ULONG)(McAddr >> 8);
    Desc[1] = (ULONG)((McAddr >> 40) & 0xFFULL) | (Format.DataFormat << 20) | (Format.NumFormat << 26);
    Desc[2] = (Srv->Width - 1UL) | ((Srv->Height - 1UL) << 14);
    /* gfx_7_2_sh_mask.h: BASE_LEVEL, LAST_LEVEL, TILING_INDEX, POW2_PAD, TYPE. */
    Desc[3] = Format.SelX | (Format.SelY << 3) | (Format.SelZ << 6) | (Format.SelW << 9) |
              (First << 12) | (Last << 16) |
              ((Format.BlockCompressed ? PS4_GFX3D_TILE_THIN_1D : PS4_GFX3D_TILE_LINEAR_ALIGNED) << 20) |
              (1UL << 25) | (Type << 28);
    Desc[4] = Depth | ((Pitch - 1UL) << 13);
    Desc[5] = FirstSlice | (LastSlice << 13);
    Desc[7] = PS4_3D_SRV_MIP2D_MINLOD(Srv->Flags);
    return TRUE;
}

static VOID
Ps4WddmBuildSrvDesc(
    _In_ ULONGLONG McAddr,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_writes_(8) PULONG Desc)
{
    PS4_WDDM_IMG_FMT ImgFmt;
    ULONG PitchElems;
    ULONG PitchPixels;
    ULONG TileIdx;
    ULONG SrvDim;
    ULONG ImgType;
    ULONG HeightField;
    ULONG DepthOrArray;
    ULONG DepthField = 0UL;
    ULONG LastArrayField = 0UL;

    RtlZeroMemory(Desc, 8 * sizeof(ULONG));

    if (McAddr == 0ULL)
        return;

    if ((Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0)
    {
        if ((Srv->Flags & PS4_3D_SRV_FLAG_TYPED_BUFFER) != 0 &&
            Ps4WddmMapBufferSrvFormat(Srv->Format, &ImgFmt))
        {
            ULONG ElemCount = Srv->ByteSize / ImgFmt.Bpp;
            if (Srv->Width != 0UL && Srv->Width < ElemCount)
                ElemCount = Srv->Width;
            Desc[0] = (ULONG)(McAddr & 0xFFFFFFFFULL);
            Desc[1] = (ULONG)((McAddr >> 32) & 0xFFFFULL) |
                      ((ImgFmt.Bpp & 0x3FFFUL) << 16);
            Desc[2] = ElemCount;
            Desc[3] = (ImgFmt.SelX << 0) |
                      (ImgFmt.SelY << 3) |
                      (ImgFmt.SelZ << 6) |
                      (ImgFmt.SelW << 9) |
                      ((ImgFmt.NumFormat & 0x7UL) << 12) |
                      ((ImgFmt.DataFormat & 0xFUL) << 15) |
                      (CIK_SQ_RSRC_BUF << 30);
        }
        else
        {
            BOOLEAN IsFloat = (Srv->Format != PS4_3D_FMT_R32_UINT &&
                               Srv->Format != PS4_3D_FMT_R32_SINT &&
                               Srv->Format != PS4_3D_FMT_UNKNOWN);
            Ps4Gfx3dBuildBufDesc(McAddr, Srv->ByteSize, IsFloat, Desc);
        }
        return;
    }

    if ((Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0)
    {
        const ULONG First = PS4_3D_SRV_MIP2D_FIRST(Srv->Flags);
        (VOID)Ps4WddmBuildNativeMipsDesc(McAddr, Srv, First, First + Srv->MipLevels - 1UL, Desc);
        return;
    }

    if (Srv->Width == 0 || Srv->Height == 0 || !Ps4WddmMapImgFormat(Srv->Format, &ImgFmt))
        return;
    if ((Srv->Flags & PS4_3D_SRV_FLAG_LUMINANCE) != 0UL &&
        Srv->Format == PS4_3D_FMT_R8_UNORM)
    {
        ImgFmt.SelY = ImgFmt.SelX;
        ImgFmt.SelZ = ImgFmt.SelX;
    }

    if (ImgFmt.BlockCompressed)
    {
        ULONG MinBlocksX = (Srv->Width + 3UL) / 4UL;
        if (MinBlocksX == 0UL)
            MinBlocksX = 1UL;
        PitchElems = (Srv->PitchBytes >= ImgFmt.Bpp) ? (Srv->PitchBytes / ImgFmt.Bpp) : MinBlocksX;
        if (PitchElems < MinBlocksX)
            PitchElems = MinBlocksX;
        /* CIK SQ_IMG_RSRC_WORD4.PITCH is always in texels (blocks * 4 for 4x4 BC) */
        PitchPixels = PitchElems * 4UL;
    }
    else
    {
        PitchElems = (Srv->PitchBytes >= ImgFmt.Bpp) ? (Srv->PitchBytes / ImgFmt.Bpp) : Srv->Width;
        if (PitchElems < Srv->Width)
            PitchElems = Srv->Width;
        PitchPixels = PitchElems;
    }

    if ((Srv->Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
    {
        TileIdx = PS4_GFX3D_TILE_THIN_1D;
    }
    else if (ImgFmt.Depth1dTiled || (Srv->Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0)
    {
        TileIdx = PS4_GFX3D_TILE_DEPTH_1D;
    }
    else
    {
        TileIdx = Ps4Gfx7LinearAligned(PitchElems, ImgFmt.Bpp) ?
            PS4_GFX3D_TILE_LINEAR_ALIGNED : PS4_GFX3D_TILE_LINEAR_GENERAL;
    }

    SrvDim = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags);
    DepthOrArray = (Srv->DepthOrArray != 0UL) ? Srv->DepthOrArray : 1UL;
    HeightField = Srv->Height;

    switch (SrvDim)
    {
        case PS4_3D_SRV_DIM_1D:
            ImgType = CIK_SQ_RSRC_IMG_1D;
            HeightField = 1UL;
            DepthField = 0UL;
            LastArrayField = 0UL;
            break;

        case PS4_3D_SRV_DIM_1D_ARRAY:
            ImgType = CIK_SQ_RSRC_IMG_1D_ARRAY;
            HeightField = 1UL;
            DepthField = DepthOrArray - 1UL;
            LastArrayField = DepthOrArray - 1UL;
            break;

        case PS4_3D_SRV_DIM_2D_ARRAY:
            ImgType = CIK_SQ_RSRC_IMG_2D_ARRAY;
            DepthField = DepthOrArray - 1UL;
            LastArrayField = DepthOrArray - 1UL;
            break;

        case PS4_3D_SRV_DIM_3D:
            ImgType = CIK_SQ_RSRC_IMG_3D;
            DepthField = DepthOrArray - 1UL;
            LastArrayField = 0UL;
            break;

        case PS4_3D_SRV_DIM_CUBE:
        {
            ULONG NumCubes = (DepthOrArray >= 6UL) ? (DepthOrArray / 6UL) : 1UL;
            ImgType = CIK_SQ_RSRC_IMG_CUBE;
            DepthField = NumCubes - 1UL;
            LastArrayField = (NumCubes * 6UL) - 1UL;
            break;
        }

        case PS4_3D_SRV_DIM_2D:
        default:
            ImgType = CIK_SQ_RSRC_IMG_2D;
            DepthField = 0UL;
            LastArrayField = 0UL;
            break;
    }

    Desc[0] = (ULONG)(McAddr >> 8);
    Desc[1] = (ULONG)((McAddr >> 40) & 0xFFULL) |
              (ImgFmt.DataFormat << 20) |
              (ImgFmt.NumFormat << 26);
    Desc[2] = ((Srv->Width - 1UL) & 0x3FFFUL) |
              (((HeightField - 1UL) & 0x3FFFUL) << 14);
    Desc[3] = (ImgFmt.SelX << 0) |
              (ImgFmt.SelY << 3) |
              (ImgFmt.SelZ << 6) |
              (ImgFmt.SelW << 9) |
              (TileIdx << 20) |
              (ImgType << 28);
    Desc[4] = (DepthField & 0x1FFFUL) |
              (((PitchPixels - 1UL) & 0x3FFFUL) << 13);
    Desc[5] = (LastArrayField & 0x1FFFUL) << 13;
    if ((Srv->Flags & PS4_3D_SRV_FLAG_PADDED_ROWS) != 0UL)
        Desc[3] |= 1UL << 25; /* POW2_PAD */
    Desc[6] = 0UL;
    /* gfx_7_2_sh_mask.h: WORD7 is unused by the image unit. */
    Desc[7] = PS4_3D_SRV_MIP2D_MINLOD(Srv->Flags);
}

static VOID
Ps4Gfx3dSetMsaaSrv(
    _In_ ULONG Flags,
    _Inout_updates_(8) PULONG Desc)
{
    /* CIK 2DMS: thin tile 14, and LAST_LEVEL is log2(samples). */
    Desc[3] = (Desc[3] & 0xFFFUL) | (14UL << 28) | (14UL << 20) | (PS4_3D_SRV_MSAA_LOG(Flags) << 16);
    Desc[7] = (Flags & PS4_3D_SRV_MSAA_CENTER) != 0;
}

BOOLEAN
Ps4Gfx3dBcTiledSrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes)
{
    ULONG Pitch, SliceSpan, Layers, Dim;
    ULONGLONG TotalSpan;

    Dim = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags);
    Layers = Srv->DepthOrArray ? Srv->DepthOrArray : 1UL;
    if ((Cmd->Op != PS4_3D_OP_DRAW && Cmd->Op != PS4_3D_OP_DISPATCH) ||
        (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_BC_1D) == 0UL ||
        (Srv->Flags & PS4_3D_SRV_FLAG_BC_1D) == 0UL ||
        Srv->Flags != (PS4_3D_SRV_FLAG_BC_1D |
                       PS4_3D_SRV_FLAG_SET_DIM(Dim)) ||
        !Ps4Gfx3dFormatIsBlockCompressed(Srv->Format) ||
        (Dim != PS4_3D_SRV_DIM_2D && Dim != PS4_3D_SRV_DIM_2D_ARRAY &&
         Dim != PS4_3D_SRV_DIM_CUBE) ||
        Srv->MipLevels != 1UL ||
        !Ps4Gfx7BcArrayLayout(Srv->Width, Srv->Height,
                              Ps4Gfx3dFormatBytesPerPixel(Srv->Format), Layers,
                              &Pitch, &SliceSpan, &TotalSpan) ||
        Srv->PitchBytes != Pitch || Srv->ByteSize != TotalSpan)
        return FALSE;

    *Bytes = TotalSpan;
    return TRUE;
}

BOOLEAN
Ps4Gfx3dStencilSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes)
{
    ULONG Dim = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags);
    ULONGLONG Span;

    if (Srv->Format != PS4_3D_FMT_S8_UINT_IN_Y ||
        Srv->Flags != (PS4_3D_SRV_FLAG_DEPTH_1D_TILED | PS4_3D_SRV_FLAG_SET_DIM(Dim)) ||
        (Dim != PS4_3D_SRV_DIM_1D && Dim != PS4_3D_SRV_DIM_2D &&
         Dim != PS4_3D_SRV_DIM_1D_ARRAY && Dim != PS4_3D_SRV_DIM_2D_ARRAY) ||
        ((Dim == PS4_3D_SRV_DIM_1D || Dim == PS4_3D_SRV_DIM_1D_ARRAY) && Srv->Height != 1UL) ||
        Srv->DepthOrArray != 1UL || Srv->MipLevels != 1UL ||
        Srv->Width == 0UL || Srv->Height == 0UL || Srv->Height > PS4_WDDM_RASTER_MAX_DIM ||
        Srv->PitchBytes < Srv->Width || Srv->PitchBytes > PS4_WDDM_RASTER_MAX_DIM ||
        (Srv->PitchBytes & 63UL) != 0UL)
        return FALSE;

    Span = (ULONGLONG)Srv->PitchBytes * ((Srv->Height + 7UL) & ~7UL);
    if (Srv->ByteSize != Span)
        return FALSE;
    *Bytes = Span;
    return TRUE;
}

BOOLEAN
Ps4Gfx3dNativeMip2dSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes)
{
    PS4_GFX7_MIP2D_LEVEL Layout[PS4_GFX7_MIP2D_MAX_LEVELS];
    ULONG First = PS4_3D_SRV_MIP2D_FIRST(Srv->Flags);
    ULONG Span;

    if ((Srv->Flags & ~(PS4_3D_SRV_MIP2D_FIRST_MASK | PS4_3D_SRV_MIP2D_MINLOD_MASK)) !=
            PS4_3D_SRV_FLAG_NATIVE_MIP2D ||
        Srv->DepthOrArray != 1UL || Srv->MipLevels < 2UL ||
        First >= PS4_GFX7_MIP2D_MAX_LEVELS || Srv->MipLevels > PS4_GFX7_MIP2D_MAX_LEVELS - First ||
        !Ps4WddmValidResourceMinLod(Srv) ||
        !Ps4WddmIsNativeMip2dColorFormat(Srv->Format) ||
        !Ps4Gfx7Mip2dLayout(Srv->Width, Srv->Height, First + Srv->MipLevels, Layout, &Span) ||
        Srv->PitchBytes != Layout[0].PitchBytes || Srv->ByteSize != Span)
        return FALSE;

    *Bytes = Span;
    return TRUE;
}

static VOID
Ps4WddmSetNativeMip2d(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Inout_updates_(8) PULONG Desc,
    _Inout_updates_(4) PULONG Dim)
{
    ULONG First = PS4_3D_SRV_MIP2D_FIRST(Srv->Flags);
    ULONG Last = First + Srv->MipLevels - 1UL;

    ASSERT(Srv->Flags == PS4GPU_SRV_NATIVE_MIP2D ||
           (Srv->Flags & ~(PS4_3D_SRV_MIP2D_FIRST_MASK | PS4_3D_SRV_MIP2D_MINLOD_MASK)) ==
               PS4_3D_SRV_FLAG_NATIVE_MIP2D);
    ASSERT(Srv->MipLevels >= 2UL && Last < PS4_GFX7_MIP2D_MAX_LEVELS);
    /* gfx_7_2_sh_mask.h: WORD3 BASE_LEVEL, LAST_LEVEL, TILING_INDEX, POW2_PAD. */
    Desc[3] = (Desc[3] & ~0x01FFF000UL) |
              (PS4_GFX3D_TILE_LINEAR_ALIGNED << 20) |
              (First << 12) | (Last << 16) | (1UL << 25);
    Dim[0] = max(1UL, Srv->Width >> First);
    Dim[1] = max(1UL, Srv->Height >> First);
}

static BOOLEAN
Ps4WddmVolumeSrvLayout(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONGLONG McAddr,
    _Out_opt_ PULONG Descs,
    _Out_ PULONGLONG Bytes)
{
    PS4_WDDM_IMG_FMT Format;
    PS4_3D_SRV_BINDING Level = *Srv;
    ULONG Align, Mip, MipCount = Srv->MipLevels ? Srv->MipLevels : 1UL;
    ULONGLONG Span = 0ULL;

    if ((Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
    {
        const ULONG First = PS4_3D_SRV_MIP2D_FIRST(Srv->Flags);

        if (!PS4_3D_SRV_IS_VOLUME(Srv->Flags) || !Ps4Gfx3dNativeMipsSrvSpan(Srv, Bytes))
            return FALSE;
        for (Mip = 0; Descs != NULL && Mip < Srv->MipLevels; ++Mip)
            if (!Ps4WddmBuildNativeMipsDesc(McAddr, Srv, First + Mip, First + Mip,
                                            Descs + Mip * (PS4_3D_VOLUME_MIP_SIZE / sizeof(ULONG))))
                return FALSE;
        return TRUE;
    }
    if (!PS4_3D_SRV_IS_VOLUME(Srv->Flags) ||
        (Srv->Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0 ||
        MipCount > PS4_3D_VOLUME_MAX_MIPS ||
        Level.Width == 0 || Level.Width > 2048UL ||
        Level.Height == 0 || Level.Height > 2048UL ||
        Level.DepthOrArray == 0 || Level.DepthOrArray > 2048UL ||
        !Ps4WddmMapImgFormat(Srv->Format, &Format) ||
        Format.BlockCompressed || Format.Depth1dTiled ||
        Format.Bpp == 0 || (Format.Bpp & (Format.Bpp - 1UL)) != 0 ||
        (McAddr & 255ULL) != 0)
    {
        return FALSE;
    }

    /* Volumes use consecutive mip levels with no padding between slices.
     * Match Ps4AlignTextureRowPitch in the UMD, not the CIK implicit mip layout. */
    Align = max(256UL, 64UL * Format.Bpp);
    for (Mip = 0; Mip < MipCount; ++Mip)
    {
        Level.PitchBytes = (Level.Width * Format.Bpp + Align - 1UL) & ~(Align - 1UL);
        if (Mip == 0 && Level.PitchBytes != Srv->PitchBytes)
            return FALSE;
        if (Descs != NULL)
            Ps4WddmBuildSrvDesc(McAddr + Span, &Level, Descs + Mip * (PS4_3D_VOLUME_MIP_SIZE / sizeof(ULONG)));
        Span += (ULONGLONG)Level.PitchBytes * Level.Height * Level.DepthOrArray;
        if (Mip + 1UL < MipCount &&
            Level.Width == 1UL && Level.Height == 1UL && Level.DepthOrArray == 1UL)
        {
            return FALSE;
        }
        Level.Width = max(Level.Width >> 1, 1UL);
        Level.Height = max(Level.Height >> 1, 1UL);
        Level.DepthOrArray = max(Level.DepthOrArray >> 1, 1UL);
    }

    if (Span > MAXULONG)
        return FALSE;
    *Bytes = Span;
    return TRUE;
}

BOOLEAN
Ps4Gfx3dVolumeSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes)
{
    return Ps4WddmVolumeSrvLayout(Srv, 0ULL, NULL, Bytes);
}

static VOID
Ps4WddmBuildSamplerDesc(
    _In_ const PS4_3D_SAMPLER_DESC *Samp,
    _Out_writes_(4) PULONG Desc)
{
    ULONG ClampX = Ps4WddmMapTexClamp(Samp->AddressU);
    ULONG ClampY = Ps4WddmMapTexClamp(Samp->AddressV);
    ULONG ClampZ = Ps4WddmMapTexClamp(Samp->AddressW);
    ULONG FilterMag = (Samp->Flags & PS4_3D_SAMP_FILTER_LINEAR_MAG) ?
        CIK_SQ_TEX_XY_FILTER_BILINEAR : CIK_SQ_TEX_XY_FILTER_POINT;
    ULONG FilterMin = (Samp->Flags & PS4_3D_SAMP_FILTER_LINEAR_MIN) ?
        CIK_SQ_TEX_XY_FILTER_BILINEAR : CIK_SQ_TEX_XY_FILTER_POINT;
    ULONG MaxAniso = ((Samp->Flags & PS4_3D_SAMP_ANISO_MASK) >> PS4_3D_SAMP_ANISO_SHIFT) + 1UL;
    ULONG AnisoRatio = 0UL;
    ULONG DepthCompareFunc = 0UL;
    ULONG MinLodFixed = 0UL;
    ULONG MaxLodFixed = 0x0FFFUL;
    ULONG MipFilter;
    LONG BiasFixed = 0L;
    ULONG BorderType = 0UL; /* TRANSPARENT_BLACK */

    /* CIK encodes the largest power of two not exceeding MaxAnisotropy. */
    while ((MaxAniso >>= 1) != 0UL)
        ++AnisoRatio;
    if (AnisoRatio != 0UL)
    {
        FilterMag = (Samp->Flags & PS4_3D_SAMP_FILTER_LINEAR_MAG) ?
            CIK_SQ_TEX_XY_FILTER_ANISO_BILINEAR : CIK_SQ_TEX_XY_FILTER_ANISO_POINT;
        FilterMin = (Samp->Flags & PS4_3D_SAMP_FILTER_LINEAR_MIN) ?
            CIK_SQ_TEX_XY_FILTER_ANISO_BILINEAR : CIK_SQ_TEX_XY_FILTER_ANISO_POINT;
    }

    if ((Samp->Flags & PS4_3D_SAMP_COMPARISON) != 0)
    {
        DepthCompareFunc = (Samp->ComparisonFunc >= PS4_3D_CMP_NEVER &&
                            Samp->ComparisonFunc <= PS4_3D_CMP_ALWAYS)
            ? Ps4WddmMapCompareFunc(Samp->ComparisonFunc)
            : 0UL; /* SQ_TEX_DEPTH_COMPARE_NEVER */
    }

    if (Samp->MinLod > 0.0f)
    {
        float Clamped = (Samp->MinLod > 15.996f) ? 15.996f : Samp->MinLod;
        MinLodFixed = ((ULONG)(Clamped * 256.0f)) & 0x0FFFUL;
    }

    if (Samp->AddressU == 0 && Samp->AddressV == 0)
    {
        MaxLodFixed = 0x0FFFUL;
    }
    else if (Samp->MaxLod <= 0.0f)
    {
        MaxLodFixed = 0UL;
    }
    else if (Samp->MaxLod >= 15.996f)
    {
        MaxLodFixed = 0x0FFFUL;
    }
    else
    {
        MaxLodFixed = ((ULONG)(Samp->MaxLod * 256.0f)) & 0x0FFFUL;
    }

    if (MaxLodFixed == 0UL)
        MipFilter = CIK_SQ_TEX_MIP_FILTER_NONE;
    else if ((Samp->Flags & PS4_3D_SAMP_FILTER_LINEAR_MIP) != 0)
        MipFilter = CIK_SQ_TEX_MIP_FILTER_LINEAR;
    else
        MipFilter = CIK_SQ_TEX_MIP_FILTER_POINT;

    if (Samp->MipLodBias != 0.0f)
    {
        float ClampedBias = Samp->MipLodBias;
        if (ClampedBias > 31.996f) ClampedBias = 31.996f;
        if (ClampedBias < -32.0f)  ClampedBias = -32.0f;
        BiasFixed = (LONG)(ClampedBias * 256.0f);
    }

    if (Samp->BorderColor[0] >= 0.5f && Samp->BorderColor[1] >= 0.5f &&
        Samp->BorderColor[2] >= 0.5f && Samp->BorderColor[3] >= 0.5f)
    {
        BorderType = 2UL; /* OPAQUE_WHITE */
    }
    else if (Samp->BorderColor[3] >= 0.5f)
    {
        BorderType = 1UL; /* OPAQUE_BLACK */
    }

    /* CIK SQ_IMG_SAMP_WORD0: DEPTH_COMPARE_FUNC is bits [14:12] (gfx_7_2_sh_mask.h).
     * CIK SQ_IMG_SAMP_WORD2: MIP_FILTER is bits [27:26] (gfx_7_2_sh_mask.h). */
    Desc[0] = (ClampX << 0) |
              (ClampY << 3) |
              (ClampZ << 6) |
              (AnisoRatio << 9) |
              ((DepthCompareFunc & 0x7UL) << 12) |
              ((AnisoRatio >> 1) << 16) |
              (AnisoRatio << 21);
    Desc[1] = MinLodFixed |
              (MaxLodFixed << 12) |
              ((AnisoRatio != 0UL ? AnisoRatio + 6UL : 0UL) << 24);
    Desc[2] = ((ULONG)BiasFixed & 0x3FFFUL) |
              (FilterMag << 20) |
              (FilterMin << 22) |
              ((MipFilter & 0x3UL) << 26);
    Desc[3] = (BorderType << 30);
}

static BOOLEAN
Ps4WddmSamplerNeedsBorderTable(
    _In_ const PS4_3D_SAMPLER_DESC *Samp)
{
    const float *Color = Samp->BorderColor;

    if (Samp->AddressU != PS4_3D_ADDR_BORDER && Samp->AddressV != PS4_3D_ADDR_BORDER &&
        Samp->AddressW != PS4_3D_ADDR_BORDER)
        return FALSE;

    if (Color[0] == 0.0f && Color[1] == 0.0f && Color[2] == 0.0f)
        return Color[3] != 0.0f && Color[3] != 1.0f;
    return Color[0] != 1.0f || Color[1] != 1.0f || Color[2] != 1.0f || Color[3] != 1.0f;
}

static VOID
Ps4WddmBuildBorderSamplerDesc(
    _In_ const PS4_3D_SAMPLER_DESC *Samp,
    _In_ ULONG Index,
    _Inout_opt_ PULONG Table,
    _Out_writes_(4) PULONG Desc)
{
    Ps4WddmBuildSamplerDesc(Samp, Desc);
    if (Table != NULL && Ps4WddmSamplerNeedsBorderTable(Samp))
    {
        RtlCopyMemory(Table + Index * 4UL, Samp->BorderColor, sizeof(Samp->BorderColor));
        /* SQ_IMG_SAMP_WORD3: type 3 selects the table, indexed by bits [11:0]. */
        Desc[3] = (3UL << 30) | Index;
    }
}

static VOID
Ps4WddmSetBorderTable(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Addr,
    _In_ BOOLEAN Compute)
{
    ULONG Low = (ULONG)(Addr >> 8);
    ULONG High = (ULONG)(Addr >> 40) & 0xffUL;

    if (Compute)
    {
        Ps4IbSetUconfigReg(Ib, mmTA_CS_BC_BASE_ADDR, Low);
        Ps4IbSetUconfigReg(Ib, mmTA_CS_BC_BASE_ADDR + 1UL, High);
    }
    else
    {
        Ps4IbSetContextRegSeq(Ib, mmTA_BC_BASE_ADDR, 2UL);
        Ps4IbWrite(Ib, Low);
        Ps4IbWrite(Ib, High);
    }
}

static BOOLEAN
Ps4WddmEmitTimestamp(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Address)
{
    ULONG i;

    if (Address == 0ULL || (Address & (PS4_3D_TIMESTAMP_BYTES - 1UL)) != 0ULL ||
        Address >= (1ULL << 48))
        return FALSE;

    /* On GFX7 the second EOP samples the clock after the first makes the engines idle. */
    for (i = 0; i < 2UL; ++i)
    {
        Ps4IbWrite(Ib, PM4_PACKET3(PM4_EVENT_WRITE_EOP, 4UL));
        Ps4IbWrite(Ib, PM4_EVENT_BOTTOM_OF_PIPE_TS | (PM4_EVENT_INDEX_EOP << 8));
        Ps4IbWrite(Ib, (ULONG)Address);
        Ps4IbWrite(Ib, (ULONG)(Address >> 32) | PM4_EOP_CONFIRM_NO_INTERRUPT | PM4_EOP_DATA_GPU_CLOCK);
        Ps4IbWrite(Ib, 0UL);
        Ps4IbWrite(Ib, 0UL);
    }
    return TRUE;
}

static BOOLEAN
Ps4WddmValidRasterExtent(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    return Width != 0UL && Width <= PS4_WDDM_RASTER_MAX_DIM &&
           Height != 0UL && Height <= PS4_WDDM_RASTER_MAX_DIM;
}

static BOOLEAN
Ps4WddmValidBltExtent(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG SrcFormat,
    _In_ ULONGLONG SrcMc,
    _In_ ULONG DstWidth,
    _In_ ULONG DstHeight)
{
    PS4_WDDM_IMG_FMT ImgFmt;
    ULONG PitchPixels;

    if (SrcFormat == PS4_3D_FMT_S8_UINT_IN_Y ||
        !Ps4WddmValidRasterExtent(Cmd->SrcWidth, Cmd->SrcHeight) ||
        !Ps4WddmValidRasterExtent(DstWidth, DstHeight))
        return FALSE;

    if (Cmd->SrcWidth <= PS4_GFX3D_MAX_DIM && Cmd->SrcHeight <= PS4_GFX3D_MAX_DIM &&
        DstWidth <= PS4_GFX3D_MAX_DIM && DstHeight <= PS4_GFX3D_MAX_DIM)
        return TRUE;

    if (Cmd->Op != PS4_3D_OP_BLT_CONVERT || (SrcMc & 255ULL) != 0 ||
        !Ps4WddmMapImgFormat(SrcFormat, &ImgFmt) || ImgFmt.BlockCompressed ||
        ImgFmt.Depth1dTiled || ImgFmt.Bpp == 0 || Cmd->SrcPitchBytes % ImgFmt.Bpp != 0)
        return FALSE;

    /* GFX7.2 SQ_IMG_RSRC_WORD4.PITCH stores (pixels - 1) in 14 bits. */
    PitchPixels = Cmd->SrcPitchBytes / ImgFmt.Bpp;
    return PitchPixels >= Cmd->SrcWidth && PitchPixels <= PS4_WDDM_RASTER_MAX_DIM;
}

static BOOLEAN
Ps4WddmSurfaceTiles(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG Bpp,
    _In_ BOOLEAN AlignHeight,
    _Out_ PULONG PitchTileMax,
    _Out_ PULONG SliceTileMax)
{
    ULONG PitchPixels, Rows;

    if (!Ps4WddmValidRasterExtent(Width, Height) || Bpp == 0UL || PitchBytes % Bpp != 0UL)
        return FALSE;

    PitchPixels = PitchBytes / Bpp;
    if ((PitchPixels & 7UL) != 0UL || PitchPixels < Width || PitchPixels > PS4_WDDM_RASTER_MAX_DIM)
        return FALSE;

    /* GFX7.2 CB/DB pitch is 11 bits in groups of 8 pixels; slice is
     * 22 bits in groups of 64. Both fields encode the count minus one. */
    Rows = AlignHeight ? (Height + 7UL) & ~7UL : Height;
    *PitchTileMax = PitchPixels / 8UL - 1UL;
    *SliceTileMax = (PitchPixels * Rows + 63UL) / 64UL - 1UL;
    return TRUE;
}

BOOLEAN
Ps4Gfx3dMrtColorSpan(
    _In_ ULONG Format,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _Out_ PULONGLONG Span)
{
    PS4_WDDM_CB_FMT CbFmt;
    ULONG PitchTileMax, SliceTileMax;

    if (!Ps4WddmMapCbFormat(Format, &CbFmt) ||
        !Ps4WddmSurfaceTiles(Width, Height, PitchBytes, CbFmt.Bpp, FALSE, &PitchTileMax, &SliceTileMax))
        return FALSE;

    *Span = (ULONGLONG)(SliceTileMax + 1UL) * 64UL * CbFmt.Bpp;
    return TRUE;
}

static BOOLEAN
Ps4WddmEmitRtv(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Slot,
    _In_ ULONGLONG RtvMcAddr,
    _In_ ULONG RtvFormat,
    _In_ ULONG RtvWidth,
    _In_ ULONG RtvHeight,
    _In_ ULONG RtvPitchBytes,
    _In_ ULONG ColorWriteMask,
    _In_ BOOLEAN BlendEnable,
    _In_ BOOLEAN DualSourceBlend,
    _In_opt_ const PS4_WDDM_3D_CMD *Cmd,
    _In_opt_ const PS4_3D_BLEND_DESC *Blend)
{
    PS4_WDDM_CB_FMT CbFmt;
    ULONG PitchPixels;
    ULONG PitchTileMax;
    ULONG SliceTileMax;
    BOOLEAN AlignHeight = Cmd == NULL || !PS4_WDDM_3D_CMD_HAS_MRT(Cmd);
    BOOLEAN UseLinearGeneral;
    ULONG CbColor0Info;
    ULONG CbColor0Attrib;
    ULONG BlendCtrl = 0UL;
    ULONG RegOffset = Slot * PS4_CB_COLOR_REG_STRIDE;

    if (RtvMcAddr == 0ULL || (RtvMcAddr & 0xFFULL) != 0ULL ||
        !Ps4WddmMapCbFormat(RtvFormat, &CbFmt) || (DualSourceBlend && CbFmt.BlendBypass) ||
        !Ps4WddmSurfaceTiles(RtvWidth, RtvHeight, RtvPitchBytes, CbFmt.Bpp, AlignHeight,
                            &PitchTileMax, &SliceTileMax))
    {
        return FALSE;
    }

    PitchPixels = RtvPitchBytes / CbFmt.Bpp;
    UseLinearGeneral = !Ps4Gfx7LinearAligned(PitchPixels, CbFmt.Bpp);

    CbColor0Info = (CbFmt.CbFormat << 2) |
                   (CbFmt.NumberType << 8) |
                   (CbFmt.CompSwap << 11) |
                   (CbFmt.BlendClamp ? CIK_CB_INFO_BLEND_CLAMP : 0UL) |
                   (CbFmt.BlendBypass ? CIK_CB_INFO_BLEND_BYPASS : 0UL) |
                   CIK_CB_INFO_FMASK_COMP_DISABLE |
                   (UseLinearGeneral ? CIK_CB_INFO_LINEAR_GENERAL : 0UL);

    CbColor0Attrib = UseLinearGeneral ?
        PS4_GFX3D_TILE_LINEAR_GENERAL : PS4_GFX3D_TILE_LINEAR_ALIGNED;

    if (Slot == 0UL)
    {
        Ps4IbSetContextRegSeq(Ib, mmCB_TARGET_MASK, 2UL);
        Ps4IbWrite(Ib, ColorWriteMask & 0x0000000FUL);
        Ps4IbWrite(Ib, DualSourceBlend ? 0x000000FFUL : 0x0000000FUL);

        Ps4IbSetContextRegSeq(Ib, mmCB_BLEND_RED, 4UL);
        for (ULONG i = 0UL; i < 4UL; ++i)
            Ps4IbWrite(Ib, Cmd != NULL ? Ps4FloatToBits(Cmd->BlendFactor[i]) : 0UL);

        Ps4IbSetContextReg(Ib, mmCB_COLOR_CONTROL, CIK_CB_MODE_NORMAL | CIK_CB_ROP3_COPY);
    }

    if (Blend == NULL && Cmd != NULL)
        Blend = &Cmd->Blend;
    if (BlendEnable && ColorWriteMask != 0 && !CbFmt.BlendBypass && Blend != NULL)
    {
        ULONG SrcC = Ps4WddmMapBlendFactor(Blend->SrcBlend);
        ULONG DstC = Ps4WddmMapBlendFactor(Blend->DestBlend);
        ULONG OpC  = Ps4WddmMapBlendOp(Blend->BlendOp);
        ULONG SrcA = Ps4WddmMapBlendFactor(Blend->SrcBlendAlpha);
        ULONG DstA = Ps4WddmMapBlendFactor(Blend->DestBlendAlpha);
        ULONG OpA  = Ps4WddmMapBlendOp(Blend->BlendOpAlpha);

        BlendCtrl = (SrcC << 0) |
                    (OpC  << 5) |
                    (DstC << 8) |
                    (SrcA << 16) |
                    (OpA  << 21) |
                    (DstA << 24) |
                    (1UL  << 29) | /* SEPARATE_ALPHA_BLEND */
                    CIK_CB_BLEND_ENABLE;
    }
    if (Slot == 0UL)
        Ps4IbSetColorBlend(Ib, BlendCtrl, DualSourceBlend);
    else
        Ps4IbSetContextReg(Ib, mmCB_BLEND0_CONTROL + Slot, BlendCtrl);

    Ps4IbSetContextRegSeq(Ib, mmCB_COLOR0_BASE + RegOffset, 6UL);
    Ps4IbWrite(Ib, (ULONG)(RtvMcAddr >> 8));
    Ps4IbWrite(Ib, PitchTileMax);
    Ps4IbWrite(Ib, SliceTileMax);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, CbColor0Info);
    Ps4IbWrite(Ib, CbColor0Attrib);

    Ps4IbSetContextReg(Ib, mmCB_COLOR0_CMASK + RegOffset, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR0_FMASK + RegOffset, 0UL);
    return TRUE;
}

BOOLEAN
Ps4Gfx3dPlaceMsaaColor(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_GFX7_MSAA_COLOR_LAYOUT *Layout,
    _In_ ULONGLONG AllocationBase,
    _Out_ PULONGLONG Rtv,
    _Out_ PS4_GFX7_MSAA_DRAW_PROBE *Target)
{
    ULONGLONG Base;
    if (!Ps4Gfx7PlaceRgba8Msaa(AllocationBase, Layout->AllocationBytes, Layout, &Base))
        return FALSE;
    RtlZeroMemory(Target, sizeof(*Target));
    Target->Samples = Cmd->RtvSampleCount;
    Target->Mask = Cmd->Op == PS4_3D_OP_DRAW ? Cmd->RtvSampleMask : MAXULONG;
    Target->PerSample = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_PER_SAMPLE) != 0;
    Target->Center = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER) != 0;
    Target->Fmask = Base + Layout->FmaskOffset;
    Target->Cmask = Base + Layout->CmaskOffset;
    Target->ColorRows = Layout->Color.Rows;
    Target->FmaskPitch = Layout->Fmask.Pitch;
    Target->FmaskRows = Layout->Fmask.Rows;
    *Rtv = Base;
    return TRUE;
}

BOOLEAN
Ps4Gfx3dPlaceMsaaDepth(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout,
    _In_ ULONGLONG AllocationBase,
    _Out_ PULONGLONG Dsv,
    _Out_ PS4_GFX7_MSAA_DEPTH *Depth,
    _Inout_ PS4_GFX7_MSAA_DRAW_PROBE *Target)
{
    ULONG Bpp = Cmd->DsvFormat == PS4_3D_FMT_D16_UNORM ? 2UL : 4UL;
    BOOLEAN HasStencil = Ps4WddmDsvHasStencil(Cmd->DsvFormat) != 0;
    ULONGLONG Base;

    if (!Ps4Gfx7PlaceMsaa(AllocationBase, Layout->AllocationBytes, Layout->Bytes, &Base) ||
        !Ps4Gfx7LiverpoolMsaaDepth(Cmd->DsvWidth, Cmd->DsvHeight, Cmd->RtvSampleCount, Bpp, HasStencil,
                                   Gfx3d->Gfx->Config.TileModeArray, Gfx3d->Gfx->Config.MacroTileModeArray, Depth) ||
        RtlCompareMemory(&Depth->Z, &Layout->Z, sizeof(Depth->Z)) != sizeof(Depth->Z) ||
        RtlCompareMemory(&Depth->Stencil, &Layout->Stencil, sizeof(Depth->Stencil)) != sizeof(Depth->Stencil))
        return FALSE;

    Target->Samples = Cmd->RtvSampleCount;
    Target->Mask = Cmd->Op == PS4_3D_OP_DRAW ? Cmd->RtvSampleMask : MAXULONG;
    Target->Stencil = HasStencil ? Base + Layout->StencilOffset : 0ULL;
    Target->PerSample = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_PER_SAMPLE) != 0;
    Target->Center = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER) != 0;
    Target->Depth = Depth;
    *Dsv = Base;
    return TRUE;
}

static BOOLEAN
Ps4WddmEmitMsaaProbeTarget(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_GFX7_MSAA_DRAW_PROBE *Probe)
{
    const ULONG Tile = 14UL;
    ULONG Bpp = Ps4WddmMsaaColorBpp(Cmd->RtvFormat);
    ULONG Pitch, Slice, FmaskPitch, FmaskSlice;

    if (!Ps4Gfx7MsaaLogSamples(Probe->Samples) || !Probe->Fmask || !Probe->Cmask ||
        Probe->FirstSlice >= 2048UL || Probe->CmaskSliceTileMax > 0x3FFFUL ||
        ((Probe->Fmask | Probe->Cmask) & 255ULL) ||
        Probe->Fmask >= (1ULL << 40) || Probe->Cmask >= (1ULL << 40) ||
        Cmd->RtvHeight > Probe->ColorRows || Cmd->RtvHeight > Probe->FmaskRows ||
        !Bpp || !Ps4WddmSurfaceTiles(Cmd->RtvWidth, Probe->ColorRows, Cmd->RtvPitchBytes, Bpp, FALSE, &Pitch, &Slice) ||
        !Ps4WddmSurfaceTiles(Cmd->RtvWidth, Probe->FmaskRows, Probe->FmaskPitch, 1UL, FALSE,
                            &FmaskPitch, &FmaskSlice))
        return FALSE;

    Ps4IbSetContextRegSeq(Ib, mmCB_COLOR0_PITCH, 2UL);
    Ps4IbWrite(Ib, Pitch | (FmaskPitch << 20));
    Ps4IbWrite(Ib, Slice);
    if (Probe->FirstSlice)
        Ps4IbSetContextReg(Ib, mmCB_COLOR0_VIEW, Probe->FirstSlice | (Probe->FirstSlice << 13));
    Ps4IbSetContextReg(Ib, mmCB_COLOR0_CMASK, (ULONG)(Probe->Cmask >> 8));
    if (Probe->FirstSlice)
        Ps4IbSetContextReg(Ib, mmCB_COLOR0_CMASK + 1UL, Probe->CmaskSliceTileMax);
    Ps4IbSetContextRegSeq(Ib, mmCB_COLOR0_FMASK, 2UL);
    Ps4IbWrite(Ib, (ULONG)(Probe->Fmask >> 8));
    Ps4IbWrite(Ib, FmaskSlice);
    return Ps4Gfx7EmitMsaaSurfaceSamples(Ib, Probe->Samples, 0UL, Tile | (Tile << 5), NULL) &&
           Ps4Gfx7EmitMsaaRasterState(Ib, Probe->Samples, Probe->Mask, Probe->PerSample, Probe->Center,
                                     CIK_PA_SC_VPORT_SCISSOR_ENABLE, 0UL);
}

static VOID
Ps4WddmDisableRtv0(
    _Inout_ PPS4_IB_BUILDER Ib)
{
    Ps4IbSetContextRegSeq(Ib, mmCB_TARGET_MASK, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x0000000FUL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR_CONTROL, CIK_CB_MODE_DISABLE);
    Ps4IbSetColorBlend(Ib, 0UL, FALSE);
    Ps4IbSetContextReg(Ib, mmCB_COLOR0_INFO, 0UL);
}

static VOID
Ps4WddmMrtExportFormats(
    _In_ ULONG ExportMask,
    _In_ ULONG Fp16Mask,
    _In_ ULONG IntegerFormats,
    _In_ BOOLEAN PsDepthExport,
    _Out_ PULONG SpiFormat,
    _Out_ PULONG ShaderMask)
{
    ULONG PackedSlot = 0UL;

    *SpiFormat = 0UL;
    *ShaderMask = 0UL;
    /* SPI and EXP encode packed slots; CB keeps the original draw-buffer indices. */
    for (ULONG Slot = 0UL; Slot < PS4GPU_MRT_MAX_TARGETS; ++Slot)
    {
        if ((ExportMask & (1UL << Slot)) != 0UL)
        {
            ULONG Format = (IntegerFormats >> (Slot * 4UL)) & 0xFUL;
            if (Format == 0UL)
                Format = (Fp16Mask & (1UL << Slot)) != 0 ? CIK_SPI_SHADER_FP16_ABGR : CIK_SPI_SHADER_32_ABGR;
            *SpiFormat |= Format << (PackedSlot++ * 4UL);
            *ShaderMask |= 0xFUL << (Slot * 4UL);
        }
    }

    /* GFX7 needs export space for a NULL export when there is no MRTZ. */
    if (PackedSlot == 0UL && !PsDepthExport)
        *SpiFormat = CIK_SPI_SHADER_32_R;
}

static BOOLEAN
Ps4WddmEmitMrt(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_MRT *Mrt,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ BOOLEAN HasRtv0,
    _In_ ULONG ShaderMask)
{
    ULONG Mask = HasRtv0 && (Mrt->ExportMask & 1UL) != 0UL ? (Cmd->ColorWriteMask & 0xFUL) : 0UL;

    if (!HasRtv0)
    {
        Ps4IbSetContextRegSeq(Ib, mmCB_BLEND_RED, 4UL);
        for (ULONG i = 0UL; i < 4UL; ++i)
            Ps4IbWrite(Ib, Ps4FloatToBits(Cmd->BlendFactor[i]));
    }

    for (ULONG Slot = 1UL; Slot < PS4GPU_MRT_MAX_TARGETS; ++Slot)
    {
        const PS4GPU_MRT_TARGET *Rtv = &Mrt->Rtvs[Slot - 1UL];
        if (Rtv->Address != 0ULL && (Mrt->ExportMask & (1UL << Slot)) != 0UL)
        {
            if (!Ps4WddmEmitRtv(Ib, Slot, Rtv->Address, Rtv->Format,
                                 Rtv->Width, Rtv->Height, Rtv->PitchBytes,
                                 Rtv->ColorWriteMask, Rtv->BlendEnable != 0UL, FALSE, Cmd,
                                 PS4_WDDM_3D_CMD_HAS_MRT(Cmd) ? &Ps4WddmMrt(Cmd)->Rtvs[Slot - 1UL].Blend : NULL))
                return FALSE;
            Mask |= Rtv->ColorWriteMask << (Slot * 4UL);
        }
    }

    Ps4IbSetContextRegSeq(Ib, mmCB_TARGET_MASK, 2UL);
    Ps4IbWrite(Ib, Mask);
    Ps4IbWrite(Ib, ShaderMask);
    Ps4IbSetContextReg(Ib, mmCB_COLOR_CONTROL,
                     Mask != 0UL ? CIK_CB_MODE_NORMAL | CIK_CB_ROP3_COPY : CIK_CB_MODE_DISABLE);
    return TRUE;
}

static BOOLEAN
Ps4WddmEmitDsv(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG DsvMcAddr,
    _In_ ULONG DsvFormat,
    _In_ ULONG DsvWidth,
    _In_ ULONG DsvHeight,
    _In_ ULONG DsvPitchBytes,
    _In_ ULONG DepthControl,
    _In_ ULONG StencilControl,
    _In_ ULONG StencilRefMask,
    _In_ ULONG DbShaderControl,
    _In_opt_ const PS4_GFX7_MSAA_DRAW_PROBE *Probe)
{
    ULONG ZFormat;
    ULONG Bpp;
    ULONG HeightAligned;
    ULONG PitchTileMax;
    ULONG HeightTileMax;
    ULONG SliceTileMax;
    BOOLEAN HasStencil = Ps4WddmDsvHasStencil(DsvFormat);
    ULONGLONG ZBytes;
    ULONGLONG StencilMcAddr = 0ULL;
    ULONG DbDepthInfo;
    ULONG DbZInfo;
    ULONG DbStencilInfo = 0UL;

    if (DsvMcAddr == 0ULL || DsvWidth == 0 || DsvHeight == 0 || (DsvMcAddr & 0xFFULL) != 0ULL)
        return FALSE;

    switch ((PS4_3D_FORMAT)DsvFormat)
    {
        case PS4_3D_FMT_D32_FLOAT:
        case PS4_3D_FMT_D24_UNORM_S8_UINT:
        case PS4_3D_FMT_D32_FLOAT_S8X24_UINT:
            /* Public D24 currently uses Z_32_FLOAT; the Z_24 candidate is probe-only.
             * Non-MSAA split stencil is stored after the 256B-aligned Z plane. */
            ZFormat = CIK_Z_32_FLOAT;
            Bpp = 4UL;
            break;

        case PS4_3D_FMT_D16_UNORM:
            ZFormat = CIK_Z_16;
            Bpp = 2UL;
            break;

        default:
            return FALSE;
    }

    HeightAligned = Probe ? Probe->Depth->Z.Rows : (DsvHeight + 7UL) & ~7UL;
    if (DsvHeight > HeightAligned ||
        !Ps4WddmSurfaceTiles(DsvWidth, HeightAligned, DsvPitchBytes, Bpp, FALSE,
                            &PitchTileMax, &SliceTileMax))
        return FALSE;
    HeightTileMax = HeightAligned / 8UL - 1UL;

    /* CIK DB requires 1D/2D depth micro-tiling (GB_TILE_MODE5 = ARRAY_1D_TILED_THIN1 + P8_32x32_16x16) */
    DbDepthInfo = (2UL << 4) |  /* ARRAY_MODE = ARRAY_1D_TILED_THIN1 */
                  (12UL << 8);  /* PIPE_CONFIG = ADDR_SURF_P8_32x32_16x16 */

    DbZInfo = (ZFormat & 0x3UL) |
              ((PS4_GFX3D_TILE_DEPTH_1D & 0x7UL) << 20) |
              CIK_DB_Z_INFO_ZRANGE_PRECISION;

    if (HasStencil)
    {
        ZBytes = ((ULONGLONG)DsvPitchBytes * (ULONGLONG)HeightAligned + 255ULL) & ~255ULL;
        StencilMcAddr = DsvMcAddr + ZBytes;
        DbStencilInfo = CIK_STENCIL_8 |
                        ((PS4_GFX3D_TILE_DEPTH_1D & 0x7UL) << 20);
    }

    if (Probe)
    {
        const PS4_GFX7_MSAA_DEPTH *Depth = Probe->Depth;
        if (DsvFormat == PS4_3D_FMT_D24_UNORM_S8_UINT && (Depth->ZInfo & 3UL) == CIK_Z_24)
            ZFormat = CIK_Z_24;
        if (DsvMcAddr >= (1ULL << 40) || DsvPitchBytes != Depth->Z.Pitch * Bpp ||
            (Depth->ZInfo & 3UL) != ZFormat || HasStencil != (Depth->StencilInfo != 0UL) ||
            (HasStencil && (!Probe->Stencil || (Probe->Stencil & 255ULL) || Probe->Stencil >= (1ULL << 40))))
            return FALSE;
        DbDepthInfo = Depth->DepthInfo;
        DbZInfo = Depth->ZInfo;
        DbStencilInfo = Depth->StencilInfo;
        StencilMcAddr = Probe->Stencil;
    }

    Ps4IbSetContextRegSeq(Ib, mmDB_RENDER_CONTROL, 6UL);
    Ps4IbWrite(Ib, 0UL); /* DB_RENDER_CONTROL */
    Ps4IbWrite(Ib, 0UL); /* DB_COUNT_CONTROL */
    Ps4IbWrite(Ib, 0UL); /* DB_DEPTH_VIEW */
    Ps4IbWrite(Ib, 0UL); /* DB_RENDER_OVERRIDE */
    Ps4IbWrite(Ib, 0UL); /* DB_RENDER_OVERRIDE2 */
    Ps4IbWrite(Ib, 0UL); /* DB_HTILE_DATA_BASE */

    Ps4IbSetContextReg(Ib, mmDB_HTILE_SURFACE, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmDB_DEPTH_INFO, 9UL);
    Ps4IbWrite(Ib, DbDepthInfo);                                     /* DB_DEPTH_INFO */
    Ps4IbWrite(Ib, DbZInfo);                                         /* DB_Z_INFO */
    Ps4IbWrite(Ib, DbStencilInfo);                                   /* DB_STENCIL_INFO */
    Ps4IbWrite(Ib, (ULONG)(DsvMcAddr >> 8));                         /* DB_Z_READ_BASE */
    Ps4IbWrite(Ib, HasStencil ? (ULONG)(StencilMcAddr >> 8) : 0UL);  /* DB_STENCIL_READ_BASE */
    Ps4IbWrite(Ib, (ULONG)(DsvMcAddr >> 8));                         /* DB_Z_WRITE_BASE */
    Ps4IbWrite(Ib, HasStencil ? (ULONG)(StencilMcAddr >> 8) : 0UL);  /* DB_STENCIL_WRITE_BASE */
    Ps4IbWrite(Ib, PitchTileMax | (HeightTileMax << 11));            /* DB_DEPTH_SIZE */
    Ps4IbWrite(Ib, SliceTileMax);                                    /* DB_DEPTH_SLICE */

    Ps4IbSetContextRegSeq(Ib, mmDB_STENCIL_CONTROL, 3UL);
    Ps4IbWrite(Ib, StencilControl);
    Ps4IbWrite(Ib, StencilRefMask);
    Ps4IbWrite(Ib, StencilRefMask);

    Ps4IbSetContextReg(Ib, mmDB_DEPTH_CONTROL, DepthControl);
    Ps4IbSetContextReg(Ib, mmDB_SHADER_CONTROL, DbShaderControl);
    return TRUE;
}

/* PA_CL_VS_OUT_CNTL and SPI_SHADER_POS_FORMAT of the hardware vertex stage.
 * GFX7 position exports are consecutive: POS0, the misc vector of a GS copy
 * shader that writes a layer or viewport index, then each live distance vector. */
static VOID
Ps4WddmPositionExports(
    _In_ ULONG DistanceMasks,
    _In_ BOOLEAN MiscVector,
    _In_ BOOLEAN UseLayer,
    _In_ BOOLEAN UseViewport,
    _Out_ PULONG VsOutCntl,
    _Out_ PULONG PosFormat)
{
    ULONG DistanceSlots = (DistanceMasks | (DistanceMasks >> 8)) & 0xFFUL;
    ULONG Shift = 0UL;

    *VsOutCntl = DistanceMasks;
    *PosFormat = CIK_SPI_SHADER_4COMP;
    if (MiscVector)
    {
        *VsOutCntl |= (1UL << 21) | (1UL << 24); /* VS_OUT_MISC_VEC_ENA, MISC_SIDE_BUS_ENA */
        if (UseLayer)
            *VsOutCntl |= 1UL << 18; /* USE_VTX_RENDER_TARGET_INDX */
        if (UseViewport)
            *VsOutCntl |= 1UL << 19; /* USE_VTX_VIEWPORT_INDX */
        *PosFormat |= CIK_SPI_SHADER_4COMP << (Shift += 4UL);
    }
    if (DistanceSlots != 0UL)
    {
        *VsOutCntl |= 1UL << 22; /* VS_OUT_CCDIST0_VEC_ENA */
        *PosFormat |= CIK_SPI_SHADER_4COMP << (Shift += 4UL);
        if (DistanceSlots & 0xF0UL)
        {
            *VsOutCntl |= 1UL << 23; /* VS_OUT_CCDIST1_VEC_ENA */
            *PosFormat |= CIK_SPI_SHADER_4COMP << (Shift + 4UL);
        }
    }
}

/* Replaces the position export state of the common context for a copy shader
 * that exports the misc vector. */
static VOID
Ps4WddmEmitGsOutputState(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG DistanceMasks)
{
    ULONG VsOutCntl, PosFormat;

    /* Without a second slice, D3D11 sends every layer index to the first one. */
    Ps4WddmPositionExports(DistanceMasks, TRUE, Ps4WddmLayers(Cmd) > 1UL,
                           Ps4WddmUsesViewportArray(Cmd) != 0, &VsOutCntl, &PosFormat);
    Ps4IbSetContextReg(Ib, mmPA_CL_VS_OUT_CNTL, VsOutCntl);
    Ps4IbSetContextReg(Ib, mmSPI_SHADER_POS_FORMAT, PosFormat);
}

/* Programs all 16 viewports and scissors. The common context has already set
 * slot 0, but it also narrowed the generic scissor to that slot. */
static VOID
Ps4WddmEmitViewportArray(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG TargetWidth,
    _In_ ULONG TargetHeight)
{
    ULONG Slot;

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_GENERIC_SCISSOR_TL, 2UL);
    Ps4IbWrite(Ib, 1UL << 31);
    Ps4IbWrite(Ib, ((TargetHeight & 0x7FFFUL) << 16) | (TargetWidth & 0x7FFFUL));

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_VPORT_SCISSOR_0_TL + 2UL, 2UL * (PS4_3D_MAX_VIEWPORTS - 1UL));
    for (Slot = 1UL; Slot < PS4_3D_MAX_VIEWPORTS; ++Slot)
    {
        const ULONG *Rect = Ps4WddmGsScissor(Cmd, Slot);
        ULONG Left = Rect[0] & 0xFFFFUL, Top = Rect[0] >> 16;
        ULONG Right = min(Rect[1] & 0xFFFFUL, TargetWidth), Bottom = min(Rect[1] >> 16, TargetHeight);

        if (Left >= Right || Top >= Bottom)
            Left = Top = Right = Bottom = 0UL;
        Ps4IbWrite(Ib, (1UL << 31) | (Top << 16) | Left);
        Ps4IbWrite(Ib, (Bottom << 16) | Right);
    }

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_VPORT_ZMIN_0 + 2UL, 2UL * (PS4_3D_MAX_VIEWPORTS - 1UL));
    for (Slot = 1UL; Slot < PS4_3D_MAX_VIEWPORTS; ++Slot)
    {
        const PS4_3D_VIEWPORT *Vp = &Cmd->ExtraViewports[Slot - 1UL];

        Ps4IbWrite(Ib, Ps4FloatToBits(min(Vp->MinDepth, Vp->MaxDepth)));
        Ps4IbWrite(Ib, Ps4FloatToBits(max(Vp->MinDepth, Vp->MaxDepth)));
    }

    Ps4IbSetContextRegSeq(Ib, mmPA_CL_VPORT_XSCALE + 6UL, 6UL * (PS4_3D_MAX_VIEWPORTS - 1UL));
    for (Slot = 1UL; Slot < PS4_3D_MAX_VIEWPORTS; ++Slot)
    {
        const PS4_3D_VIEWPORT *Vp = &Cmd->ExtraViewports[Slot - 1UL];
        float HalfW = Vp->Width * 0.5f;
        float HalfH = Vp->Height * 0.5f;

        Ps4IbWrite(Ib, Ps4FloatToBits(HalfW));
        Ps4IbWrite(Ib, Ps4FloatToBits(Vp->X + HalfW));
        Ps4IbWrite(Ib, Ps4FloatToBits(-HalfH));
        Ps4IbWrite(Ib, Ps4FloatToBits(Vp->Y + HalfH));
        Ps4IbWrite(Ib, Ps4FloatToBits(Vp->MaxDepth - Vp->MinDepth));
        Ps4IbWrite(Ib, Ps4FloatToBits(Vp->MinDepth));
    }

    /* A vertex reused by a primitive in another viewport needs a second transform. */
    Ps4IbSetContextReg(Ib, mmVGT_REUSE_OFF, 1UL);
}

static BOOLEAN
Ps4WddmEmitColorLayers(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG Slot,
    _In_ ULONG Format,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG Layers)
{
    PS4_WDDM_CB_FMT CbFmt;
    ULONG PitchTileMax, SliceTileMax;

    /* The slice register counts 64-pixel tiles and must describe the exact
     * distance between slices; linear general has no array support to rely on. */
    if (!Ps4WddmMapCbFormat(Format, &CbFmt) ||
        !Ps4WddmSurfaceTiles(Width, Height, PitchBytes, CbFmt.Bpp, FALSE, &PitchTileMax, &SliceTileMax) ||
        !Ps4Gfx7LinearAligned(PitchBytes / CbFmt.Bpp, CbFmt.Bpp) ||
        ((PitchBytes / CbFmt.Bpp * Height) & 63UL) != 0UL ||
        (Ps4WddmLayerBytes(PitchBytes, Height, FALSE) & 255ULL) != 0ULL)
        return FALSE;
    Ps4IbSetContextRegSeq(Ib, mmCB_COLOR0_SLICE + Slot * PS4_CB_COLOR_REG_STRIDE, 2UL);
    Ps4IbWrite(Ib, SliceTileMax);
    Ps4IbWrite(Ib, (Layers - 1UL) << 13); /* CB_COLORn_VIEW: SLICE_START 0, SLICE_MAX */
    return TRUE;
}

/* Widens the views of all bound targets from slice 0 to the layers of the draw. */
static BOOLEAN
Ps4WddmEmitLayeredViews(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ BOOLEAN DsvActive)
{
    ULONG Layers = Ps4WddmLayers(Cmd);
    ULONG Slot;

    if (Layers == 1UL)
        return TRUE;
    if (Addrs->Rtv != 0ULL &&
        !Ps4WddmEmitColorLayers(Ib, 0UL, Cmd->RtvFormat, Cmd->RtvWidth, Cmd->RtvHeight,
                                Cmd->RtvPitchBytes, Layers))
        return FALSE;
    for (Slot = 1UL; Addrs->Mrt != NULL && Slot < PS4GPU_MRT_MAX_TARGETS; ++Slot)
    {
        const PS4GPU_MRT_TARGET *Rtv = &Addrs->Mrt->Rtvs[Slot - 1UL];

        if (Rtv->Address != 0ULL &&
            !Ps4WddmEmitColorLayers(Ib, Slot, Rtv->Format, Rtv->Width, Rtv->Height,
                                    Rtv->PitchBytes, Layers))
            return FALSE;
    }
    if (DsvActive)
    {
        if (Ps4WddmDsvHasStencil(Cmd->DsvFormat) ||
            (Ps4WddmLayerBytes(Cmd->DsvPitchBytes, Cmd->DsvHeight, TRUE) & 255ULL) != 0ULL)
            return FALSE;
        Ps4IbSetContextReg(Ib, mmDB_RENDER_CONTROL + 2UL, (Layers - 1UL) << 13); /* DB_DEPTH_VIEW */
    }
    return TRUE;
}

static VOID
Ps4WddmDisableDsv(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG DbShaderControl)
{
    Ps4IbSetContextRegSeq(Ib, mmDB_RENDER_CONTROL, 5UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmDB_Z_INFO, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextReg(Ib, mmDB_DEPTH_CONTROL, 0UL);
    Ps4IbSetContextReg(Ib, mmDB_SHADER_CONTROL, DbShaderControl);
}

static VOID
Ps4WddmEmitCommonContext(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG TargetWidth,
    _In_ ULONG TargetHeight,
    _In_ ULONG ScissorTl,
    _In_ ULONG ScissorBr,
    _In_ float VpX,
    _In_ float VpY,
    _In_ float VpW,
    _In_ float VpH,
    _In_ float VpMinZ,
    _In_ float VpMaxZ,
    _In_ BOOLEAN YUp,
    _In_ BOOLEAN GlClipZ,
    _In_ ULONG ClipCntl,
    _In_ ULONG SuScModeCntl,
    _In_ ULONG ColorExportFormat,
    _In_ ULONG VsDistanceMasks,
    _In_ BOOLEAN PrimitiveId,
    _In_ BOOLEAN NoSamples,
    _In_ BOOLEAN PrivateAdvancedProbe)
{
    ULONG FullScissorBr = ((TargetHeight & 0x7FFFUL) << 16) | (TargetWidth & 0x7FFFUL);
    ULONG SampleMask = NoSamples ? 0UL : 0xFFFFFFFFUL;
    ULONG VsOutCntl;
    ULONG PosFormat;
    ULONG RasterCfg = 0x2A00161AUL;
    ULONG RasterCfg1 = (Gfx3d->Gmc->PciDeviceId == PS4_PCI_DEV_GLADIUS) ?
        0x0000002EUL : 0x00000000UL;
    float HalfW = VpW * 0.5f;
    float HalfH = VpH * 0.5f;
    float YScale = YUp ? HalfH : -HalfH;
    float ZScale = GlClipZ ? ((VpMaxZ - VpMinZ) * 0.5f) : (VpMaxZ - VpMinZ);
    float ZOffset = GlClipZ ? ((VpMaxZ + VpMinZ) * 0.5f) : VpMinZ;

    /* Context control + full shader/texture cache invalidation for newly uploaded shaders & resources */
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_CONTEXT_CONTROL, 1UL));
    Ps4IbWrite(Ib, 0x80000001UL);
    Ps4IbWrite(Ib, 0x80000000UL);

    if (PrivateAdvancedProbe || InterlockedExchange(&Gfx3d->WddmNeedsClearState, 0) != 0)
    {
        Ps4IbWrite(Ib, PM4_PACKET3(PM4_CLEAR_STATE, 0UL));
        Ps4IbWrite(Ib, 0UL);
    }

    Ps4IbSurfaceSync(Ib,
                     PM4_SH_ICACHE_ACTION_ENA |
                     PM4_SH_KCACHE_ACTION_ENA |
                     PM4_TC_ACTION_ENA |
                     PM4_TCL1_ACTION_ENA);

    /* Liverpool / Gladius RB/SE rasterizer config */
    Ps4IbSetContextRegSeq(Ib, mmPA_SC_RASTER_CONFIG, 2UL);
    Ps4IbWrite(Ib, RasterCfg);
    Ps4IbWrite(Ib, RasterCfg1);

    /* Screen, window, cliprect, generic, and viewport scissors */
    Ps4IbSetContextRegSeq(Ib, mmPA_SC_SCREEN_SCISSOR_TL, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, FullScissorBr);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_WINDOW_OFFSET, 13UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, (1UL << 31));
    Ps4IbWrite(Ib, FullScissorBr);
    Ps4IbWrite(Ib, 0x0000FFFFUL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x40004000UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x40004000UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x40004000UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x40004000UL);
    Ps4IbWrite(Ib, 0xAA99AAAAUL);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_GENERIC_SCISSOR_TL, 2UL);
    Ps4IbWrite(Ib, ScissorTl);
    Ps4IbWrite(Ib, ScissorBr);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_VPORT_SCISSOR_0_TL, 2UL);
    Ps4IbWrite(Ib, ScissorTl);
    Ps4IbWrite(Ib, ScissorBr);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_VPORT_ZMIN_0, 2UL);
    Ps4IbWrite(Ib, Ps4FloatToBits(min(VpMinZ, VpMaxZ)));
    Ps4IbWrite(Ib, Ps4FloatToBits(max(VpMinZ, VpMaxZ)));

    /* Viewport transform: D3D11 (YUp=FALSE, GlClipZ=FALSE) or OpenGL FBO/clip-Z */
    Ps4IbSetContextRegSeq(Ib, mmPA_CL_VPORT_XSCALE, 6UL);
    Ps4IbWrite(Ib, Ps4FloatToBits(HalfW));
    Ps4IbWrite(Ib, Ps4FloatToBits(VpX + HalfW));
    Ps4IbWrite(Ib, Ps4FloatToBits(YScale));
    Ps4IbWrite(Ib, Ps4FloatToBits(VpY + HalfH));
    Ps4IbWrite(Ib, Ps4FloatToBits(ZScale));
    Ps4IbWrite(Ib, Ps4FloatToBits(ZOffset));

    Ps4IbSetContextRegSeq(Ib, mmPA_CL_CLIP_CNTL, 3UL);
    Ps4IbWrite(Ib, ClipCntl);
    Ps4IbWrite(Ib, SuScModeCntl);
    Ps4IbWrite(Ib, 0x0000043FUL); /* PA_CL_VTE_CNTL: XYZ scale+offset + VTX_W0_FMT */

    Ps4WddmPositionExports(VsDistanceMasks, FALSE, FALSE, FALSE, &VsOutCntl, &PosFormat);
    Ps4IbSetContextReg(Ib, mmPA_CL_VS_OUT_CNTL, VsOutCntl);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_MODE_CNTL_0, 2UL);
    Ps4IbWrite(Ib, CIK_PA_SC_VPORT_SCISSOR_ENABLE);
    Ps4IbWrite(Ib, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_LINE_CNTL, 7UL);
    Ps4IbWrite(Ib, 0x00001000UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0x00000005UL);
    Ps4IbWrite(Ib, 0x3F800000UL);
    Ps4IbWrite(Ib, 0x3F800000UL);
    Ps4IbWrite(Ib, 0x3F800000UL);
    Ps4IbWrite(Ib, 0x3F800000UL);

    Ps4IbSetContextRegSeq(Ib, mmPA_SC_AA_MASK_X0Y0_X1Y0, 2UL);
    Ps4IbWrite(Ib, SampleMask);
    Ps4IbWrite(Ib, SampleMask);

    /* Unused MRT1..MRT7 disabled */
    Ps4IbSetContextReg(Ib, mmCB_COLOR1_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR2_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR3_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR4_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR5_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR6_INFO, 0UL);
    Ps4IbSetContextReg(Ib, mmCB_COLOR7_INFO, 0UL);

    /* VGT / IA fixed-function setup */
    Ps4IbSetContextReg(Ib, mmVGT_MULTI_PRIM_IB_RESET_EN, 0UL);
    Ps4IbSetContextReg(Ib, mmIA_MULTI_VGT_PARAM, 0x000000FFUL);
    /* Scenario A supplies VSPrimID in v2 with the GS stage disabled. */
    Ps4IbSetContextReg(Ib, mmVGT_GS_MODE, PrimitiveId ? 1UL : 0UL);
    Ps4IbSetContextReg(Ib, mmVGT_PRIMITIVEID_EN, PrimitiveId ? 1UL : 0UL);
    Ps4IbSetContextRegSeq(Ib, mmVGT_REUSE_OFF, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbSetContextReg(Ib, mmVGT_SHADER_STAGES_EN, 0UL);

    Ps4IbSetContextRegSeq(Ib, mmVGT_VERTEX_REUSE_BLOCK_CNTL, 2UL);
    Ps4IbWrite(Ib, 0x0000000EUL);
    Ps4IbWrite(Ib, 0x00000010UL);

    /* SPI common setup + CU enable masks */
    Ps4IbSetContextReg(Ib, mmSPI_TMPRING_SIZE, 0UL);
    Ps4IbSetContextRegSeq(Ib, mmSPI_SHADER_POS_FORMAT, 3UL);
    Ps4IbWrite(Ib, PosFormat);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, ColorExportFormat);

    Ps4IbSetContextReg(Ib, mmSPI_BARYC_CNTL, 0UL);

    Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_VS, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
    Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_PS, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
}

static VOID
Ps4WddmEmitPixelInterpolation(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ BOOLEAN HasUserPs)
{
    ULONG Limit = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP)
        ? PS4_3D_MAX_WIDE_INTERP_PARAMS : PS4_3D_MAX_INTERP_PARAMS;
    ULONG VsParamCount = min(Cmd->Vs.ParamCount, Limit);
    ULONG PsParamCount = HasUserPs ? min(Cmd->Ps.ParamCount, Limit) : 1UL;
    ULONG PsInputEna = HasUserPs ? Cmd->Ps.PsInputEna : 0UL;
    ULONG I;

    if (PsInputEna == 0UL)
        PsInputEna = CIK_SPI_PS_PERSP_CENTER_ENA;

    Ps4IbSetContextRegSeq(Ib, mmSPI_PS_INPUT_ENA, 3UL);
    Ps4IbWrite(Ib, PsInputEna);
    Ps4IbWrite(Ib, PsInputEna);
    /* SPI_INTERP_CONTROL_0 gates each SPI_PS_INPUT_CNTL_n.FLAT_SHADE bit. */
    Ps4IbWrite(Ib, HasUserPs ? CIK_SPI_INTERP_FLAT_SHADE_ENA : 0UL);

    Ps4IbSetContextReg(Ib, mmSPI_VS_OUT_CONFIG,
                       (VsParamCount > 0) ? ((VsParamCount - 1UL) << 1) : 0UL);
    Ps4IbSetContextReg(Ib, mmSPI_PS_IN_CONTROL, PsParamCount & 0x3FUL);

    if (!HasUserPs)
        Ps4IbSetContextReg(Ib, mmSPI_PS_INPUT_CNTL_0, 0UL);
    else if (PsParamCount > 0)
    {
        Ps4IbSetContextRegSeq(Ib, mmSPI_PS_INPUT_CNTL_0, PsParamCount);
        for (I = 0; I < PsParamCount; I++)
            Ps4IbWrite(Ib, I < PS4_3D_MAX_INTERP_PARAMS ? Cmd->Ps.PsInputCntl[I] :
                            Cmd->Vs.PsInputCntlUpper[I - PS4_3D_MAX_INTERP_PARAMS]);
    }
}

static BOOLEAN
Ps4WddmValidInterpolation(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ BOOLEAN D3dDraw,
    _In_ BOOLEAN HasUserPs)
{
    BOOLEAN Wide = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP) != 0;
    BOOLEAN PrimitiveId = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID) != 0;
    ULONG Limit = Wide ? PS4_3D_MAX_WIDE_INTERP_PARAMS : PS4_3D_MAX_INTERP_PARAMS;

    if ((Wide || PrimitiveId) &&
        (!D3dDraw || Cmd->Vs.ParamCount > Limit || Cmd->Ps.ParamCount > Limit ||
         (!HasUserPs && Cmd->Ps.ParamCount != 0UL)))
        return FALSE;

    return !PrimitiveId || (HasUserPs && Cmd->Vs.ParamCount != 0UL && Cmd->Ps.ParamCount != 0UL);
}

static VOID
Ps4WddmEmitPostFlush(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONG ColorSlots,
    _In_ BOOLEAN FlushDb)
{
    ULONG Coher = PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA;

    if (ColorSlots != 0UL)
        Coher |= (ColorSlots * PM4_CB0_DEST_BASE_ENA) | PM4_CB_ACTION_ENA;
    if (FlushDb)
        Coher |= PM4_DB_DEST_BASE_ENA | PM4_DB_ACTION_ENA;

    Ps4IbEventWrite(Ib, PM4_EVENT_PS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
    Ps4IbEventWrite(Ib, PM4_EVENT_CACHE_FLUSH_AND_INV, PM4_EVENT_INDEX_GENERIC);
    Ps4IbSurfaceSync(Ib, Coher);
}

static VOID
Ps4WddmResetProbeMsaa(_Inout_ PPS4_IB_BUILDER Ib)
{
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_DB_EQAA, 0UL);
    Ps4IbSetContextReg(Ib, mmPA_SC_AA_CONFIG, 0UL);
    Ps4IbSetContextReg(Ib, mmPA_SC_MODE_CNTL_0, CIK_PA_SC_VPORT_SCISSOR_ENABLE);
}

static BOOLEAN
Ps4WddmComputeScissor(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG TargetWidth,
    _In_ ULONG TargetHeight,
    _Out_ PULONG OutScissorTl,
    _Out_ PULONG OutScissorBr)
{
    ULONG ScL = 0UL;
    ULONG ScT = 0UL;
    ULONG ScR = TargetWidth;
    ULONG ScB = TargetHeight;

    if ((Cmd->DrawFlags & PS4_3D_DRAW_SCISSOR_ENABLE) != 0)
    {
        LONG L = Cmd->ScissorLeft;
        LONG T = Cmd->ScissorTop;
        LONG R = Cmd->ScissorRight;
        LONG B = Cmd->ScissorBottom;

        if (L < 0) L = 0;
        if (T < 0) T = 0;
        if (R < 0) R = 0;
        if (B < 0) B = 0;

        ScL = ((ULONG)L > TargetWidth)  ? TargetWidth  : (ULONG)L;
        ScT = ((ULONG)T > TargetHeight) ? TargetHeight : (ULONG)T;
        ScR = ((ULONG)R > TargetWidth)  ? TargetWidth  : (ULONG)R;
        ScB = ((ULONG)B > TargetHeight) ? TargetHeight : (ULONG)B;

        if (ScR <= ScL || ScB <= ScT)
            return FALSE;
    }

    *OutScissorTl = (1UL << 31) | ((ScT & 0x7FFFUL) << 16) | (ScL & 0x7FFFUL);
    *OutScissorBr = ((ScB & 0x7FFFUL) << 16) | (ScR & 0x7FFFUL);
    return TRUE;
}

static VOID
Ps4WddmEmitZpassSnapshot(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Address)
{
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_EVENT_WRITE, 2UL));
    Ps4IbWrite(Ib, PM4_EVENT_ZPASS_DONE | (PM4_EVENT_INDEX_ZPASS << 8));
    Ps4IbWrite(Ib, (ULONG)Address);
    Ps4IbWrite(Ib, (ULONG)(Address >> 32));
}

#include "ps4_gfx7_tess_tri_packets.h"
#include "ps4_gfx7_tess_tri_backing.h"
/* The probes build whole WDDM draws behind the descriptor tables of their slot. */
C_ASSERT(PS4_TESS_TRI_IB_BYTES >= PS4_WDDM_3D_SLOT_IB_OFF + 4096UL);
#include "ps4_gfx7_advanced_probe_packets.h"

C_ASSERT(PS4_PROBE_ES_RING_DESC_OFFSET + 4 * sizeof(ULONG) <= PS4_3D_VS_TBL_SIZE);
C_ASSERT(sizeof(Ps4ProbeEsCode) <= 256 && sizeof(Ps4ProbeGsCode) <= 256 && sizeof(Ps4ProbeCopyVsCode) <= 256);
C_ASSERT(sizeof(Ps4GcnPsOcclusionProbe) <= 256);

static VOID
Ps4WddmEmitPipelineSnapshot(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Address,
    _In_ BOOLEAN Before)
{
    if (Before)
        Ps4IbEventWrite(Ib, PM4_EVENT_PIPELINESTAT_START, PM4_EVENT_INDEX_GENERIC);
    else
        Address += sizeof(PS4_3D_PIPELINE_SNAPSHOT);

    Ps4IbWrite(Ib, PM4_PACKET3(PM4_EVENT_WRITE, 2UL));
    Ps4IbWrite(Ib, PM4_EVENT_SAMPLE_PIPELINESTAT | (PM4_EVENT_INDEX_PIPELINESTAT << 8));
    Ps4IbWrite(Ib, (ULONG)Address);
    Ps4IbWrite(Ib, (ULONG)(Address >> 32));

    if (!Before)
        Ps4IbEventWrite(Ib, PM4_EVENT_PIPELINESTAT_STOP, PM4_EVENT_INDEX_GENERIC);
}

/* Samples the counters of every stream with a buffer. As in Mesa's si_query.c,
 * they count only between PIPELINESTAT_START and PIPELINESTAT_STOP, which are already
 * around the samples if the draw also takes pipeline statistics. */
static VOID
Ps4WddmEmitSoStats(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONGLONG Address,
    _In_ BOOLEAN Counting,
    _In_ BOOLEAN Before)
{
    /* SAMPLE_STREAMOUTSTATS, then 1..3: gfx7.json, VGT_EVENT_TYPE. */
    static const UCHAR Events[4] = {0x20, 0x01, 0x02, 0x03};
    ULONG Streams = 0UL, i;

    for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
        if (Cmd->GsSo.Targets[i].Enabled)
            Streams |= 1UL << (Cmd->GsSo.Streams[i] & 3UL);
    if (Before && !Counting)
        Ps4IbEventWrite(Ib, PM4_EVENT_PIPELINESTAT_START, PM4_EVENT_INDEX_GENERIC);
    if (!Before)
        Address += FIELD_OFFSET(PS4_3D_SO_STATS_RESULT, Counters[1]);
    for (i = 0; i < 4UL; ++i)
    {
        const ULONGLONG Sample = Address + i * 2UL * sizeof(ULONGLONG);

        if (!(Streams & (1UL << i)))
            continue;
        Ps4IbWrite(Ib, PM4_PACKET3(PM4_EVENT_WRITE, 2UL));
        Ps4IbWrite(Ib, Events[i] | (PM4_EVENT_INDEX_STREAMOUTSTATS << 8));
        Ps4IbWrite(Ib, (ULONG)Sample);
        Ps4IbWrite(Ib, (ULONG)(Sample >> 32));
    }
    if (!Before && !Counting)
        Ps4IbEventWrite(Ib, PM4_EVENT_PIPELINESTAT_STOP, PM4_EVENT_INDEX_GENERIC);
}

static BOOLEAN
Ps4WddmValidPipelineStatsAddress(
    _In_ ULONGLONG Address)
{
    return Address != 0ULL && (Address & 7ULL) == 0ULL &&
           Address <= (1ULL << 48) - sizeof(PS4_3D_PIPELINE_RESULT);
}

static VOID
Ps4WddmEmitComputeSetup(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Code,
    _In_ ULONG Rsrc1,
    _In_ ULONG Rsrc2,
    _In_reads_(3) const ULONG *Threads,
    _In_reads_(PS4_3D_CS_USER_SGPRS) const ULONG *UserData)
{
    ULONG i;

    Ps4IbSurfaceSync(Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA |
                         PM4_TCL1_ACTION_ENA | PM4_SH_ICACHE_ACTION_ENA | PM4_SH_KCACHE_ACTION_ENA);
    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_STATIC_THREAD_MGMT_SE0, 2UL, TRUE);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_STATIC_THREAD_MGMT_SE2, 2UL, TRUE);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbWrite(Ib, 0xFFFFFFFFUL);
    Ps4IbSetShReg(Ib, mmCOMPUTE_RESOURCE_LIMITS, 0UL, TRUE);
    Ps4IbSetShReg(Ib, mmCOMPUTE_TMPRING_SIZE, 0UL, TRUE);
    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_START_X, 3UL, TRUE);
    for (i = 0; i < 3UL; ++i)
        Ps4IbWrite(Ib, 0UL);
    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_NUM_THREAD_X, 3UL, TRUE);
    for (i = 0; i < 3UL; ++i)
        Ps4IbWrite(Ib, Threads[i]);

    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_PGM_LO, 2UL, TRUE);
    Ps4IbWrite(Ib, (ULONG)(Code >> 8));
    Ps4IbWrite(Ib, (ULONG)(Code >> 40));
    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_PGM_RSRC1, 2UL, TRUE);
    Ps4IbWrite(Ib, Rsrc1);
    Ps4IbWrite(Ib, Rsrc2);
    Ps4IbSetShRegSeq(Ib, mmCOMPUTE_USER_DATA_0, PS4_3D_CS_USER_SGPRS, TRUE);
    for (i = 0; i < PS4_3D_CS_USER_SGPRS; ++i)
        Ps4IbWrite(Ib, UserData[i]);
}

static ULONG
Ps4WddmComputeRsrc2(
    _In_ ULONG Rsrc2,
    _In_ ULONG LdsBlocks)
{
    return (Rsrc2 & ~(0x1FFUL << 15)) |
           (PS4_3D_CS_USER_SGPRS << 1) |
           (1UL << 7) | (1UL << 8) | (1UL << 9) | /* workgroup XYZ */
           (2UL << 11) |                           /* local XYZ */
           ((LdsBlocks & 0x1FFUL) << 15);
}

static VOID
Ps4WddmEmitDispatch(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONGLONG IndirectAddress,
    _In_ ULONGLONG PipelineStats,
    _In_ ULONGLONG Predicate)
{
    ULONG PredicateLength = 0UL;

    if (PipelineStats != 0ULL)
        Ps4WddmEmitPipelineSnapshot(Ib, PipelineStats, TRUE);
    if (Predicate != 0ULL)
        PredicateLength = Ps4IbBeginPredicate(Ib, Predicate);

    if ((Cmd->DispatchFlags & PS4_3D_DISPATCH_INDIRECT) != 0UL)
    {
        Ps4IbWrite(Ib, PM4_PACKET3_COMPUTE(PM4_SET_BASE, 2UL));
        Ps4IbWrite(Ib, 1UL); /* indirect args base */
        Ps4IbWrite(Ib, (ULONG)IndirectAddress);
        Ps4IbWrite(Ib, (ULONG)(IndirectAddress >> 32));

        Ps4IbWrite(Ib, PM4_PACKET3_COMPUTE(PM4_DISPATCH_INDIRECT, 1UL));
        Ps4IbWrite(Ib, 0UL);
    }
    else
    {
        Ps4IbWrite(Ib, PM4_PACKET3_COMPUTE(PM4_DISPATCH_DIRECT, 3UL));
        Ps4IbWrite(Ib, Cmd->DispatchGroups[0]);
        Ps4IbWrite(Ib, Cmd->DispatchGroups[1]);
        Ps4IbWrite(Ib, Cmd->DispatchGroups[2]);
    }
    Ps4IbWrite(Ib, CIK_COMPUTE_DISPATCH_INITIATOR);
    if (Predicate != 0ULL)
        Ps4IbEndConditional(Ib, PredicateLength);

    /* Make completed UAV writes visible to graphics, SDMA and the CPU. */
    Ps4IbEventWrite(Ib, PM4_EVENT_CS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
    Ps4IbSurfaceSync(Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA |
                       PM4_TCL1_ACTION_ENA | PM4_SH_KCACHE_ACTION_ENA);
    if (PipelineStats != 0ULL)
        Ps4WddmEmitPipelineSnapshot(Ib, PipelineStats, FALSE);
}

static NTSTATUS
Ps4Gfx3dBuildMsaaReadIb(
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_reads_(8) const ULONG *Src,
    _In_reads_(8) const ULONG *Dst,
    _In_ ULONG Samples,
    _In_ ULONG Sample,
    _In_ ULONG Layer,
    _In_reads_opt_(8) const ULONG *Fmask,
    _In_ ULONGLONG Predicate,
    _Out_writes_bytes_(SlotSize) PVOID Slot,
    _In_ ULONG SlotSize,
    _In_ ULONGLONG SlotMc,
    _Out_ PULONGLONG IbMc,
    _Out_ PULONG IbDwords)
{
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_IB_BUILDER Ib;
    ULONG UserData[PS4_3D_CS_USER_SGPRS] = {0};
    PULONG Table = Slot;
    ULONG Width, Height;
    ULONGLONG Code;
    BOOLEAN Srgb;

    if (IbMc != NULL) *IbMc = 0ULL;
    if (IbDwords != NULL) *IbDwords = 0UL;
    if (Gfx3d == NULL || !Gfx3d->Initialized || !Gfx3d->ShaderBo.GpuMcAddr ||
        Gfx3d->ShaderBo.GpuMcAddr >= (1ULL << 48) || Slot == NULL ||
        Src == NULL || Dst == NULL || IbMc == NULL || IbDwords == NULL ||
        SlotSize < PS4_WDDM_3D_SLOT_MIN_BYTES || SlotMc == 0ULL || (SlotMc & 255ULL) ||
        SlotMc > (1ULL << 48) - SlotSize ||
        !Ps4Gfx7MsaaLogSamples(Samples) || (Sample != MAXULONG && Sample >= Samples) || (Fmask && Sample == MAXULONG) ||
        (Layer != MAXULONG && (Sample == MAXULONG || Predicate)) ||
        (Predicate && !Ps4ValidPredicateAddress(Predicate)))
        return STATUS_INVALID_PARAMETER;
    Srgb = Ps4Gfx7ResolveSrgbSource(Src);
    if (Srgb && Fmask)
        return STATUS_INVALID_PARAMETER;
    Srgb = Srgb && Sample == MAXULONG;
    Code = Gfx3d->ShaderBo.GpuMcAddr + (Layer != MAXULONG ?
        (Fmask ? PS4_GCN_CS_FMASK_ARRAY_OFFSET : PS4_GCN_CS_MSAA_ARRAY_OFFSET) :
        Srgb ? PS4_GCN_CS_SRGB_RESOLVE_OFFSET :
        Fmask ? PS4_GCN_CS_FMASK_SAMPLE_OFFSET :
        Sample != MAXULONG ? PS4_GCN_CS_MSAA_SAMPLE_OFFSET : Samples == 4UL ?
        PS4_GCN_CS_RESOLVE4_OFFSET : PS4_GCN_CS_RESOLVE8_OFFSET);
    if (Code >= (1ULL << 48) || (Code & 255ULL) != 0ULL)
        return STATUS_INVALID_PARAMETER;
    if (Layer != MAXULONG && Fmask &&
        ((Fmask[1] & 0x3FF00000UL) != (((Samples == 4UL ? 49UL : 54UL) << 20) | (4UL << 26)) ||
         Fmask[2] != Src[2] || Fmask[3] != 0xD0E00924UL ||
         (Fmask[4] & 0x1FFFUL) != (Src[4] & 0x1FFFUL) || Fmask[5] != Src[5]))
        return STATUS_INVALID_PARAMETER;
    if (!Ps4Gfx7PrepareMsaaReadDescriptors(Table, Src, Dst, Samples, Layer, Fmask ? MAXULONG : Sample))
        return STATUS_INVALID_PARAMETER;
    Width = Table[PS4_3D_CS_TBL_UAV_DIM_OFFSET / sizeof(ULONG)];
    Height = Table[PS4_3D_CS_TBL_UAV_DIM_OFFSET / sizeof(ULONG) + 1UL];
    if (!Ps4Gfx7PrepareResolveDispatch(&Cmd, Width, Height, Samples))
        return STATUS_INVALID_PARAMETER;

    UserData[0] = (ULONG)SlotMc;
    UserData[1] = (ULONG)(SlotMc >> 32);
    if (Srgb)
    {
        UserData[2] = Samples;
        UserData[3] = Samples == 4UL ? 0x3E800000UL : 0x3E000000UL;
    }
    else if (Sample != MAXULONG)
        UserData[2] = Sample;
    if (Layer != MAXULONG)
        UserData[3] = Layer;
    if (Fmask)
    {
        RtlCopyMemory((PUCHAR)Slot + PS4_3D_CS_TBL_SRV_OFFSET + 8UL * sizeof(ULONG), Fmask, 8UL * sizeof(ULONG));
        if (Layer == MAXULONG)
            UserData[3] = Ps4Gfx7MsaaLogSamples(Samples);
    }
    Ps4IbInit(&Ib, (PULONG)((PUCHAR)Slot + PS4_WDDM_3D_SLOT_IB_OFF),
              (SlotSize - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    Ps4WddmEmitComputeSetup(&Ib, Code, PS4_GCN_RSRC1_CS_RESOLVE, Ps4WddmComputeRsrc2(0UL, 0UL),
                           Cmd.ThreadGroupSize, UserData);
    Ps4WddmEmitDispatch(&Ib, &Cmd, 0ULL, 0ULL, Predicate);
    if (Ib.Overflow)
        return STATUS_BUFFER_TOO_SMALL;
    KeMemoryBarrier();
    *IbMc = SlotMc + PS4_WDDM_3D_SLOT_IB_OFF;
    *IbDwords = Ib.Pos;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gfx3dBuildResolveIb(
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_reads_(8) const ULONG *Src,
    _In_reads_(8) const ULONG *Dst,
    _In_ ULONG Samples,
    _In_ ULONG Sample,
    _In_reads_opt_(8) const ULONG *Fmask,
    _In_ ULONGLONG Predicate,
    _Out_writes_bytes_(SlotSize) PVOID Slot,
    _In_ ULONG SlotSize,
    _In_ ULONGLONG SlotMc,
    _Out_ PULONGLONG IbMc,
    _Out_ PULONG IbDwords)
{
    return Ps4Gfx3dBuildMsaaReadIb(Gfx3d, Src, Dst, Samples, Sample, MAXULONG, Fmask, Predicate,
                                  Slot, SlotSize, SlotMc, IbMc, IbDwords);
}

static BOOLEAN
Ps4Gfx3dMsaaCopyDepth(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs)
{
    PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
    ULONGLONG Src, Dst;
    if (!Ps4Gfx7DsvMsaaCopyLayout(Cmd, &Layout) ||
        !Ps4Gfx7PlaceMsaa(Addrs->Src, Layout.AllocationBytes, Layout.Bytes, &Src) ||
        !Ps4Gfx7PlaceMsaa(Addrs->Dst, Layout.AllocationBytes, Layout.Bytes, &Dst) ||
        (Addrs->Dst < Addrs->Src + Layout.AllocationBytes && Addrs->Src < Addrs->Dst + Layout.AllocationBytes))
        return FALSE;
    Ps4Gfx7EmitLinearDma(Ib, Src, Dst, Layout.Z.Bytes);
    if (Layout.Stencil.Bytes)
        Ps4Gfx7EmitLinearDma(Ib, Src + Layout.StencilOffset, Dst + Layout.StencilOffset, Layout.Stencil.Bytes);
    return TRUE;
}

static NTSTATUS
Ps4Gfx3dMsaaTransferAddresses(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _Out_ PS4_GFX7_MSAA_COLOR_LAYOUT *Layout,
    _Out_ PULONGLONG Src,
    _Out_ PULONGLONG Dst)
{
    const ULONGLONG Limit = 1ULL << 40;
    ULONGLONG DstBytes;

    if (!Ps4Gfx7Rgba8TransferLayout(Cmd, Layout, &DstBytes))
        return STATUS_INVALID_PARAMETER;
    if (!Ps4Gfx7PlaceRgba8Msaa(Addrs->Src, Layout->AllocationBytes, Layout, Src) ||
        !Addrs->Dst || Addrs->Dst > Limit - DstBytes ||
        (Addrs->Dst < Addrs->Src + Layout->AllocationBytes && Addrs->Src < Addrs->Dst + DstBytes))
        return STATUS_INVALID_ADDRESS;
    if (Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        if (!Ps4Gfx7PlaceRgba8Msaa(Addrs->Dst, DstBytes, Layout, Dst))
            return STATUS_INVALID_ADDRESS;
    }
    else
    {
        if (Addrs->Dst & 255ULL)
            return STATUS_INVALID_ADDRESS;
        *Dst = Addrs->Dst;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4Gfx3dBuildWddmResolveIb(
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _Out_writes_bytes_(SlotSize) PVOID Slot,
    _In_ ULONG SlotSize,
    _In_ ULONGLONG SlotMc,
    _Out_ PULONGLONG IbMc,
    _Out_ PULONG IbDwords)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
    PS4_3D_SRV_BINDING Binding = {0};
    ULONG Src[8], Dst[8];
    ULONGLONG Color, Target;
    NTSTATUS Status = Ps4Gfx3dMsaaTransferAddresses(Cmd, Addrs, &Layout, &Color, &Target);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Average BGRA8 and A8 in storage order, without the shader-visible swizzle. */
    Binding.Format = Cmd->CopyFormat == PS4_3D_FMT_B8G8R8A8_UNORM ? PS4_3D_FMT_R8G8B8A8_UNORM :
                     Cmd->CopyFormat == PS4_3D_FMT_B8G8R8A8_SRGB ? PS4_3D_FMT_R8G8B8A8_SRGB :
                     Cmd->CopyFormat == PS4_3D_FMT_A8_UNORM ? PS4_3D_FMT_R8_UNORM : Cmd->CopyFormat;
    Binding.Width = Cmd->SrcWidth;
    Binding.Height = Cmd->SrcHeight;
    Binding.DepthOrArray = Binding.MipLevels = 1UL;
    Binding.PitchBytes = Cmd->SrcPitchBytes;
    Ps4WddmBuildSrvDesc(Color, &Binding, Src);
    Ps4Gfx3dSetMsaaSrv(Ps4Gfx7MsaaLogSamples(Cmd->CopyBpp) << PS4_3D_SRV_MSAA_SHIFT, Src);
    if (Binding.Format == PS4_3D_FMT_R8G8B8A8_SRGB)
        Binding.Format = PS4_3D_FMT_R8G8B8A8_UNORM;
    Binding.PitchBytes = Cmd->DstPitchBytes;
    Ps4WddmBuildSrvDesc(Target, &Binding, Dst);
    return Ps4Gfx3dBuildResolveIb(Gfx3d, Src, Dst, Cmd->CopyBpp, MAXULONG, NULL, Addrs->Predicate,
                                 Slot, SlotSize, SlotMc, IbMc, IbDwords);
}

static NTSTATUS
Ps4Gfx3dRunIntegerProbeIbLocked(PPS4_GFX3D_STATE Gfx3d, ULONG Slot, ULONGLONG IbMc, ULONG IbDwords,
                                PBOOLEAN InFlight)
{
    ULONGLONG Fence;
    NTSTATUS Status;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
    if (!NT_SUCCESS(Status))
        return Status;
    *InFlight = TRUE;
    Gfx3d->SlotFence[Slot] = Fence;
    Gfx3d->SlotIsCompute[Slot] = FALSE;
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
        return Status;
    *InFlight = FALSE;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}

/* A D3D11 clear drops the fraction of an integer channel and clamps the rest. The host test
 * recomputes these results with the conversion of the driver. */
static const struct
{
    ULONG Format;
    float Color[4];
    ULONG Expected;
} Ps4MsaaIntegerProbeCases[] = {
    {PS4_3D_FMT_R8G8B8A8_UINT, {-3.5f, 17.5f, 300.0f, 42.75f}, 0x2AFF1100UL},
    {PS4_3D_FMT_R8G8B8A8_SINT, {-300.0f, -18.5f, 126.75f, 3.5f}, 0x037EEE80UL}
};

static NTSTATUS
Ps4Gfx3dQualifyMsaaIntegerLocked(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_GFX7_MSAA_COLOR_LAYOUT *Layout,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Samples,
    _In_ ULONGLONG Source,
    _Inout_updates_(SourceWords) PULONG Pixels,
    _In_ ULONG SourceWords,
    _In_reads_(SourceWords / 32) const ULONG *Seen,
    _In_ ULONGLONG CopyMc,
    _Inout_updates_(SourceWords) PULONG CopyCpu,
    _In_ ULONGLONG ReadbackMc,
    _Inout_updates_(ReadbackPitch * ReadbackRows * 4) PULONG Readback,
    _In_ ULONG ReadbackPitch,
    _In_ ULONG ReadbackRows,
    _Out_ PBOOLEAN InFlight)
{
    const ULONG Guard = 0xA1E7FA14UL;
    const ULONG Fmask = Samples == 4UL ? 0xE4E4E4E4UL : 0x76543210UL;
    const ULONG FmaskFirst = Layout->FmaskOffset / sizeof(ULONG);
    const ULONG FmaskEnd = FmaskFirst + Layout->Fmask.Bytes / sizeof(ULONG);
    const ULONG PitchBytes = Layout->Color.Pitch * sizeof(ULONG);
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    PS4_GFX7_MSAA_DRAW_PROBE Target = {0};
    ULONG c;
    BOOLEAN Bad = FALSE;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_CLEAR_RTV;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    Cmd.Size = sizeof(Cmd);
    Cmd.RtvWidth = Width;
    Cmd.RtvHeight = Height;
    Cmd.RtvPitchBytes = PitchBytes;
    Cmd.RtvSampleCount = Samples;
    if (!Ps4Gfx3dPlaceMsaaColor(&Cmd, Layout, Source, &Addrs.Rtv, &Target) || Addrs.Rtv != Source)
        return STATUS_INVALID_ADDRESS;
    Addrs.ProbeMsaa = &Target;
    Addrs.ProbeMsaaIntegerClear = TRUE;

    for (c = 0; c < RTL_NUMBER_OF(Ps4MsaaIntegerProbeCases); ++c)
    {
        ULONG i, Sample, Slot, IbDwords, Errors = 0, GuardErrors = 0, Checked = 0, First = 0;
        ULONG Src[8], Dst[8];
        ULONGLONG SlotMc, IbMc;
        PUCHAR SlotCpu;
        NTSTATUS Status;
        PS4_3D_SRV_BINDING Binding = {0};

        Cmd.Op = PS4_3D_OP_CLEAR_RTV;
        Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
        Cmd.RtvFormat = Ps4MsaaIntegerProbeCases[c].Format;
        Cmd.RtvWidth = Width;
        Cmd.RtvHeight = Height;
        Cmd.RtvPitchBytes = PitchBytes;
        Cmd.RtvSampleCount = Samples;
        RtlCopyMemory(Cmd.ClearColor, Ps4MsaaIntegerProbeCases[c].Color, sizeof(Cmd.ClearColor));
        for (i = 0; i < SourceWords; ++i)
            Pixels[i] = i >= FmaskFirst && i < FmaskEnd ? Fmask : Guard;
        Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
        if (!NT_SUCCESS(Status))
            return Status;
        SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                       PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            return Status;
        Status = Ps4Gfx3dRunIntegerProbeIbLocked(Gfx3d, Slot, IbMc, IbDwords, InFlight);
        if (!NT_SUCCESS(Status))
            return Status;

        for (i = 0; i < SourceWords; ++i)
        {
            const ULONG Value = ((const volatile ULONG *)Pixels)[i];
            if (Seen[i / 32UL] & (1UL << (i % 32UL)))
            {
                if (!Checked)
                    First = Value;
                ++Checked;
                Errors += Value != Ps4MsaaIntegerProbeCases[c].Expected;
            }
            else
                GuardErrors += Value != (i >= FmaskFirst && i < FmaskEnd ? Fmask : Guard);
        }
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA integer clear %lux format=%lu samples=%lu first=%08lx expected=%08lx errors=%lu guard_errors=%lu\n",
                  Samples, Ps4MsaaIntegerProbeCases[c].Format, Checked, First, Ps4MsaaIntegerProbeCases[c].Expected, Errors, GuardErrors);
        Bad |= Checked != Width * Height * Samples || Errors || GuardErrors;

        Cmd.Op = PS4_3D_OP_DRAW;
        Cmd.Version |= PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER;
        Cmd.Topology = PS4_3D_TOPO_TRILIST;
        Cmd.VertexOrIndexCount = 3UL;
        Cmd.InstanceCount = 1UL;
        Cmd.CullMode = PS4_3D_CULL_NONE;
        Cmd.ViewportMaxDepth = 1.0f;
        Cmd.ColorWriteMask = 15UL;
        Cmd.RtvSampleMask = Target.Mask = 0x55UL;
        Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
        Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
        Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsMsaaIntegerDraw);
        Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
        Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
        Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET;
        if (!PS4_WDDM_3D_CMD_VALID_VERSION(&Cmd))
            return STATUS_INVALID_PARAMETER;

        for (i = 0; i < 2UL; ++i)
        {
            PS4_WDDM_3D_ADDRS CopyAddrs = {0};
            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                return Status;
            SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            if (i == 0UL)
                Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                               PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
            else
            {
                for (ULONG Word = 0; Word < SourceWords; ++Word)
                    CopyCpu[Word] = Guard;
                RtlZeroMemory(&Cmd, sizeof(Cmd));
                Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
                Cmd.Size = sizeof(Cmd);
                Cmd.Op = PS4_3D_OP_COPY_MSAA_RGBA8;
                Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
                Cmd.CopyFormat = Ps4MsaaIntegerProbeCases[c].Format;
                Cmd.CopyBpp = Samples;
                Cmd.SrcWidth = Cmd.DstWidth = Width;
                Cmd.SrcHeight = Cmd.DstHeight = Height;
                Cmd.SrcPitchBytes = Cmd.DstPitchBytes = PitchBytes;
                CopyAddrs.Src = Source;
                CopyAddrs.Dst = CopyMc;
                Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &CopyAddrs, FALSE, SlotCpu, SlotMc,
                                               PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
            }
            if (!NT_SUCCESS(Status))
                return Status;
            Status = Ps4Gfx3dRunIntegerProbeIbLocked(Gfx3d, Slot, IbMc, IbDwords, InFlight);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        Errors = GuardErrors = 0;
        for (i = 0; i < SourceWords; ++i)
        {
            const ULONG Value = ((const volatile ULONG *)CopyCpu)[i];
            if (i < Layout->Color.Bytes / sizeof(ULONG))
                Errors += Value != ((const volatile ULONG *)Pixels)[i];
            else
                GuardErrors += Value != Guard;
        }
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA integer copy %lux format=%lu errors=%lu guard_errors=%lu\n",
                  Samples, Ps4MsaaIntegerProbeCases[c].Format, Errors, GuardErrors);
        Bad |= Errors || GuardErrors;

        Binding.Width = Width;
        Binding.Height = Height;
        Binding.MipLevels = Binding.DepthOrArray = 1UL;
        Binding.PitchBytes = PitchBytes;
        Binding.Format = Ps4MsaaIntegerProbeCases[c].Format;
        Ps4WddmBuildSrvDesc(CopyMc, &Binding, Src);
        Ps4Gfx3dSetMsaaSrv(Ps4Gfx7MsaaLogSamples(Samples) << PS4_3D_SRV_MSAA_SHIFT, Src);
        Binding.PitchBytes = ReadbackPitch * 16UL;
        Binding.Format = c ? PS4_3D_FMT_R32G32B32A32_SINT : PS4_3D_FMT_R32G32B32A32_UINT;
        Ps4WddmBuildSrvDesc(ReadbackMc, &Binding, Dst);
        Errors = GuardErrors = 0;
        for (Sample = 0; Sample < Samples; ++Sample)
        {
            ULONG Expected = Sample & 1UL ? Ps4MsaaIntegerProbeCases[c].Expected : 0x352B1371UL;
            for (i = 0; i < ReadbackPitch * ReadbackRows * 4UL; ++i)
                Readback[i] = Guard;
            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                return Status;
            SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            Status = Ps4Gfx3dBuildResolveIb(Gfx3d, Src, Dst, Samples, Sample, NULL, 0ULL, SlotCpu,
                                           PS4_GFX3D_IB_SLOT_BYTES, SlotMc, &IbMc, &IbDwords);
            if (!NT_SUCCESS(Status))
                return Status;
            Status = Ps4Gfx3dRunIntegerProbeIbLocked(Gfx3d, Slot, IbMc, IbDwords, InFlight);
            if (!NT_SUCCESS(Status))
                return Status;
            for (i = 0; i < ReadbackPitch * ReadbackRows * 4UL; ++i)
            {
                ULONG Pixel = i / 4UL, Want = (Expected >> (8UL * (i % 4UL))) & 255UL;
                ULONG Got = ((const volatile ULONG *)Readback)[i];
                if (Pixel / ReadbackPitch < Height && Pixel % ReadbackPitch < Width)
                    Errors += Got != (c && (Want & 128UL) ? Want | 0xFFFFFF00UL : Want);
                else
                    GuardErrors += Got != Guard;
            }
        }
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA integer draw/load %lux format=%lu samples=%lu errors=%lu guard_errors=%lu\n",
                  Samples, Ps4MsaaIntegerProbeCases[c].Format, Width * Height * Samples, Errors, GuardErrors);
        Bad |= Errors || GuardErrors;
    }
    return Bad ? STATUS_DATA_ERROR : STATUS_SUCCESS;
}

NTSTATUS
Ps4Gfx3dProbeMsaaResolve(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestSrgb,
    _In_ BOOLEAN TestIntegerClear)
{
    static const ULONG Colors[][2] = {{0xFF257BD3UL, 0x3479DB15UL}, {0xC2278C61UL, 0x790598EFUL}};
    static const ULONG SrgbColors[][3] =
    {
        {0x200040FFUL, 0xE0FFC000UL, 0x80BC92BCUL},
        {0x10050A00UL, 0x50070C10UL, 0x30060B09UL},
        {0xFF0102FEUL, 0x00650712UL, 0x804805BBUL},
        {0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL},
        {0x40000000UL, 0x80000000UL, 0x60000000UL}
    };
    enum { Width = 17, Height = 9, SrcPitch = 256, DstPitch = 64, DstRows = 16,
           Tile = 14, SrcBytes = 2 * 1024 * 1024, SrcWords = SrcBytes / sizeof(ULONG),
           DstWords = DstPitch * DstRows, DstBytes = DstWords * sizeof(ULONG),
           MaxSamples = 8, SeenBytes = SrcWords / 8 };
    const ULONG Guard = 0xA1E7FA14UL;
    const ULONG ImagesCount = MaxSamples + 1UL + (TestSrgb ? 1UL : 0UL);
    PS4_GPU_ALLOC *Bo = &Gfx3d->ResolveProbeBo;
    PS4_3D_SRV_BINDING Binding = {0};
    PULONG SrcCpu, DstCpu;
    ULONGLONG SrcMc, DstMc, Fence;
    ULONG TileMode, AddrConfig, HdpConfig, DmifConfig, Macro[16], i, j, k;
    BOOLEAN InFlight = FALSE, BadPixels = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (TestSrgb && TestIntegerClear)
        return STATUS_INVALID_PARAMETER;
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;

    TileMode = Ps4RegRead32(Gfx3d->Gmc->MmioBase, Gfx3d->Gmc->MmioLength, 0x2644UL + Tile);
    AddrConfig = Ps4RegRead32(Gfx3d->Gmc->MmioBase, Gfx3d->Gmc->MmioLength, 0x263EUL);
    HdpConfig = Ps4RegRead32(Gfx3d->Gmc->MmioBase, Gfx3d->Gmc->MmioLength, 0x0BD2UL);
    DmifConfig = Ps4RegRead32(Gfx3d->Gmc->MmioBase, Gfx3d->Gmc->MmioLength, 0x0300UL);
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA resolve probe tile[%lu]=%08lx addr_config=%08lx hdp=%08lx dmif=%08lx expected=%08lx\n",
              (ULONG)Tile, TileMode, AddrConfig, HdpConfig, DmifConfig, Gfx3d->Gfx->Config.GbAddrConfig);
    for (i = 0; i < RTL_NUMBER_OF(Macro); ++i)
        Macro[i] = Ps4RegRead32(Gfx3d->Gmc->MmioBase, Gfx3d->Gmc->MmioLength, 0x2664UL + i);
    for (i = 0; i < RTL_NUMBER_OF(Macro); i += 4UL)
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA resolve probe macro[%lu..%lu]=%08lx/%08lx/%08lx/%08lx\n",
                  i, i + 3UL, Macro[i], Macro[i + 1UL], Macro[i + 2UL], Macro[i + 3UL]);
    if (TileMode != Gfx3d->Gfx->Config.TileModeArray[Tile] || (TileMode & 0x3CUL) != (4UL << 2) ||
        !Ps4Gfx7ResolveProbeAddressConfigValid(Gfx3d->Gfx->Config.GbAddrConfig, AddrConfig, HdpConfig, DmifConfig) ||
        RtlCompareMemory(Macro, Gfx3d->Gfx->Config.MacroTileModeArray, sizeof(Macro)) != sizeof(Macro))
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Bo->Size != 0ULL)
    {
        Status = STATUS_DEVICE_BUSY;
        goto Done;
    }
    Status = Ps4Gmc7GttAlloc(Gfx3d->Gmc, (TestIntegerClear ? 4ULL : 2ULL) * SrcBytes +
                            (ULONGLONG)ImagesCount * DstBytes + SeenBytes, FALSE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;

    SrcMc = (Bo->GpuMcAddr + SrcBytes - 1ULL) & ~(SrcBytes - 1ULL);
    DstMc = SrcMc + SrcBytes;
    SrcCpu = (PULONG)((PUCHAR)Bo->CpuVa + (SIZE_T)(SrcMc - Bo->GpuMcAddr));
    DstCpu = SrcCpu + SrcWords;
    Binding.Format = PS4_3D_FMT_R8G8B8A8_UNORM;
    Binding.Width = Width;
    Binding.Height = Height;
    Binding.MipLevels = Binding.DepthOrArray = 1;

    for (i = 0; i < RTL_NUMBER_OF(Colors); ++i)
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT IntegerLayout;
        ULONG Samples = i ? 8UL : 4UL;
        ULONG Src[8], Dst[8];
        ULONG UniformPasses = RTL_NUMBER_OF(Colors[0]);
        ULONG TagLimit = SrcWords;

        if (TestIntegerClear)
        {
            if (!Ps4Gfx7LiverpoolRgba8MsaaLayout(Width, Height, Samples, &IntegerLayout) ||
                IntegerLayout.Bytes > SrcBytes)
            {
                Status = STATUS_NOT_SUPPORTED;
                goto Release;
            }
            TagLimit = IntegerLayout.Color.Bytes / sizeof(ULONG);
        }
        Binding.PitchBytes = (TestIntegerClear ? IntegerLayout.Color.Pitch : SrcPitch) * sizeof(ULONG);
        Ps4WddmBuildSrvDesc(SrcMc, &Binding, Src);
        Src[3] = (Src[3] & 0xFFFUL) | (14UL << 28) | (Tile << 20) | (Ps4Gfx7MsaaLogSamples(Samples) << 16);
        Binding.PitchBytes = DstPitch * sizeof(ULONG);

        /* Uniform controls, then one image per sample of address-tagged backing, then resolve. */
        for (j = TestIntegerClear ? UniformPasses : 0UL;
             j < UniformPasses + Samples + (TestIntegerClear ? 0UL : TestSrgb ? 2UL : 1UL); ++j)
        {
            ULONG Slot, IbDwords, FirstBad, Failures;
            BOOLEAN Uniform = j < UniformPasses;
            BOOLEAN Srgb = j > UniformPasses + Samples;
            ULONG Sample = !Uniform && j < UniformPasses + Samples ? j - UniformPasses : MAXULONG;
            ULONG Target = Srgb ? MaxSamples + 1UL : Sample == MAXULONG ? 0UL : Sample + 1UL;
            volatile ULONG *Output = DstCpu + Target * DstWords;
            PUCHAR SlotCpu;
            ULONGLONG SlotMc, IbMc;
            ULONG Pixel = Uniform ? Colors[i][j] : 0UL;

            if (Uniform || j == UniformPasses)
                for (k = 0; k < SrcWords; ++k)
                    SrcCpu[k] = Uniform ? Pixel : 0xFF000000UL | k;
            if (Srgb)
            {
                const ULONG MsaaType = Src[3];
                for (k = 0; k < DstWords; ++k)
                {
                    ULONG s;
                    if (k / DstPitch >= Height || k % DstPitch >= Width)
                        continue;
                    for (s = 0; s < Samples; ++s)
                    {
                        ULONG Tag = DstCpu[(s + 1UL) * DstWords + k];
                        if ((Tag >> 24) != 255UL || (Tag & 0xFFFFFFUL) >= SrcWords)
                        {
                            Status = STATUS_DATA_ERROR;
                            goto Release;
                        }
                        SrcCpu[Tag & 0xFFFFFFUL] = SrgbColors[k % RTL_NUMBER_OF(SrgbColors)][(s + k) & 1UL];
                    }
                }
                Binding.Format = PS4_3D_FMT_R8G8B8A8_SRGB;
                Binding.PitchBytes = SrcPitch * sizeof(ULONG);
                Ps4WddmBuildSrvDesc(SrcMc, &Binding, Src);
                Src[3] = MsaaType;
                Binding.Format = PS4_3D_FMT_R8G8B8A8_UNORM;
                Binding.PitchBytes = DstPitch * sizeof(ULONG);
            }
            for (k = 0; k < DstWords; ++k)
                Output[k] = Guard;
            Ps4WddmBuildSrvDesc(DstMc + Target * DstBytes, &Binding, Dst);
            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                goto Release;
            SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            Status = Ps4Gfx3dBuildResolveIb(Gfx3d, Src, Dst, Samples, Sample, NULL, 0ULL, SlotCpu, PS4_GFX3D_IB_SLOT_BYTES,
                                           SlotMc, &IbMc, &IbDwords);
            if (!NT_SUCCESS(Status))
                goto Release;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
            if (!NT_SUCCESS(Status))
                goto Release;
            InFlight = TRUE;
            Gfx3d->SlotFence[Slot] = Fence;
            Gfx3d->SlotIsCompute[Slot] = FALSE;
            Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                goto Release;
            InFlight = FALSE;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            KeMemoryBarrier();
            if (Uniform)
            {
                Failures = Ps4Gfx7CheckResolvePixels(Output, DstPitch, DstRows, Width, Height, Pixel, Guard, &FirstBad);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA resolve %lux uniform=%08lx first=%08lx mismatches=%lu first_bad=%lu\n",
                          Samples, Pixel, Output[0], Failures, FirstBad);
                if (Failures)
                    BadPixels = TRUE;
            }
            else if (Srgb)
            {
                ULONG ColorErrors = 0, GuardErrors = 0;
                for (k = 0; k < DstWords; ++k)
                {
                    ULONG Actual = Output[k];
                    ULONG Expected = SrgbColors[k % RTL_NUMBER_OF(SrgbColors)][2];
                    if (k / DstPitch >= Height || k % DstPitch >= Width)
                    {
                        GuardErrors += Actual != Guard;
                        continue;
                    }
                    ColorErrors += !Ps4Gfx7ResolvePixelWithinByte(Actual, Expected);
                }
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA sRGB resolve %lux first=%08lx expected=%08lx pixel_errors=%lu guard_errors=%lu\n",
                          Samples, Output[0], SrgbColors[0][2], ColorErrors, GuardErrors);
                if (ColorErrors || GuardErrors)
                    BadPixels = TRUE;
            }
        }
        {
            PULONG Seen = DstCpu + ImagesCount * DstWords;
            const volatile ULONG *Images = DstCpu;
            ULONG Invalid = 0, Aliased = 0, BadAverage = 0, BadGuard = 0;
            RtlZeroMemory(Seen, SeenBytes);
            for (k = 0; k < DstWords; ++k)
            {
                ULONG Values[MaxSamples], s;
                BOOLEAN Active = k / DstPitch < Height && k % DstPitch < Width;
                for (s = 0; s < Samples; ++s)
                {
                    ULONG Value = Images[(s + 1UL) * DstWords + k];
                    ULONG Tag = Value & 0x00FFFFFFUL;
                    Values[s] = Value;
                    if (!Active)
                        BadGuard += Value != Guard;
                    else if ((Value >> 24) != 255UL || Tag >= TagLimit)
                        ++Invalid;
                    else
                    {
                        ULONG Bit = 1UL << (Tag % 32UL);
                        Aliased += (Seen[Tag / 32UL] & Bit) != 0UL;
                        Seen[Tag / 32UL] |= Bit;
                    }
                }
                if (TestIntegerClear)
                    continue;
                if (Active)
                    BadAverage += !Ps4Gfx7ResolveMatchesAverage(Images[k], Values, Samples);
                else
                    BadGuard += Images[k] != Guard;
            }
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA resolve %lux tagged=%lu invalid=%lu aliases=%lu average_errors=%lu guard_errors=%lu\n",
                      Samples, Samples * Width * Height, Invalid, Aliased, BadAverage, BadGuard);
            if (Invalid || Aliased || BadAverage || BadGuard)
                BadPixels = TRUE;
            else if (TestIntegerClear)
            {
                Status = Ps4Gfx3dQualifyMsaaIntegerLocked(Gfx3d, &IntegerLayout, Width, Height, Samples,
                    SrcMc, SrcCpu, SrcWords, Seen, SrcMc + 2ULL * SrcBytes, SrcCpu + 2UL * SrcWords,
                    DstMc, DstCpu, DstPitch, DstRows, &InFlight);
                if (Status == STATUS_DATA_ERROR)
                    BadPixels = TRUE;
                else if (!NT_SUCCESS(Status))
                    goto Release;
            }
        }
    }
    if (BadPixels)
        Status = STATUS_DATA_ERROR;
Release:
    if (!InFlight)
    {
        Ps4Gmc7GttFree(Gfx3d->Gmc, Bo);
        if (Bo->Size != 0)
            Status = STATUS_DEVICE_NOT_READY;
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

/* Reads raw texels: A8 and BGRA8 through the UNORM view of their storage, integers through
 * their own view into 32-bit channels. */
static const struct
{
    ULONG Format, ReadFormat;
} Ps4MsaaFormatProbeCases[] = {
    {PS4_3D_FMT_A8_UNORM, PS4_3D_FMT_R8_UNORM},
    {PS4_3D_FMT_B8G8R8A8_SRGB, PS4_3D_FMT_R8G8B8A8_UNORM},
    {PS4_3D_FMT_R8_SNORM, PS4_3D_FMT_R8_SNORM},
    {PS4_3D_FMT_R8G8_SNORM, PS4_3D_FMT_R8G8_SNORM},
    {PS4_3D_FMT_R8G8B8A8_SNORM, PS4_3D_FMT_R8G8B8A8_SNORM},
    {PS4_3D_FMT_R16_SNORM, PS4_3D_FMT_R16_SNORM},
    {PS4_3D_FMT_R16G16_SNORM, PS4_3D_FMT_R16G16_SNORM},
    {PS4_3D_FMT_R16G16B16A16_SNORM, PS4_3D_FMT_R16G16B16A16_SNORM},
    {PS4_3D_FMT_R8_UINT, PS4_3D_FMT_R8_UINT}, {PS4_3D_FMT_R8_SINT, PS4_3D_FMT_R8_SINT},
    {PS4_3D_FMT_R8G8_UINT, PS4_3D_FMT_R8G8_UINT}, {PS4_3D_FMT_R8G8_SINT, PS4_3D_FMT_R8G8_SINT},
    {PS4_3D_FMT_R16_UINT, PS4_3D_FMT_R16_UINT}, {PS4_3D_FMT_R16_SINT, PS4_3D_FMT_R16_SINT},
    {PS4_3D_FMT_R16G16_UINT, PS4_3D_FMT_R16G16_UINT}, {PS4_3D_FMT_R16G16_SINT, PS4_3D_FMT_R16G16_SINT},
    {PS4_3D_FMT_R16G16B16A16_UINT, PS4_3D_FMT_R16G16B16A16_UINT},
    {PS4_3D_FMT_R16G16B16A16_SINT, PS4_3D_FMT_R16G16B16A16_SINT},
    {PS4_3D_FMT_R10G10B10A2_UINT, PS4_3D_FMT_R10G10B10A2_UINT},
    {PS4_3D_FMT_R32_UINT, PS4_3D_FMT_R32_UINT}, {PS4_3D_FMT_R32_SINT, PS4_3D_FMT_R32_SINT},
    {PS4_3D_FMT_R32G32_UINT, PS4_3D_FMT_R32G32_UINT}, {PS4_3D_FMT_R32G32_SINT, PS4_3D_FMT_R32G32_SINT},
    {PS4_3D_FMT_R32G32B32A32_UINT, PS4_3D_FMT_R32G32B32A32_UINT},
    {PS4_3D_FMT_R32G32B32A32_SINT, PS4_3D_FMT_R32G32B32A32_SINT},
};

static NTSTATUS
Ps4Gfx3dRunMsaaFormatProbeLocked(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_opt_ const PS4_WDDM_3D_CMD *Cmd,
    _In_opt_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_reads_opt_(8) const ULONG *Src,
    _In_reads_opt_(8) const ULONG *Dst,
    _In_ ULONG Samples,
    _In_ ULONG Sample,
    _Inout_ PBOOLEAN InFlight)
{
    ULONG Slot, IbDwords;
    ULONGLONG SlotMc, IbMc;
    PUCHAR SlotCpu;
    NTSTATUS Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);

    if (!NT_SUCCESS(Status))
        return Status;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    if (Cmd != NULL)
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, Cmd, Addrs, Cmd->Op == PS4_3D_OP_CLEAR_RTV || Cmd->Op == PS4_3D_OP_DRAW,
                                       SlotCpu, SlotMc, PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
    else
        Status = Ps4Gfx3dBuildResolveIb(Gfx3d, Src, Dst, Samples, Sample, NULL, 0ULL, SlotCpu,
                                       PS4_GFX3D_IB_SLOT_BYTES, SlotMc, &IbMc, &IbDwords);
    if (!NT_SUCCESS(Status))
        return Status;
    return Ps4Gfx3dRunIntegerProbeIbLocked(Gfx3d, Slot, IbMc, IbDwords, InFlight);
}

/* Compares one linear image: the texels of the target, and nothing written around them. */
static ULONG
Ps4Gfx3dCheckMsaaFormatImage(
    _In_ const volatile UCHAR *Image,
    _In_ ULONG ImageBytes,
    _In_ ULONG PitchBytes,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Format,
    _In_ ULONG Stage,
    _In_ UCHAR Guard,
    _Out_ PULONG FirstBad)
{
    BOOLEAN Signed;
    const ULONG Bits = Ps4WddmIntegerFormatBits(Format, &Signed);
    const ULONG Bpp = Bits ? 16UL : Ps4WddmMsaaColorBpp(Format);
    const ULONG ChannelBytes = Bits ? 4UL : Ps4Gfx7MsaaProbeChannelBytes(Format);
    ULONG i, Errors = 0UL;

    *FirstBad = MAXULONG;
    for (i = 0; i < ImageBytes; i += ChannelBytes)
    {
        ULONG X = i % PitchBytes, Got = 0UL, k;
        BOOLEAN Bad = FALSE;

        for (k = 0; k < ChannelBytes; ++k)
            Got |= (ULONG)Image[i + k] << (8UL * k);
        if (i / PitchBytes < Height && X < Width * Bpp)
            Bad = !Ps4Gfx7MsaaProbeChannelMatches(Format, Stage, X % Bpp / ChannelBytes, Got);
        else
            for (k = 0; k < ChannelBytes; ++k)
                Bad |= ((Got >> (8UL * k)) & 255UL) != Guard;
        if (Bad && !Errors++)
            *FirstBad = i;
    }
    return Errors;
}

/* Every color format that no other probe covers: clear, masked draw, copy, a load of each
 * sample and the resolve, all with the records that applications use. */
NTSTATUS
Ps4Gfx3dProbeMsaaFormats(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    enum { Width = 17, Height = 9, Rows = 16, Tile = 14, Reserve = PS4_GFX7_MSAA_BASE_ALIGN,
           ReadbackBytes = 1024 * Rows };
    const UCHAR Guard = 0xA5;
    PS4_GPU_ALLOC *Bo = &Gfx3d->ResolveProbeBo;
    const ULONG *Macro;
    PUCHAR Source, Copy, Readback;
    ULONGLONG SourceMc, CopyMc, ReadbackMc;
    ULONG Samples, c;
    BOOLEAN InFlight = FALSE, Bad = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    Macro = Gfx3d->Gfx->Config.MacroTileModeArray;
    if (Macro[0] != PS4_GFX7_MSAA_FMASK4_MACRO || Macro[2] != PS4_GFX7_MSAA_FMASK8_MACRO ||
        Macro[3] != PS4_GFX7_MSAA_COLOR_MACRO || Macro[4] != PS4_GFX7_MSAA_COLOR64_MACRO ||
        Macro[5] != PS4_GFX7_MSAA_COLOR128_MACRO || (Gfx3d->Gfx->Config.TileModeArray[Tile] & 0x3CUL) != (4UL << 2))
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Bo->Size != 0ULL)
    {
        Status = STATUS_DEVICE_BUSY;
        goto DoneFormats;
    }
    /* Source, a hole, copy, readback: the records reserve the alignment of each surface too. */
    Status = Ps4Gmc7GttAlloc(Gfx3d->Gmc, 5ULL * Reserve + ReadbackBytes, FALSE, Bo);
    if (!NT_SUCCESS(Status))
        goto DoneFormats;
    SourceMc = (Bo->GpuMcAddr + Reserve - 1ULL) & ~(Reserve - 1ULL);
    CopyMc = SourceMc + 2ULL * Reserve;
    ReadbackMc = CopyMc + 2ULL * Reserve;
    Source = (PUCHAR)Bo->CpuVa + (SIZE_T)(SourceMc - Bo->GpuMcAddr);
    Copy = Source + 2UL * Reserve;
    Readback = Copy + 2UL * Reserve;

    for (Samples = 4UL; Samples <= 8UL; Samples *= 2UL)
    for (c = 0; c < RTL_NUMBER_OF(Ps4MsaaFormatProbeCases); ++c)
    {
        const ULONG Format = Ps4MsaaFormatProbeCases[c].Format;
        const ULONG Bpp = Ps4WddmMsaaColorBpp(Format);
        BOOLEAN Signed;
        const ULONG Bits = Ps4WddmIntegerFormatBits(Format, &Signed);
        const ULONG ReadBpp = Bits ? 16UL : Bpp;
        const ULONG ReadPitch = max(256UL, 64UL * ReadBpp);
        const ULONG Fmask = Samples == 4UL ? 0xE4E4E4E4UL : 0x76543210UL;
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
        PS4_GFX7_MSAA_DRAW_PROBE Target;
        PS4_WDDM_3D_CMD Cmd = {0};
        PS4_WDDM_3D_ADDRS Addrs = {0};
        PS4_3D_SRV_BINDING Binding = {0};
        ULONG Src[8], Dst[8], i, Sample, FirstBad, ReadErrors = 0UL, FirstSample = MAXULONG, FirstByte = MAXULONG;
        ULONG MetadataErrors = 0UL, CopyErrors = 0UL, ResolveErrors = 0UL;

        if (Samples == 8UL && Bpp == 16UL)
            continue; /* The hardware layout ends at 4 samples. */
        if (!Ps4Gfx7LiverpoolColorMsaaLayout(Width, Height, Samples, Bpp, &Layout) || Layout.Bytes > Reserve)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto ReleaseFormats;
        }
        for (i = 0; i < Reserve / sizeof(ULONG); ++i)
        {
            ULONG Byte = i * sizeof(ULONG);
            ((volatile ULONG *)Source)[i] = Byte >= Layout.FmaskOffset && Byte < Layout.FmaskOffset + Layout.Fmask.Bytes ?
                                            Fmask : 0x01010101UL * Guard;
            ((volatile ULONG *)Copy)[i] = 0x01010101UL * Guard;
        }

        Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
        Cmd.Size = sizeof(Cmd);
        Cmd.Op = PS4_3D_OP_CLEAR_RTV;
        Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
        Cmd.RtvFormat = Format;
        Cmd.RtvWidth = Width;
        Cmd.RtvHeight = Height;
        Cmd.RtvPitchBytes = Layout.Color.Pitch * Bpp;
        Cmd.RtvSampleCount = Samples;
        RtlCopyMemory(Cmd.ClearColor, Ps4Gfx7MsaaProbeClearColor(Format), sizeof(Cmd.ClearColor));
        if (!Ps4Gfx3dPlaceMsaaColor(&Cmd, &Layout, SourceMc, &Addrs.Rtv, &Target) || Addrs.Rtv != SourceMc)
        {
            Status = STATUS_INVALID_ADDRESS;
            goto ReleaseFormats;
        }
        Addrs.ProbeMsaa = &Target;
        Addrs.ProbeMsaaIntegerClear = TRUE;
        Status = Ps4Gfx3dRunMsaaFormatProbeLocked(Gfx3d, &Cmd, &Addrs, NULL, NULL, 0UL, 0UL, &InFlight);
        if (!NT_SUCCESS(Status))
            goto ReleaseFormats;

        /* Only the even samples take the draw. */
        Cmd.Op = PS4_3D_OP_DRAW;
        Cmd.Topology = PS4_3D_TOPO_TRILIST;
        Cmd.VertexOrIndexCount = 3UL;
        Cmd.InstanceCount = 1UL;
        Cmd.CullMode = PS4_3D_CULL_NONE;
        Cmd.ViewportMaxDepth = 1.0f;
        Cmd.ColorWriteMask = 15UL;
        Cmd.RtvSampleMask = Target.Mask = 0x55UL;
        Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
        Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
        Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
        Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
        if (Ps4WddmNarrowIntegerExport(Format) != 0UL)
        {
            Cmd.Version |= PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER;
            Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsMsaaIntegerDraw);
            Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET;
        }
        else
        {
            Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
            Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
        }
        Status = Ps4Gfx3dRunMsaaFormatProbeLocked(Gfx3d, &Cmd, &Addrs, NULL, NULL, 0UL, 0UL, &InFlight);
        if (!NT_SUCCESS(Status))
            goto ReleaseFormats;

        RtlZeroMemory(&Cmd, sizeof(Cmd));
        RtlZeroMemory(&Addrs, sizeof(Addrs));
        Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
        Cmd.Size = sizeof(Cmd);
        Cmd.Op = PS4_3D_OP_COPY_MSAA_RGBA8;
        Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
        Cmd.CopyFormat = Format;
        Cmd.CopyBpp = Samples;
        Cmd.SrcWidth = Cmd.DstWidth = Width;
        Cmd.SrcHeight = Cmd.DstHeight = Height;
        Cmd.SrcPitchBytes = Cmd.DstPitchBytes = Layout.Color.Pitch * Bpp;
        Addrs.Src = SourceMc;
        Addrs.Dst = CopyMc;
        Status = Ps4Gfx3dRunMsaaFormatProbeLocked(Gfx3d, &Cmd, &Addrs, NULL, NULL, 0UL, 0UL, &InFlight);
        if (!NT_SUCCESS(Status))
            goto ReleaseFormats;
        for (i = 0; i < Reserve / sizeof(ULONG); ++i)
        {
            ULONG Byte = i * sizeof(ULONG), Value = ((const volatile ULONG *)Source)[i];
            BOOLEAN Color = Byte < Layout.Color.Bytes;

            CopyErrors += ((const volatile ULONG *)Copy)[i] != (Color ? Value : 0x01010101UL * Guard);
            MetadataErrors += !Color && Value != (Byte >= Layout.FmaskOffset &&
                              Byte < Layout.FmaskOffset + Layout.Fmask.Bytes ? Fmask : 0x01010101UL * Guard);
        }

        Binding.Format = Ps4MsaaFormatProbeCases[c].ReadFormat;
        Binding.Width = Width;
        Binding.Height = Height;
        Binding.DepthOrArray = Binding.MipLevels = 1UL;
        Binding.PitchBytes = Cmd.SrcPitchBytes;
        Ps4WddmBuildSrvDesc(CopyMc, &Binding, Src);
        Ps4Gfx3dSetMsaaSrv(Ps4Gfx7MsaaLogSamples(Samples) << PS4_3D_SRV_MSAA_SHIFT, Src);
        if (Bits)
            Binding.Format = Signed ? PS4_3D_FMT_R32G32B32A32_SINT : PS4_3D_FMT_R32G32B32A32_UINT;
        Binding.PitchBytes = ReadPitch;
        Ps4WddmBuildSrvDesc(ReadbackMc, &Binding, Dst);
        for (Sample = 0; Sample <= Samples; ++Sample)
        {
            const BOOLEAN Resolve = Sample == Samples;
            ULONG Errors;

            if (Resolve && !Ps4WddmMsaaResolveBpp(Format))
                break;
            for (i = 0; i < ReadbackBytes; ++i)
                Readback[i] = Guard;
            if (Resolve)
            {
                Cmd.Op = PS4_3D_OP_RESOLVE_RGBA8;
                Cmd.DstPitchBytes = ReadPitch;
                Addrs.Dst = ReadbackMc;
                Status = Ps4Gfx3dRunMsaaFormatProbeLocked(Gfx3d, &Cmd, &Addrs, NULL, NULL, 0UL, 0UL, &InFlight);
            }
            else
                Status = Ps4Gfx3dRunMsaaFormatProbeLocked(Gfx3d, NULL, NULL, Src, Dst, Samples, Sample, &InFlight);
            if (!NT_SUCCESS(Status))
                goto ReleaseFormats;
            Errors = Ps4Gfx3dCheckMsaaFormatImage(Readback, ReadbackBytes, ReadPitch, Width, Height, Format,
                Resolve ? PS4_GFX7_MSAA_PROBE_RESOLVED : Sample & 1UL ? PS4_GFX7_MSAA_PROBE_CLEARED :
                PS4_GFX7_MSAA_PROBE_DRAWN, Guard, &FirstBad);
            if (Errors)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA format %lu %lux sample=%lu bad byte %lu: %02x%02x%02x%02x (last to first)\n",
                          Format, Samples, Sample, FirstBad, Readback[(FirstBad & ~3UL) + 3UL],
                          Readback[(FirstBad & ~3UL) + 2UL], Readback[(FirstBad & ~3UL) + 1UL], Readback[FirstBad & ~3UL]);
            if (Resolve)
                ResolveErrors = Errors;
            else
            {
                if (Errors && !ReadErrors)
                {
                    FirstSample = Sample;
                    FirstByte = FirstBad;
                }
                ReadErrors += Errors;
            }
        }
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA format %lu %lux bpp=%lu load_errors=%lu first=%ld/%ld copy_errors=%lu metadata_errors=%lu resolve_errors=%lu\n",
                  Format, Samples, Bpp, ReadErrors, (LONG)FirstSample, (LONG)FirstByte, CopyErrors, MetadataErrors, ResolveErrors);
        Bad |= ReadErrors || CopyErrors || MetadataErrors || ResolveErrors;
    }
    Status = Bad ? STATUS_DATA_ERROR : STATUS_SUCCESS;
ReleaseFormats:
    if (!InFlight)
    {
        Ps4Gmc7GttFree(Gfx3d->Gmc, Bo);
        if (Bo->Size != 0)
            Status = STATUS_DEVICE_NOT_READY;
    }
DoneFormats:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

static ULONG
Ps4Gfx3dMsaaArrayTag(ULONG X, ULONG Y, ULONG Layer, ULONG Sample)
{
    return X | (Y << 8) | ((1UL + 8UL * Layer + Sample) << 16) | 0xFF000000UL;
}

NTSTATUS
Ps4Gfx3dProbeMsaaArray(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestFmask,
    _In_ BOOLEAN TestRtv)
{
    enum { Width = 137, Height = 65, Layers = 5, First = 2, Count = 2,
           DstPitch = 192, DstRows = 72, DstWords = DstPitch * DstRows,
           DstBytes = DstWords * sizeof(ULONG),
           /* Mesa GFX7 eight-pipe CMASK padding for this probe's fixed dimensions. */
           CmaskWidth = 512, CmaskHeight = 256,
           CmaskSliceBytes = CmaskWidth * CmaskHeight / 128,
           CmaskSliceTileMax = CmaskWidth * CmaskHeight / (128 * 128) - 1 };
    const ULONG Guard = 0xA1E7FA14UL;
    const ULONG AddrConfig = 0x12011003UL;
    const ULONG Tile14 = (1UL << 25) | (1UL << 22) | (12UL << 6) | (4UL << 2);
    PS4_GPU_ALLOC *Bo = &Gfx3d->ResolveProbeBo;
    PS4_GFX7_MSAA_PROBE_VIEW View = {Width, Height, 8UL, Layers, First, Count, TestFmask || TestRtv};
    PS4_GFX7_MSAA_PROBE_LAYOUT MaxLayout;
    PS4_GFX7_MSAA_PROBE_RELOCATION Reloc;
    PS4_3D_SRV_BINDING Binding = {0};
    volatile UCHAR *Mmio;
    PUCHAR SrcCpu;
    volatile ULONG *Output;
    ULONGLONG SrcMc, Fence;
    ULONG MmioSize, Samples, Layer, Sample, X, Y, Dst[8], OutputOffset, CmaskOffset = 0;
    BOOLEAN InFlight = FALSE, Bad = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    if (TestFmask && TestRtv)
        return STATUS_INVALID_PARAMETER;
    if (TestRtv)
    {
        View.First = First - 1;
        View.Count = Count + 1;
    }
    Mmio = Gfx3d->Gmc->MmioBase;
    MmioSize = Gfx3d->Gmc->MmioLength;
    if (Gfx3d->Gfx->Config.GbAddrConfig != AddrConfig ||
        !Ps4Gfx7ResolveProbeAddressConfigValid(AddrConfig, Ps4RegRead32(Mmio, MmioSize, 0x263EUL),
            Ps4RegRead32(Mmio, MmioSize, 0x0BD2UL), Ps4RegRead32(Mmio, MmioSize, 0x0300UL)) ||
        Ps4RegRead32(Mmio, MmioSize, 0x2644UL + 14UL) != Tile14 ||
        Ps4RegRead32(Mmio, MmioSize, 0x2664UL + 3UL) != PS4_GFX7_MSAA_COLOR_MACRO ||
        !Ps4Gfx7ProbeMsaaLayout(&View, &MaxLayout))
        return STATUS_NOT_SUPPORTED;
    if (View.HasFmask && (Ps4RegRead32(Mmio, MmioSize, 0x2664UL) != PS4_GFX7_MSAA_FMASK4_MACRO ||
                      Ps4RegRead32(Mmio, MmioSize, 0x2664UL + 2UL) != PS4_GFX7_MSAA_FMASK8_MACRO))
        return STATUS_NOT_SUPPORTED;
    OutputOffset = MaxLayout.Bytes;
    if (TestRtv)
    {
        CmaskOffset = (OutputOffset + PS4_GFX7_MSAA_META_ALIGN - 1UL) & ~(PS4_GFX7_MSAA_META_ALIGN - 1UL);
        OutputOffset = CmaskOffset + PS4_GFX7_MSAA_META_ALIGN;
    }

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Bo->Size)
    {
        Status = STATUS_DEVICE_BUSY;
        goto Done;
    }
    Status = Ps4Gmc7GttAlloc(Gfx3d->Gmc, (ULONGLONG)OutputOffset + DstBytes +
                            PS4_GFX7_MSAA_BASE_ALIGN - 1UL, FALSE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;
    if (!Ps4Gfx7PlaceMsaa(Bo->GpuMcAddr, Bo->Size, OutputOffset + DstBytes, &SrcMc))
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Release;
    }
    SrcCpu = (PUCHAR)Bo->CpuVa + (SIZE_T)(SrcMc - Bo->GpuMcAddr);
    Output = (volatile ULONG *)(SrcCpu + OutputOffset);

    Binding.Format = PS4_3D_FMT_R8G8B8A8_UNORM;
    Binding.Width = Width;
    Binding.Height = Height;
    Binding.PitchBytes = DstPitch * sizeof(ULONG);
    Binding.DepthOrArray = Binding.MipLevels = 1UL;
    Ps4WddmBuildSrvDesc(SrcMc + OutputOffset, &Binding, Dst);
    for (Samples = 4; Samples <= 8; Samples *= 2)
    {
        View.Samples = Samples;
        if (!Ps4Gfx7RelocateProbeMsaaView(&View, Bo->GpuMcAddr, Bo->Size, 0, &Reloc) ||
            Reloc.ColorBase != SrcMc || Reloc.Layout.Bytes > MaxLayout.Bytes)
        {
            Status = STATUS_INVALID_ADDRESS;
            goto Release;
        }
        RtlFillMemory(SrcCpu, MaxLayout.Bytes, 0xCD);
        for (Layer = 0; Layer < Layers; ++Layer)
        for (Sample = 0; Sample < Samples; ++Sample)
        for (Y = 0; Y < Height; ++Y)
        for (X = 0; X < Width; ++X)
        {
            ULONGLONG Offset;
            if (!Ps4Gfx7ProbeMsaaArrayOffset(&Reloc.Layout.Color, Samples, FALSE, Layers, Layer, X, Y, Sample, &Offset))
            {
                Status = STATUS_INVALID_ADDRESS;
                goto Release;
            }
            *(PULONG)(SrcCpu + (SIZE_T)Offset) = Ps4Gfx3dMsaaArrayTag(X, Y, Layer, Sample);
        }

        if (View.HasFmask)
        {
            PUCHAR FmaskCpu = SrcCpu + Reloc.Layout.FmaskOffset;
            RtlZeroMemory(FmaskCpu, Layers * Reloc.Layout.Fmask.Bytes);
            for (Layer = 0; Layer < Layers; ++Layer)
            {
                ULONG Identity = Ps4Gfx7ProbeFmaskWord(Samples, 0);
                ULONG Rotated = Ps4Gfx7ProbeFmaskWord(Samples, 1UL + Layer % (Samples - 1UL));
                for (Y = 0; Y < Height; ++Y)
                for (X = 0; X < Width; ++X)
                {
                    ULONGLONG Offset;
                    ULONG Word = !TestFmask || X < Width / 2 ? Identity : Rotated;
                    if (!Ps4Gfx7ProbeMsaaArrayOffset(&Reloc.Layout.Fmask, Samples, TRUE, Layers, Layer, X, Y, 0, &Offset))
                    {
                        Status = STATUS_INVALID_ADDRESS;
                        goto Release;
                    }
                    if (Samples == 4)
                        FmaskCpu[(SIZE_T)Offset] = (UCHAR)Word;
                    else
                        *(PULONG)(FmaskCpu + (SIZE_T)Offset) = Word;
                }
            }
        }
        if (TestRtv)
        {
            PS4_GFX7_MSAA_DRAW_PROBE Target = {0};
            PS4_WDDM_3D_CMD Cmd = {0};
            PS4_WDDM_3D_ADDRS Addrs = {0};
            ULONG Slot, IbDwords;
            ULONGLONG IbMc;

            RtlFillMemory(SrcCpu + CmaskOffset, Layers * CmaskSliceBytes, 0xFF);
            Target.Samples = Samples;
            Target.FirstSlice = First;
            Target.Fmask = SrcMc + Reloc.Layout.FmaskOffset;
            Target.Cmask = SrcMc + CmaskOffset;
            Target.CmaskSliceTileMax = CmaskSliceTileMax;
            Target.ColorRows = Reloc.Layout.Color.Rows;
            Target.FmaskPitch = Reloc.Layout.Fmask.Pitch;
            Target.FmaskRows = Reloc.Layout.Fmask.Rows;
            Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
            Cmd.Op = PS4_3D_OP_CLEAR_RTV;
            Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
            Cmd.Size = sizeof(Cmd);
            Cmd.RtvFormat = Binding.Format;
            Cmd.RtvWidth = Width;
            Cmd.RtvHeight = Height;
            Cmd.RtvPitchBytes = Reloc.Layout.Color.Pitch * sizeof(ULONG);
            Cmd.RtvSampleCount = Samples;
            Cmd.ClearColor[0] = Cmd.ClearColor[3] = 1.0f;
            Addrs.Rtv = SrcMc;
            Addrs.ProbeMsaa = &Target;
            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                goto Release;
            Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE,
                (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES, PS4_GFX3D_IB_SLOT_BYTES,
                Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
            if (!NT_SUCCESS(Status))
                goto Release;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
            if (!NT_SUCCESS(Status))
                goto Release;
            InFlight = TRUE;
            Gfx3d->SlotFence[Slot] = Fence;
            Gfx3d->SlotIsCompute[Slot] = FALSE;
            Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                goto Release;
            InFlight = FALSE;
        }
        for (Layer = 0; Layer < View.Count; ++Layer)
        for (Sample = 0; Sample < Samples; ++Sample)
        {
            ULONG Slot, IbDwords, Absolute, I, Mismatches = 0, FirstBad = MAXULONG, Expected = 0, Actual = 0;
            ULONG IdentityErrors = 0, RemapErrors = 0, GuardErrors = 0;
            ULONGLONG SlotMc, IbMc;
            PUCHAR SlotCpu;

            if (!Ps4Gfx7ProbeMsaaLoadInBounds(&View, 0, 0, Layer, Sample, &Absolute))
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Release;
            }
            for (I = 0; I < DstWords; ++I)
                Output[I] = Guard;
            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                goto Release;
            SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            Status = Ps4Gfx3dBuildMsaaReadIb(Gfx3d, Reloc.Color, Dst, Samples, Sample, Layer,
                                            TestFmask ? Reloc.Fmask : NULL, 0ULL,
                                            SlotCpu, PS4_GFX3D_IB_SLOT_BYTES, SlotMc, &IbMc, &IbDwords);
            if (!NT_SUCCESS(Status))
                goto Release;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
            if (!NT_SUCCESS(Status))
                goto Release;
            InFlight = TRUE;
            Gfx3d->SlotFence[Slot] = Fence;
            Gfx3d->SlotIsCompute[Slot] = FALSE;
            Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                goto Release;
            InFlight = FALSE;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            KeMemoryBarrier();

            for (I = 0; I < DstWords; ++I)
            {
                ULONG Value, Want, Physical = Sample;
                BOOLEAN Active, Remapped;
                X = I % DstPitch;
                Y = I / DstPitch;
                Active = X < Width && Y < Height;
                Remapped = TestFmask && X >= Width / 2;
                if (Remapped)
                    Physical = (Sample + 1UL + Absolute % (Samples - 1UL)) % Samples;
                Want = !Active ? Guard : TestRtv && Absolute == First ? 0xFF0000FFUL :
                       Ps4Gfx3dMsaaArrayTag(X, Y, Absolute, Physical);
                Value = Output[I];
                if (Value != Want)
                {
                    if (!Active) ++GuardErrors;
                    else if (Remapped) ++RemapErrors;
                    else ++IdentityErrors;
                    if (++Mismatches == 1)
                    {
                        FirstBad = I;
                        Expected = Want;
                        Actual = Value;
                    }
                }
            }
            if (TestFmask)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA array FMASK %lux relative=%lu absolute=%lu logical=%lu identity_errors=%lu remap_errors=%lu guard_errors=%lu first_bad=%lu expected=%08lx got=%08lx\n",
                          Samples, Layer, Absolute, Sample, IdentityErrors, RemapErrors, GuardErrors, FirstBad, Expected, Actual);
            else if (TestRtv)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA array RTV %lux absolute=%lu sample=%lu mismatches=%lu first_bad=%lu expected=%08lx got=%08lx\n",
                          Samples, Absolute, Sample, Mismatches, FirstBad, Expected, Actual);
            else
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA array %lux relative=%lu absolute=%lu sample=%lu mismatches=%lu first_bad=%lu expected=%08lx got=%08lx\n",
                          Samples, Layer, Absolute, Sample, Mismatches, FirstBad, Expected, Actual);
            Bad |= Mismatches != 0;
        }
    }
    if (Bad)
        Status = STATUS_DATA_ERROR;
Release:
    if (!InFlight)
    {
        Ps4Gmc7GttFree(Gfx3d->Gmc, Bo);
        if (Bo->Size != 0)
            Status = STATUS_DEVICE_NOT_READY;
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeMsaaRaster(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestFmask,
    _In_ BOOLEAN TestDepth,
    _In_ BOOLEAN TestSrgb)
{
    enum { Width = 137, Height = 65, DstPitch = 192, DstRows = 72, Tile = 14,
           ZReserve = 2 * 1024 * 1024, StencilReserve = 512 * 1024,
           DstWords = DstPitch * DstRows, DstBytes = DstWords * sizeof(ULONG) };
    static const ULONG Srgb8[9] = {0UL, 99UL, 137UL, 165UL, 188UL, 207UL, 225UL, 240UL, 255UL};
    const ULONG Guard = 0xA1E7FA14UL;
    const ULONG CopyRect[] = {3UL, 5UL, 133UL, 64UL};
    const ULONG ClearPixel = 0xFFFF00FFUL;
    PS4_GPU_ALLOC *Bo = &Gfx3d->ResolveProbeBo;
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    PS4_GFX7_MSAA_DRAW_PROBE Probe = {0};
    PS4_3D_SRV_BINDING Binding = {0};
    PS4_GFX7_MSAA_COLOR_LAYOUT Layouts[2];
    const ULONG *Macro;
    PS4_GFX7_MSAA_DEPTH Depth;
    PULONG ColorCpu, CopyCpu, FmaskCpu, CmaskCpu, Output, ZCpu = NULL, StencilCpu = NULL;
    ULONGLONG DstMc, CopyMc, ZMc;
    ULONG Samples, LayoutReserve, CopyReserve;
    BOOLEAN InFlight = FALSE, Bad = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    if (TestSrgb && (TestFmask || TestDepth))
        return STATUS_INVALID_PARAMETER;
    Macro = Gfx3d->Gfx->Config.MacroTileModeArray;
    if (Macro[0] != PS4_GFX7_MSAA_FMASK4_MACRO || Macro[2] != PS4_GFX7_MSAA_FMASK8_MACRO ||
        Macro[3] != PS4_GFX7_MSAA_COLOR_MACRO || Macro[4] != PS4_GFX7_MSAA_COLOR64_MACRO ||
        Macro[5] != PS4_GFX7_MSAA_COLOR128_MACRO ||
        !Ps4Gfx7LiverpoolRgba8MsaaLayout(Width, Height, 4UL, &Layouts[0]) ||
        !Ps4Gfx7LiverpoolRgba8MsaaLayout(Width, Height, 8UL, &Layouts[1]))
        return STATUS_NOT_SUPPORTED;
    LayoutReserve = max(Layouts[0].Bytes, Layouts[1].Bytes);
    if (TestSrgb)
        LayoutReserve = max(Layouts[0].AllocationBytes, Layouts[1].AllocationBytes);
    LayoutReserve = (LayoutReserve + PS4_GFX7_MSAA_BASE_ALIGN - 1UL) & ~(PS4_GFX7_MSAA_BASE_ALIGN - 1UL);
    CopyReserve = TestSrgb ? LayoutReserve : PS4_GFX7_MSAA_BASE_ALIGN;
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Bo->Size != 0ULL)
    {
        Status = STATUS_DEVICE_BUSY;
        goto DoneRaster;
    }
    Status = Ps4Gmc7GttAlloc(Gfx3d->Gmc, (ULONGLONG)LayoutReserve + PS4_GFX7_MSAA_BASE_ALIGN - 1UL +
                            CopyReserve + DstBytes + (TestDepth ? ZReserve + StencilReserve : 0UL), FALSE, Bo);
    if (!NT_SUCCESS(Status))
        goto DoneRaster;

    if (!Ps4Gfx7PlaceRgba8Msaa(Bo->GpuMcAddr, Bo->Size, &Layouts[0], &Addrs.Rtv) ||
        !Ps4Gfx7PlaceRgba8Msaa(Bo->GpuMcAddr, Bo->Size, &Layouts[1], &Addrs.Rtv))
    {
        Status = STATUS_INVALID_ADDRESS;
        goto ReleaseRaster;
    }
    CopyMc = Addrs.Rtv + LayoutReserve;
    ZMc = CopyMc + CopyReserve;
    DstMc = ZMc + (TestDepth ? ZReserve + StencilReserve : 0UL);
    ColorCpu = (PULONG)((PUCHAR)Bo->CpuVa + (SIZE_T)(Addrs.Rtv - Bo->GpuMcAddr));
    CopyCpu = ColorCpu + LayoutReserve / sizeof(ULONG);
    Output = (PULONG)((PUCHAR)Bo->CpuVa + (SIZE_T)(DstMc - Bo->GpuMcAddr));
    Addrs.ProbeMsaa = &Probe;
    Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
    Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Size = sizeof(Cmd);
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = TestSrgb ? PS4_3D_FMT_R8G8B8A8_SRGB : PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Width;
    Cmd.RtvHeight = Height;
    if (TestDepth)
    {
        Probe.Stencil = ZMc + ZReserve;
        ZCpu = CopyCpu + CopyReserve / sizeof(ULONG);
        StencilCpu = ZCpu + ZReserve / sizeof(ULONG);
        Cmd.DsvFormat = PS4_3D_FMT_D32_FLOAT_S8X24_UINT;
        Cmd.DsvWidth = Width;
        Cmd.DsvHeight = Height;
        Cmd.StencilRef = 0x37UL;
        Cmd.StencilReadMask = Cmd.StencilWriteMask = 0xFFUL;
        Cmd.FrontStencil.FailOp = Cmd.FrontStencil.DepthFailOp = PS4_3D_STENCIL_OP_KEEP;
    }
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 15UL;
    Cmd.ClearColor[0] = Cmd.ClearColor[2] = Cmd.ClearColor[3] = 1.0f;
    if (TestSrgb)
    {
        Cmd.ClearColor[0] = 0.25f;
        Cmd.ClearColor[2] = Cmd.ClearColor[3] = 0.5f;
    }
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
    Binding.Format = Cmd.RtvFormat;
    Binding.Width = Width;
    Binding.Height = Height;
    Binding.MipLevels = Binding.DepthOrArray = 1UL;

    for (Samples = 4UL; Samples <= 8UL; Samples *= 2UL)
    {
        const PS4_GFX7_MSAA_COLOR_LAYOUT *Layout = &Layouts[Samples == 8UL];
        const PS4_GFX7_MSAA_PLANE Color = Layout->Color, Fmask = Layout->Fmask;
        ULONG ColorWords = Layout->FmaskOffset / sizeof(ULONG);
        ULONG FmaskWords = (Layout->CmaskOffset - Layout->FmaskOffset) / sizeof(ULONG);
        ULONG CmaskWords = (Layout->Bytes - Layout->CmaskOffset) / sizeof(ULONG);
        ULONG RasterPasses = Samples + 3UL;
        ULONG Src[8], Copied[8], Dst[8], FmaskDesc[8], Pass;
        Probe.Fmask = Addrs.Rtv + Layout->FmaskOffset;
        Probe.Cmask = Addrs.Rtv + Layout->CmaskOffset;
        FmaskCpu = ColorCpu + ColorWords;
        CmaskCpu = ColorCpu + Layout->CmaskOffset / sizeof(ULONG);
        if (Color.Bytes >= CopyReserve ||
            (TestFmask && !Ps4Gfx7BuildFmaskDesc(Probe.Fmask, Width, Height, Fmask.Pitch, Samples, FmaskDesc)))
        {
            Status = STATUS_NOT_SUPPORTED;
            goto ReleaseRaster;
        }
        if (TestDepth)
        {
            ULONG i;
            if (!Ps4Gfx7LiverpoolMsaaDepth(Width, Height, Samples, 4UL, TRUE,
                                         Gfx3d->Gfx->Config.TileModeArray, Macro, &Depth) ||
                Depth.Z.Bytes >= ZReserve || Depth.Stencil.Bytes >= StencilReserve)
            {
                Status = STATUS_NOT_SUPPORTED;
                goto ReleaseRaster;
            }
            Cmd.DsvPitchBytes = Depth.Z.Pitch * sizeof(ULONG);
            for (i = 0; i < ZReserve / sizeof(ULONG); ++i)
                ZCpu[i] = i < Depth.Z.Bytes / sizeof(ULONG) ? 0x3F800000UL : Guard;
            for (i = 0; i < StencilReserve / sizeof(ULONG); ++i)
                StencilCpu[i] = i < Depth.Stencil.Bytes / sizeof(ULONG) ? 0UL : Guard;
        }
        Probe.Samples = Samples;
        Cmd.RtvSampleCount = Samples;
        Probe.ColorRows = Color.Rows;
        Probe.FmaskPitch = Fmask.Pitch;
        Probe.FmaskRows = Fmask.Rows;
        Cmd.RtvPitchBytes = Color.Pitch * sizeof(ULONG);
        Binding.Format = Cmd.RtvFormat;
        Binding.PitchBytes = Cmd.RtvPitchBytes;
        Ps4WddmBuildSrvDesc(Addrs.Rtv, &Binding, Src);
        Ps4WddmBuildSrvDesc(CopyMc, &Binding, Copied);
        Src[3] = (Src[3] & 0xFFFUL) | (14UL << 28) | (Tile << 20) | (Ps4Gfx7MsaaLogSamples(Samples) << 16);
        Copied[3] = Src[3];
        Binding.PitchBytes = DstPitch * sizeof(ULONG);
        Binding.Format = PS4_3D_FMT_R8G8B8A8_UNORM;
        Ps4WddmBuildSrvDesc(DstMc, &Binding, Dst);
        Cmd.SrcWidth = Cmd.DstWidth = Width;
        Cmd.SrcHeight = Cmd.DstHeight = Height;
        Cmd.SrcPitchBytes = Cmd.RtvPitchBytes;
        Cmd.DstPitchBytes = Binding.PitchBytes;
        Cmd.CopyFormat = Cmd.RtvFormat;
        Cmd.CopyBpp = Samples;
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA raster %lux color=%lux%lu/%lu fmask=%lux%lu/%lu\n",
                  Samples, Color.Pitch, Color.Rows, Color.Bytes, Fmask.Pitch, Fmask.Rows, Fmask.Bytes);

        for (Pass = 0; Pass < RasterPasses + 2UL + (TestDepth ? 3UL : 0UL); ++Pass)
        {
            ULONG i, Slot, IbDwords, Checks = 0, Failures = 0, Metadata = 0, GuardErrors = 0, FmaskErrors = 0;
            ULONG RawEnd = Samples + 2UL;
            BOOLEAN ReadFmask = TestFmask && (Pass == 3UL || Pass == 4UL);
            BOOLEAN Rotate = ReadFmask && Pass == 4UL;
            BOOLEAN Copy = Pass == RasterPasses;
            BOOLEAN Clear = Pass == RasterPasses + 1UL;
            BOOLEAN Combined = Pass >= RasterPasses + 2UL;
            const ULONG All = (1UL << Samples) - 1UL;
            const ULONG MapWord = Samples == 4UL ? (Rotate ? 0x39393939UL : 0xE4E4E4E4UL) :
                (Rotate ? 0x07654321UL : 0x76543210UL);
            ULONGLONG SlotMc, IbMc, Fence;
            PUCHAR SlotCpu;
            ULONG ExpectedMask;
            Probe.Depth = Combined ? &Depth : NULL;
            Addrs.Dsv = Combined ? ZMc : 0ULL;
            Cmd.Op = Clear ? PS4_3D_OP_CLEAR_RTV : PS4_3D_OP_DRAW;
            Cmd.DrawFlags = 0UL;
            if (Combined)
            {
                ULONG Case = Pass - RasterPasses - 2UL;
                /* Write Z/stencil on even samples, then independently check both halves. */
                ExpectedMask = All & (Case == 1UL ? 0xAAUL : 0x55UL);
                Probe.Mask = Case == 0UL ? ExpectedMask : All;
                Cmd.DrawFlags = PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_STENCIL_ENABLE |
                                (Case == 0UL ? PS4_3D_DRAW_DEPTH_WRITE : 0UL);
                Cmd.DepthFunc = Case == 2UL ? PS4_3D_CMP_EQUAL : PS4_3D_CMP_LESS;
                Cmd.FrontStencil.Func = Case == 0UL ? PS4_3D_CMP_ALWAYS :
                                        Case == 1UL ? PS4_3D_CMP_NOT_EQUAL : PS4_3D_CMP_EQUAL;
                Cmd.FrontStencil.PassOp = Case == 0UL ? PS4_3D_STENCIL_OP_REPLACE : PS4_3D_STENCIL_OP_KEEP;
            }
            else if (Copy || Clear)
            {
                Probe.Mask = All & 0x55UL;
                ExpectedMask = Clear ? All : Probe.Mask;
                Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
                Cmd.ScissorLeft = CopyRect[0];
                Cmd.ScissorTop = CopyRect[1];
                Cmd.ScissorRight = CopyRect[2];
                Cmd.ScissorBottom = CopyRect[3];
                if (Copy)
                    for (i = 0; i < CopyReserve / sizeof(ULONG); ++i)
                        CopyCpu[i] = Guard;
            }
            else
            {
                Probe.Mask = Pass == 0UL ? 0UL : Pass == 1UL ? All :
                             Pass == 2UL ? All & 0x55UL : 1UL << (Pass - 3UL);
                ExpectedMask = Probe.Mask;
            }
            Probe.PerSample = Pass == 2UL;
            for (i = 0; i < ColorWords; ++i)
                ColorCpu[i] = i < Color.Bytes / sizeof(ULONG) ? 0UL : Guard;
            for (i = 0; i < FmaskWords; ++i)
                FmaskCpu[i] = i < Fmask.Bytes / sizeof(ULONG) ? MapWord : Guard;
            for (i = 0; i < CmaskWords; ++i)
                CmaskCpu[i] = Guard;

            for (i = 0; i < RawEnd + (ReadFmask ? Samples : 0UL) + (Copy ? 1UL : 0UL); ++i)
            {
                ULONG Read = Copy && i != 0UL ? i - 1UL : i;
                Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
                if (!NT_SUCCESS(Status))
                    goto ReleaseRaster;
                SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
                SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
                if (i == 0 && !Combined && !Probe.PerSample)
                {
                    PS4_GFX7_MSAA_DRAW_PROBE Target;
                    PS4_GFX7_MSAA_COLOR_LAYOUT CommandLayout;
                    Cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
                    Cmd.RtvSampleMask = Probe.Mask;
                    if (!Ps4Gfx7Rgba8TargetLayout(&Cmd, &CommandLayout) ||
                        !Ps4Gfx3dPlaceMsaaColor(&Cmd, &CommandLayout, Bo->GpuMcAddr, &Addrs.Rtv, &Target))
                    {
                        Status = STATUS_INVALID_PARAMETER;
                        goto ReleaseRaster;
                    }
                    Addrs.ProbeMsaa = &Target;
                    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                                   PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
                    Addrs.ProbeMsaa = &Probe;
                    Cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
                }
                else if (i == 0)
                    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                                   PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
                else if (!Read && TestSrgb)
                {
                    Cmd.Op = PS4_3D_OP_COPY_MSAA_RGBA8;
                    Cmd.DstPitchBytes = Cmd.SrcPitchBytes;
                    Addrs.Src = Bo->GpuMcAddr;
                    Addrs.Dst = CopyMc;
                    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, FALSE, SlotCpu, SlotMc,
                                                   PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
                    Addrs.Src = Addrs.Dst = 0ULL;
                    Cmd.DstPitchBytes = DstPitch * sizeof(ULONG);
                    Cmd.Op = PS4_3D_OP_DRAW;
                }
                else if (!Read)
                {
                    PS4_IB_BUILDER Ib;
                    if (!Ps4Gfx7LinearDmaValid(Addrs.Rtv, CopyMc, Color.Bytes))
                    {
                        Status = STATUS_INVALID_ADDRESS;
                        goto ReleaseRaster;
                    }
                    Ps4IbInit(&Ib, (PULONG)SlotCpu, PS4_GFX3D_IB_SLOT_BYTES / sizeof(ULONG));
                    Ps4Gfx7EmitLinearDma(&Ib, Addrs.Rtv, CopyMc, Color.Bytes);
                    Ps4IbSurfaceSync(&Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA);
                    IbMc = SlotMc;
                    IbDwords = Ib.Pos;
                    Status = Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
                }
                else
                {
                    ULONG j, Sample = Read < RawEnd ? (Read <= Samples ? Read - 1UL : MAXULONG) : Read - RawEnd;
                    for (j = 0; j < DstWords; ++j)
                        Output[j] = Guard;
                    if (Sample == MAXULONG && (!Copy || TestSrgb))
                    {
                        ULONG Op = Cmd.Op;
                        Cmd.Op = PS4_3D_OP_RESOLVE_RGBA8;
                        Addrs.Src = Copy ? CopyMc : Bo->GpuMcAddr;
                        Addrs.Dst = DstMc;
                        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, FALSE, SlotCpu, SlotMc,
                                                       PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
                        Addrs.Src = Addrs.Dst = 0ULL;
                        Cmd.Op = Op;
                    }
                    else
                        Status = Ps4Gfx3dBuildResolveIb(Gfx3d, Copy ? Copied : Src, Dst, Samples, Sample,
                                                       Read < RawEnd ? NULL : FmaskDesc, 0ULL, SlotCpu,
                                                       PS4_GFX3D_IB_SLOT_BYTES, SlotMc, &IbMc, &IbDwords);
                }
                if (!NT_SUCCESS(Status))
                    goto ReleaseRaster;
                Ps4Gmc7FlushHdp(Gfx3d->Gmc);
                Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
                if (!NT_SUCCESS(Status))
                    goto ReleaseRaster;
                InFlight = TRUE;
                Gfx3d->SlotFence[Slot] = Fence;
                Gfx3d->SlotIsCompute[Slot] = FALSE;
                Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
                if (!NT_SUCCESS(Status))
                    goto ReleaseRaster;
                InFlight = FALSE;
                Ps4Gmc7FlushHdp(Gfx3d->Gmc);
                KeMemoryBarrier();
                if (Read != 0UL)
                {
                    ULONG FirstBad, Pixel, Errors, Bits = ExpectedMask;
                    if (Clear)
                        Pixel = !TestSrgb ? ClearPixel : Read <= Samples ? 0x80800040UL : 0x80BC0089UL;
                    else if (Read <= Samples)
                        Pixel = Bits & (1UL << (Read - 1UL)) ? MAXULONG : 0UL;
                    else if (Read < RawEnd)
                    {
                        ULONG Count = 0UL;
                        for (; Bits; Bits &= Bits - 1UL)
                            ++Count;
                        Pixel = (255UL * Count + Samples / 2UL) / Samples;
                        Pixel = TestSrgb ? (Pixel << 24) | (Srgb8[Count * (8UL / Samples)] * 0x010101UL) :
                                           Pixel * 0x01010101UL;
                    }
                    else
                    {
                        ULONG Fragment = (Read - RawEnd + (Rotate ? 1UL : 0UL)) & (Samples - 1UL);
                        Pixel = Bits & (1UL << Fragment) ? MAXULONG : 0UL;
                    }
                    Errors = Ps4Gfx7CheckResolveRectTolerance(Output, DstPitch, DstRows, Width, Height, Pixel, Guard,
                                                            Copy || Clear ? CopyRect : NULL, TestSrgb && Pixel != 0UL,
                                                            &FirstBad);
                    if (Read < RawEnd)
                        Failures += Errors;
                    else
                        FmaskErrors += Errors;
                    if (FirstBad != MAXULONG)
                    {
                        ULONG X = FirstBad % DstPitch, Y = FirstBad / DstPitch;
                        ULONG Want = X >= Width || Y >= Height ? Guard :
                            (Copy || Clear) && (X < CopyRect[0] || Y < CopyRect[1] ||
                                               X >= CopyRect[2] || Y >= CopyRect[3]) ? 0UL : Pixel;
                        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA raster %lux mask=%02lx read=%lu first_bad=%lu expected=%08lx got=%08lx\n",
                                  Samples, Probe.Mask, Read, FirstBad, Want, ((volatile ULONG *)Output)[FirstBad]);
                    }
                    Checks += Read < RawEnd;
                }
            }
            for (i = Color.Bytes / sizeof(ULONG); i < ColorWords; ++i)
                GuardErrors += ((volatile ULONG *)ColorCpu)[i] != Guard;
            for (i = 0; i < FmaskWords; ++i)
            {
                if (i < Fmask.Bytes / sizeof(ULONG))
                    Metadata += ((volatile ULONG *)FmaskCpu)[i] != MapWord;
                else
                    GuardErrors += ((volatile ULONG *)FmaskCpu)[i] != Guard;
            }
            for (i = 0; i < CmaskWords; ++i)
                GuardErrors += ((volatile ULONG *)CmaskCpu)[i] != Guard;
            if (Combined)
            {
                for (i = Depth.Z.Bytes / sizeof(ULONG); i < ZReserve / sizeof(ULONG); ++i)
                    GuardErrors += ((volatile ULONG *)ZCpu)[i] != Guard;
                for (i = Depth.Stencil.Bytes / sizeof(ULONG); i < StencilReserve / sizeof(ULONG); ++i)
                    GuardErrors += ((volatile ULONG *)StencilCpu)[i] != Guard;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA color+depth %lux case=%lu mask=%02lx expected_mask=%02lx checks=%lu failures=%lu guard_errors=%lu fmask_changed=%lu\n",
                          Samples, Pass - RasterPasses - 2UL, Probe.Mask, ExpectedMask, Checks, Failures, GuardErrors, Metadata);
                Bad |= Metadata != 0UL;
            }
            else if (Copy)
            {
                ULONG CopyErrors = 0UL;
                for (i = 0; i < Color.Bytes / sizeof(ULONG); ++i)
                    CopyErrors += ((volatile ULONG *)CopyCpu)[i] != ((volatile ULONG *)ColorCpu)[i];
                for (; i < CopyReserve / sizeof(ULONG); ++i)
                    GuardErrors += ((volatile ULONG *)CopyCpu)[i] != Guard;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA copy %lux bytes=%lu checks=%lu failures=%lu copy_errors=%lu guard_errors=%lu fmask_changed=%lu\n",
                          Samples, Color.Bytes, Checks, Failures, CopyErrors, GuardErrors, Metadata);
                Bad |= CopyErrors != 0UL || Metadata != 0UL;
            }
            else if (Clear)
            {
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA clear color %lux checks=%lu failures=%lu guard_errors=%lu fmask_changed=%lu\n",
                          Samples, Checks, Failures, GuardErrors, Metadata);
                Bad |= Metadata != 0UL;
            }
            else
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA raster %lux mask=%02lx per_sample=%lu checks=%lu failures=%lu guard_errors=%lu fmask_changed=%lu\n",
                          Samples, Probe.Mask, (ULONG)Probe.PerSample, Checks, Failures, GuardErrors, Metadata);
            if (ReadFmask)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA FMASK %lux map=%08lx reads=%lu errors=%lu\n",
                          Samples, MapWord, Samples, FmaskErrors);
            Bad |= Failures != 0UL || GuardErrors != 0UL || FmaskErrors != 0UL;
        }
    }
    if (Bad)
        Status = STATUS_DATA_ERROR;
ReleaseRaster:
    if (!InFlight)
    {
        Ps4Gmc7GttFree(Gfx3d->Gmc, Bo);
        if (Bo->Size != 0)
            Status = STATUS_DEVICE_NOT_READY;
    }
DoneRaster:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

static const struct
{
    const char *Name;
    float Depth;
    ULONG Clear, Ref, Mask, ZFunc, SFunc, StencilPass, Coverage;
    BOOLEAN WriteDepth;
} Ps4Z24ProbeCases[] = {
    /* Depths 2^-27 and 2^-23 are below half a D24 LSB and about two LSBs. */
    {"init", 0.0f, PS4_3D_CLEAR_DEPTH | PS4_3D_CLEAR_STENCIL, 0x37, 0xff, 0, 0, 0, 0, FALSE},
    {"clear-sub", 1.0f / 134217728.0f, PS4_3D_CLEAR_DEPTH, 0, 0xff, 0, 0, 0, 0, FALSE},
    {"clear-sub-equal", 0.0f, 0, 0x37, 0xff, PS4_3D_CMP_EQUAL, PS4_3D_CMP_EQUAL, 0, 2, FALSE},
    {"clear-above", 1.0f / 8388608.0f, PS4_3D_CLEAR_DEPTH, 0, 0xff, 0, 0, 0, 0, FALSE},
    {"clear-above-less", 0.0f, 0, 0x37, 0xff, PS4_3D_CMP_LESS, PS4_3D_CMP_EQUAL, 0, 2, FALSE},
    {"reset-z", 0.0f, PS4_3D_CLEAR_DEPTH, 0, 0xff, 0, 0, 0, 0, FALSE},
    {"compare-sub-equal", 1.0f / 134217728.0f, 0, 0x37, 0xff, PS4_3D_CMP_EQUAL, PS4_3D_CMP_EQUAL, 0, 2, FALSE},
    {"draw-sub", 1.0f / 134217728.0f, 0, 0, 0x55, PS4_3D_CMP_ALWAYS, 0, 0, 1, TRUE},
    {"draw-sub-equal", 0.0f, 0, 0x37, 0xff, PS4_3D_CMP_EQUAL, PS4_3D_CMP_EQUAL, 0, 2, FALSE},
    {"draw-above", 1.0f / 8388608.0f, 0, 0, 0x55, PS4_3D_CMP_ALWAYS, 0, 0, 1, TRUE},
    {"draw-above-less", 0.0f, 0, 0x37, 0xff, PS4_3D_CMP_LESS, PS4_3D_CMP_EQUAL, 0, 1, FALSE},
    {"clear-stencil", 0.0f, PS4_3D_CLEAR_STENCIL, 0x62, 0xff, 0, 0, 0, 0, FALSE},
    {"stencil-new-depth-preserved", 0.0f, 0, 0x62, 0xff, PS4_3D_CMP_LESS, PS4_3D_CMP_EQUAL, 0, 1, FALSE},
    {"stencil-old-rejected", 0.0f, 0, 0x37, 0xff, 0, PS4_3D_CMP_EQUAL, 0, 0, FALSE},
    {"stencil-replace", 0.0f, 0, 0x37, 0xaa, 0, PS4_3D_CMP_ALWAYS, PS4_3D_STENCIL_OP_REPLACE, 1, FALSE},
    {"stencil-replace-preserves-zero", 0.0f, 0, 0x37, 0xff, PS4_3D_CMP_EQUAL, PS4_3D_CMP_EQUAL, 0, 1, FALSE},
    {"clear-z-preserves-stencil", 1.0f / 8388608.0f, PS4_3D_CLEAR_DEPTH, 0, 0xff, 0, 0, 0, 0, FALSE},
    {"stencil-split", 0.0f, 0, 0x37, 0xff, PS4_3D_CMP_LESS, PS4_3D_CMP_EQUAL, 0, 1, FALSE},
};

NTSTATUS
Ps4Gfx3dProbeMsaaDepth(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestZ24)
{
    static const struct
    {
        ULONG Mask, ZFunc, StencilFunc, StencilPass, SampleCount;
        BOOLEAN WriteDepth;
    } Cases[] = {
        {0xFF, PS4_3D_CMP_LESS, 0, 0, 2, FALSE},
        {0x55, PS4_3D_CMP_LESS, 0, 0, 1, TRUE},
        {0xFF, PS4_3D_CMP_LESS, 0, 0, 1, FALSE},
        {0xFF, PS4_3D_CMP_EQUAL, 0, 0, 1, FALSE},
        {0x55, 0, PS4_3D_CMP_ALWAYS, PS4_3D_STENCIL_OP_REPLACE, 1, FALSE},
        {0xFF, 0, PS4_3D_CMP_EQUAL, PS4_3D_STENCIL_OP_KEEP, 1, FALSE},
        {0xFF, 0, PS4_3D_CMP_NOT_EQUAL, PS4_3D_STENCIL_OP_KEEP, 1, FALSE},
        {0xFF, PS4_3D_CMP_EQUAL, PS4_3D_CMP_EQUAL, PS4_3D_STENCIL_OP_KEEP, 1, FALSE},
        {0xFF, PS4_3D_CMP_LESS, PS4_3D_CMP_EQUAL, PS4_3D_STENCIL_OP_KEEP, 0, FALSE},
    };
    static const struct
    {
        ULONG ClearFlags, ZFunc, SampleCount;
    } ClearCases[] = {
        {PS4_3D_CLEAR_STENCIL, 0, 0},
        {0, PS4_3D_CMP_EQUAL, 1},
        {0, PS4_3D_CMP_LESS, 1},
        {PS4_3D_CLEAR_DEPTH, 0, 0},
        {0, PS4_3D_CMP_LESS, 2},
    };
    enum { Width = 137, Height = 65, ZReserve = 2 * 1024 * 1024, SReserve = 512 * 1024 };
    const ULONG Guard = 0xA1E7FA14UL;
    PS4_GPU_ALLOC *Bo = &Gfx3d->ResolveProbeBo;
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    PS4_GFX7_MSAA_DEPTH Depth;
    PS4_GFX7_MSAA_DRAW_PROBE Probe = {0};
    PS4_3D_OCCLUSION_RESULT *Counters;
    PULONG Z, Stencil;
    ULONG Samples, Bpp, i;
    BOOLEAN InFlight = FALSE, Bad = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Bo->Size != 0ULL)
    {
        Status = STATUS_DEVICE_BUSY;
        goto DoneDepth;
    }
    Status = Ps4Gmc7GttAlloc(Gfx3d->Gmc, 2ULL * ZReserve + SReserve + sizeof(*Counters), FALSE, Bo);
    if (!NT_SUCCESS(Status))
        goto DoneDepth;
    Addrs.Dsv = (Bo->GpuMcAddr + ZReserve - 1ULL) & ~(ZReserve - 1ULL);
    Probe.Stencil = Addrs.Dsv + ZReserve;
    Addrs.Dst = Probe.Stencil + SReserve;
    Z = (PULONG)((PUCHAR)Bo->CpuVa + (SIZE_T)(Addrs.Dsv - Bo->GpuMcAddr));
    Stencil = Z + ZReserve / sizeof(ULONG);
    Counters = (PS4_3D_OCCLUSION_RESULT *)(Stencil + SReserve / sizeof(ULONG));
    Probe.Depth = &Depth;
    Addrs.ProbeMsaa = &Probe;
    Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
    Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Size = sizeof(Cmd);
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.DsvWidth = Width;
    Cmd.DsvHeight = Height;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.StencilRef = 0x37UL;
    Cmd.StencilReadMask = Cmd.StencilWriteMask = 0xFFUL;
    Cmd.FrontStencil.FailOp = Cmd.FrontStencil.DepthFailOp = PS4_3D_STENCIL_OP_KEEP;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;

    for (Samples = 4UL; Samples <= 8UL; Samples *= 2UL)
    for (Bpp = TestZ24 ? 4UL : 2UL; Bpp <= 4UL; Bpp *= 2UL)
    {
        BOOLEAN HasStencil = Bpp == 4UL;
        ULONG Pass, GuardErrors = 0UL;
        ULONG StateCases = HasStencil ? RTL_NUMBER_OF(Cases) : 4UL;
        ULONG ClearBase = StateCases + Samples + 1UL;
        ULONG ClearStart = HasStencil ? 0UL : 3UL;
        ULONG PassCount = TestZ24 ? RTL_NUMBER_OF(Ps4Z24ProbeCases) : ClearBase + RTL_NUMBER_OF(ClearCases) - ClearStart;
        Cmd.DsvFormat = TestZ24 ? PS4_3D_FMT_D24_UNORM_S8_UINT :
                        HasStencil ? PS4_3D_FMT_D32_FLOAT_S8X24_UINT : PS4_3D_FMT_D16_UNORM;
        if (!Ps4Gfx7LiverpoolMsaaDepth(Width, Height, Samples, Bpp, HasStencil,
                Gfx3d->Gfx->Config.TileModeArray, Gfx3d->Gfx->Config.MacroTileModeArray, &Depth) ||
            Depth.Z.Bytes >= ZReserve || Depth.Stencil.Bytes >= SReserve)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto ReleaseDepth;
        }
        Cmd.DsvPitchBytes = Depth.Z.Pitch * Bpp;
        Probe.Samples = Samples;
        if (TestZ24)
            Depth.ZInfo = (Depth.ZInfo & ~(3UL | CIK_DB_Z_INFO_ZRANGE_PRECISION)) | CIK_Z_24;
        for (i = 0; i < ZReserve / sizeof(ULONG); ++i)
            Z[i] = TestZ24 || i >= Depth.Z.Bytes / sizeof(ULONG) ? Guard : HasStencil ? 0x3F800000UL : MAXULONG;
        for (i = 0; i < SReserve / sizeof(ULONG); ++i)
            Stencil[i] = TestZ24 || i >= Depth.Stencil.Bytes / sizeof(ULONG) ? Guard : 0UL;

        for (Pass = 0; Pass < PassCount; ++Pass)
        {
            ULONG Slot, IbDwords;
            ULONGLONG IbMc, SlotMc, Fence, Observed = ~0ULL;
            ULONG ExpectedPerPixel;
            ULONGLONG Expected;
            PUCHAR SlotCpu;
            BOOLEAN Valid;
            Cmd.Op = PS4_3D_OP_DRAW;
            Cmd.DrawFlags = PS4_3D_DRAW_OCCLUSION;
            if (TestZ24)
            {
                Cmd.ClearFlags = Ps4Z24ProbeCases[Pass].Clear;
                Cmd.ClearDepth = Cmd.ViewportMinDepth = Ps4Z24ProbeCases[Pass].Depth;
                Cmd.ClearStencil = Cmd.StencilRef = Ps4Z24ProbeCases[Pass].Ref;
                Probe.Mask = Ps4Z24ProbeCases[Pass].Mask;
                Cmd.DepthFunc = Ps4Z24ProbeCases[Pass].ZFunc;
                Cmd.FrontStencil.Func = Ps4Z24ProbeCases[Pass].SFunc;
                Cmd.FrontStencil.PassOp = Ps4Z24ProbeCases[Pass].StencilPass ?
                    Ps4Z24ProbeCases[Pass].StencilPass : PS4_3D_STENCIL_OP_KEEP;
                if (Cmd.ClearFlags)
                {
                    Cmd.Op = PS4_3D_OP_CLEAR_DSV;
                    Cmd.DrawFlags = 0UL;
                }
                else
                {
                    if (Cmd.DepthFunc)
                        Cmd.DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE;
                    if (Ps4Z24ProbeCases[Pass].WriteDepth)
                        Cmd.DrawFlags |= PS4_3D_DRAW_DEPTH_WRITE;
                    if (Cmd.FrontStencil.Func)
                        Cmd.DrawFlags |= PS4_3D_DRAW_STENCIL_ENABLE;
                }
                ExpectedPerPixel = (Samples / 2UL) * Ps4Z24ProbeCases[Pass].Coverage;
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA native Z24 %lux begin %s z_info=%08lx\n",
                          Samples, Ps4Z24ProbeCases[Pass].Name, Depth.ZInfo);
            }
            else if (Pass < StateCases)
            {
                Probe.Mask = Cases[Pass].Mask;
                ExpectedPerPixel = (Samples / 2UL) * Cases[Pass].SampleCount;
                if (Cases[Pass].ZFunc)
                    Cmd.DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE;
                if (Cases[Pass].WriteDepth)
                    Cmd.DrawFlags |= PS4_3D_DRAW_DEPTH_WRITE;
                if (Cases[Pass].StencilFunc)
                    Cmd.DrawFlags |= PS4_3D_DRAW_STENCIL_ENABLE;
                Cmd.DepthFunc = Cases[Pass].ZFunc;
                Cmd.FrontStencil.Func = Cases[Pass].StencilFunc;
                Cmd.FrontStencil.PassOp = Cases[Pass].StencilPass;
            }
            else if (Pass < ClearBase)
            {
                Probe.Mask = Pass < StateCases + Samples ? 1UL << (Pass - StateCases) : 0UL;
                ExpectedPerPixel = Probe.Mask != 0UL;
                Cmd.DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE;
                Cmd.DepthFunc = PS4_3D_CMP_ALWAYS;
            }
            else
            {
                ULONG Case = Pass - ClearBase + ClearStart;
                Cmd.ClearFlags = ClearCases[Case].ClearFlags;
                Probe.Mask = 0xFFUL;
                if (Cmd.ClearFlags)
                {
                    Cmd.Op = PS4_3D_OP_CLEAR_DSV;
                    Cmd.DrawFlags = 0UL;
                    Cmd.ClearDepth = 1.0f;
                    Cmd.ClearStencil = Cmd.ClearFlags == PS4_3D_CLEAR_STENCIL ? Cmd.StencilRef : 0xC2UL;
                }
                else
                {
                    Cmd.DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE |
                                     (HasStencil ? PS4_3D_DRAW_STENCIL_ENABLE : 0UL);
                    Cmd.DepthFunc = ClearCases[Case].ZFunc;
                    Cmd.FrontStencil.Func = PS4_3D_CMP_EQUAL;
                    Cmd.FrontStencil.PassOp = PS4_3D_STENCIL_OP_KEEP;
                }
                ExpectedPerPixel = (Samples / 2UL) * ClearCases[Case].SampleCount;
            }
            Expected = (ULONGLONG)Width * Height * ExpectedPerPixel;
            RtlZeroMemory(Counters, sizeof(*Counters));
            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepth;
            SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                           PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepth;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepth;
            InFlight = TRUE;
            Gfx3d->SlotFence[Slot] = Fence;
            Gfx3d->SlotIsCompute[Slot] = FALSE;
            Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepth;
            InFlight = FALSE;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            KeMemoryBarrier();
            if (Cmd.Op == PS4_3D_OP_CLEAR_DSV)
            {
                if (!TestZ24)
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA clear DB %lux z_bpp=%lu flags=%lx status=0x00000000\n",
                              Samples, Bpp, Cmd.ClearFlags);
                continue;
            }
            Valid = Ps4Gfx7ReadZpassCount(Counters, &Observed);
            Bad |= !Valid || Observed != Expected;
            if (TestZ24)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA native Z24 %lux %s samples=%I64u expected=%I64u valid=%lu\n",
                          Samples, Ps4Z24ProbeCases[Pass].Name, Observed, Expected, (ULONG)Valid);
            else if (Pass >= ClearBase)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA clear DB %lux z_bpp=%lu case=%lu samples=%I64u expected=%I64u valid=%lu\n",
                          Samples, Bpp, Pass - ClearBase + ClearStart, Observed, Expected, (ULONG)Valid);
            else
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA depth %lux z_bpp=%lu pass=%lu mask=%02lx samples=%I64u expected=%I64u valid=%lu\n",
                          Samples, Bpp, Pass, Probe.Mask, Observed, Expected, (ULONG)Valid);
        }
        for (i = Depth.Z.Bytes / sizeof(ULONG); i < ZReserve / sizeof(ULONG); ++i)
            GuardErrors += ((volatile ULONG *)Z)[i] != Guard;
        for (i = Depth.Stencil.Bytes / sizeof(ULONG); i < SReserve / sizeof(ULONG); ++i)
            GuardErrors += ((volatile ULONG *)Stencil)[i] != Guard;
        Bad |= GuardErrors != 0UL;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA %s %lux z_bpp=%lu pitch=%lu rows=%lu guard_errors=%lu\n",
                  TestZ24 ? "native Z24" : "depth", Samples, Bpp, Depth.Z.Pitch, Depth.Z.Rows, GuardErrors);
    }
    if (Bad)
        Status = STATUS_DATA_ERROR;
ReleaseDepth:
    if (!InFlight)
    {
        Ps4Gmc7GttFree(Gfx3d->Gmc, Bo);
        if (Bo->Size != 0)
            Status = STATUS_DEVICE_NOT_READY;
    }
DoneDepth:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

static VOID
Ps4Gfx3dBuildMsaaDepthSrv(
    _In_ ULONGLONG McAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Samples,
    _In_ ULONG Bpp,
    _In_ BOOLEAN Stencil,
    _In_ const PS4_GFX7_MSAA_DEPTH *Depth,
    _Out_writes_(8) PULONG Desc)
{
    PS4_3D_SRV_BINDING Binding = {0};

    Binding.Format = Stencil ? PS4_3D_FMT_S8_UINT_IN_Y :
        Bpp == 2UL ? PS4_3D_FMT_R16_UNORM : PS4_3D_FMT_R32_FLOAT;
    Binding.Width = Width;
    Binding.Height = Height;
    Binding.PitchBytes = Stencil ? Depth->Stencil.Pitch : Depth->Z.Pitch * Bpp;
    Ps4WddmBuildSrvDesc(McAddr, &Binding, Desc);
    /* TA uses the same depth tile table entry from which DB geometry was derived. */
    Desc[3] = (Desc[3] & 0xFFFUL) | (14UL << 28) | (Depth->ZTileIndex << 20) |
              (Ps4Gfx7MsaaLogSamples(Samples) << 16);
}

static BOOLEAN
Ps4Gfx3dBuildSrvBindingDesc(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONGLONG Mc,
    _In_ BOOLEAN Msaa,
    _Out_writes_(8) PULONG Desc)
{
    ULONG DepthBpp = Msaa ? Ps4WddmMsaaDepthSrvBpp(Srv->Format) : 0UL;
    BOOLEAN Split = Ps4WddmIsMsaaD32S8Srv(Srv->Format);

    if (Split && !Msaa)
        return FALSE;
    if (Srv->Flags & PS4_3D_SRV_MSAA_ARRAY)
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
        ULONGLONG First;
        ULONG Metadata = (Srv->Flags & PS4_3D_SRV_MSAA_CENTER) != 0UL;
        if (!Msaa || !Gfx3d->ExperimentalMsaaArrayEnabled ||
            !Ps4Gfx7Rgba8SrvLayout(Cmd, Srv, &Layout) ||
            !Ps4Gfx7PlaceColorSrv(Srv, &Layout, Mc, &First, &Metadata))
            return FALSE;
        Ps4WddmBuildSrvDesc(First, Srv, Desc);
        Ps4Gfx3dSetMsaaSrv(Srv->Flags, Desc);
        Desc[7] = Metadata;
    }
    else if (DepthBpp)
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
        PS4_GFX7_MSAA_DEPTH Depth;
        ULONG Samples = 1UL << PS4_3D_SRV_MSAA_LOG(Srv->Flags);
        if (!Ps4Gfx3dMsaaSrvFormatQualified(Gfx3d, Srv->Format) ||
            !Mc || (Mc & (PS4_GFX7_MSAA_BASE_ALIGN - 1UL)) ||
            !Ps4Gfx7DepthSrvLayout(Cmd, Srv, &Layout) ||
            !Ps4Gfx7LiverpoolMsaaDepth(Srv->Width, Srv->Height, Samples, Split ? 4UL : DepthBpp, Split,
                Gfx3d->Gfx->Config.TileModeArray, Gfx3d->Gfx->Config.MacroTileModeArray, &Depth) ||
            RtlCompareMemory(&Depth.Z, &Layout.Z, sizeof(Depth.Z)) != sizeof(Depth.Z) ||
            RtlCompareMemory(&Depth.Stencil, &Layout.Stencil, sizeof(Depth.Stencil)) != sizeof(Depth.Stencil))
            return FALSE;
        Ps4Gfx3dBuildMsaaDepthSrv(Mc, Srv->Width, Srv->Height, Samples, DepthBpp,
                                Srv->Format == PS4_3D_FMT_MSAA_D32S8_S, &Depth, Desc);
    }
    else
    {
        Ps4WddmBuildSrvDesc(Mc, Srv, Desc);
        if (Msaa)
            Ps4Gfx3dSetMsaaSrv(Srv->Flags, Desc);
    }
    return TRUE;
}

static BOOLEAN
Ps4Gfx3dBuildBoundSrvDesc(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONG Slot,
    _Out_writes_(8) PULONG Desc)
{
    return Ps4Gfx3dBuildSrvBindingDesc(Gfx3d, Cmd, &Cmd->PsSrvs[Slot], Addrs->PsSrvs[Slot],
                                       (Addrs->MsaaSrvMask & (1UL << Slot)) != 0UL, Desc);
}

NTSTATUS
Ps4Gfx3dProbeMsaaDepthSrv(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG DsvFormat)
{
    enum { Width = 137, Height = 65, DstPitch = 192, DstRows = 72 };
    const ULONG Rect[] = {7, 5, 129, 59};
    const ULONG Guard = 0xA1E7FA14UL;
    const BOOLEAN D16 = DsvFormat == PS4_3D_FMT_D16_UNORM;
    const BOOLEAN Split = DsvFormat == PS4_3D_FMT_D32_FLOAT_S8X24_UINT;
    const ULONG PlaneReserve = (Split ? 2UL : 1UL) * PS4_GFX7_MSAA_BASE_ALIGN;
    const ULONG DstWords = DstPitch * DstRows * (Split ? 4UL : 1UL);
    const ULONG DstBytes = DstWords * sizeof(ULONG);
    const ULONG ReadStart = Split ? 3UL : 2UL;
    const ULONG Bpp = D16 ? sizeof(USHORT) : sizeof(ULONG);
    PS4_GPU_ALLOC *Bo = &Gfx3d->ResolveProbeBo;
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    PS4_GFX7_MSAA_DEPTH Depth;
    PS4_GFX7_MSAA_DRAW_PROBE Probe = {0};
    PS4_3D_SRV_BINDING Binding = {0};
    ULONGLONG DstMc;
    PULONG Z, Output;
    ULONG Samples, Phase, Pass, i;
    BOOLEAN InFlight = FALSE, Bad = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    if (!Ps4WddmIsMsaaDepthFormat(DsvFormat))
        return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Bo->Size != 0ULL)
    {
        Status = STATUS_DEVICE_BUSY;
        goto DoneDepthSrv;
    }
    Status = Ps4Gmc7GttAlloc(Gfx3d->Gmc, (ULONGLONG)PlaneReserve +
                             PS4_GFX7_MSAA_BASE_ALIGN - 1ULL + DstBytes, FALSE, Bo);
    if (!NT_SUCCESS(Status))
        goto DoneDepthSrv;
    if (!Ps4Gfx7PlaceMsaa(Bo->GpuMcAddr, Bo->Size, PlaneReserve + DstBytes, &Addrs.Dsv))
    {
        Status = STATUS_INVALID_ADDRESS;
        goto ReleaseDepthSrv;
    }
    DstMc = Addrs.Dsv + PlaneReserve;
    Z = (PULONG)((PUCHAR)Bo->CpuVa + (SIZE_T)(Addrs.Dsv - Bo->GpuMcAddr));
    Output = Z + PlaneReserve / sizeof(ULONG);
    Probe.Depth = &Depth;
    Addrs.ProbeMsaa = &Probe;
    Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
    Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Size = sizeof(Cmd);
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.DsvFormat = DsvFormat;
    Cmd.DsvWidth = Width;
    Cmd.DsvHeight = Height;
    Cmd.DepthFunc = PS4_3D_CMP_ALWAYS;
    Cmd.ClearFlags = PS4_3D_CLEAR_DEPTH | (Split ? PS4_3D_CLEAR_STENCIL : 0UL);
    Cmd.StencilReadMask = Cmd.StencilWriteMask = 0xFFUL;
    Cmd.FrontStencil.Func = PS4_3D_CMP_ALWAYS;
    Cmd.FrontStencil.FailOp = Cmd.FrontStencil.DepthFailOp = PS4_3D_STENCIL_OP_KEEP;
    Cmd.FrontStencil.PassOp = PS4_3D_STENCIL_OP_REPLACE;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ScissorLeft = Rect[0];
    Cmd.ScissorTop = Rect[1];
    Cmd.ScissorRight = Rect[2];
    Cmd.ScissorBottom = Rect[3];
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
    Binding.Format = PS4_3D_FMT_R32_FLOAT;
    Binding.Width = Width;
    Binding.Height = Height;
    Binding.PitchBytes = DstPitch * sizeof(ULONG);

    for (Samples = 4UL; Samples <= 8UL; Samples *= 2UL)
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
        ULONG Src[8], Dst[8], StencilSrc[8], StencilDst[8], GuardErrors = 0UL;
        if (!Ps4Gfx7LiverpoolDsvMsaaLayout(Width, Height, Samples, Bpp, Split, &Layout) ||
            Layout.Bytes > PlaneReserve ||
            !Ps4Gfx7LiverpoolMsaaDepth(Width, Height, Samples, Bpp, Split,
                 Gfx3d->Gfx->Config.TileModeArray, Gfx3d->Gfx->Config.MacroTileModeArray, &Depth) ||
            RtlCompareMemory(&Depth.Z, &Layout.Z, sizeof(Depth.Z)) != sizeof(Depth.Z) ||
            RtlCompareMemory(&Depth.Stencil, &Layout.Stencil, sizeof(Depth.Stencil)) != sizeof(Depth.Stencil))
        {
            Status = STATUS_NOT_SUPPORTED;
            goto ReleaseDepthSrv;
        }
        Probe.Samples = Samples;
        Probe.Stencil = Split ? Addrs.Dsv + Layout.StencilOffset : 0ULL;
        Cmd.DsvPitchBytes = Depth.Z.Pitch * Bpp;
        for (i = 0UL; i < PlaneReserve / sizeof(ULONG); ++i)
            Z[i] = Guard;
        Ps4Gfx3dBuildMsaaDepthSrv(Addrs.Dsv, Width, Height, Samples, Bpp, FALSE, &Depth, Src);
        Ps4WddmBuildSrvDesc(DstMc, &Binding, Dst);
        if (Split)
        {
            PS4_3D_SRV_BINDING StencilBinding = Binding;
            StencilBinding.Format = PS4_3D_FMT_R32G32B32A32_UINT;
            StencilBinding.PitchBytes *= 4UL;
            Ps4Gfx3dBuildMsaaDepthSrv(Probe.Stencil, Width, Height, Samples, 1UL, TRUE, &Depth, StencilSrc);
            Ps4WddmBuildSrvDesc(DstMc, &StencilBinding, StencilDst);
            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA D32S8 %lux S8 offset=%lu pitch=%lu word3=%08lx\n",
                      Samples, Layout.StencilOffset, Depth.Stencil.Pitch, StencilSrc[3]);
        }
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA D%lu SRV candidate %lux tile=%lu pitch=%lu rows=%lu word3=%08lx\n",
                  Bpp * 8UL, Samples, Depth.ZTileIndex, Depth.Z.Pitch, Depth.Z.Rows, Src[3]);

        for (Phase = 0UL; Phase < 2UL; ++Phase)
        for (Pass = 0UL; Pass < ReadStart + Samples * (Split ? 2UL : 1UL); ++Pass)
        {
            ULONG Slot, IbDwords;
            ULONG ZMask = Phase == 0UL ? 0x55UL : 0xAAUL;
            ULONG SMask = Phase == 0UL ? 0x33UL : 0xCCUL;
            BOOLEAN StencilRead = Split && Pass >= ReadStart + Samples;
            ULONG Sample = Pass >= ReadStart ? (Pass - ReadStart) % Samples : 0UL;
            ULONG DepthBits = Phase == 0UL ? 0x3E800000UL : 0x3F400000UL;
            ULONG Depth16 = Phase == 0UL ? 16384UL : 49151UL;
            /* Rounded float32 bit patterns of 16384/65535 and 49151/65535. */
            ULONG LoadBits = !D16 ? DepthBits : Phase == 0UL ? 0x3E800080UL : 0x3F3FFFC0UL;
            ULONGLONG SlotMc, IbMc, Fence;
            PUCHAR SlotCpu;

            Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepthSrv;
            SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
            if (Pass < ReadStart)
            {
                Cmd.Op = Pass == 0UL ? PS4_3D_OP_CLEAR_DSV : PS4_3D_OP_DRAW;
                Cmd.DrawFlags = Pass == 0UL ? 0UL : PS4_3D_DRAW_SCISSOR_ENABLE |
                    (Pass == 1UL ? PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE : PS4_3D_DRAW_STENCIL_ENABLE);
                Cmd.ViewportMinDepth = Phase == 0UL ? 0.25f : 0.75f;
                Cmd.ClearStencil = Phase == 0UL ? 0x19UL : 0xC2UL;
                Cmd.StencilRef = Phase == 0UL ? 0xA7UL : 0x38UL;
                Probe.Mask = Pass == 0UL ? MAXULONG : Pass == 1UL ? ZMask : SMask;
                Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                               PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
            }
            else
            {
                for (i = 0UL; i < DstWords; ++i)
                    Output[i] = Guard;
                Status = Ps4Gfx3dBuildResolveIb(Gfx3d, StencilRead ? StencilSrc : Src, StencilRead ? StencilDst : Dst,
                    Samples, Sample, NULL, 0ULL,
                    SlotCpu, PS4_GFX3D_IB_SLOT_BYTES, SlotMc, &IbMc, &IbDwords);
            }
            if (!NT_SUCCESS(Status))
                goto ReleaseDepthSrv;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepthSrv;
            InFlight = TRUE;
            Gfx3d->SlotFence[Slot] = Fence;
            Gfx3d->SlotIsCompute[Slot] = FALSE;
            Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                goto ReleaseDepthSrv;
            InFlight = FALSE;
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
            KeMemoryBarrier();
            if (Pass == 1UL)
            {
                ULONG Written = 0UL;
                ULONG Expected = (Rect[2] - Rect[0]) * (Rect[3] - Rect[1]) * (Samples / 2UL);
                if (D16)
                    for (i = 0UL; i < Depth.Z.Bytes / sizeof(USHORT); ++i)
                        Written += ((volatile USHORT *)Z)[i] == Depth16;
                else
                    for (i = 0UL; i < Depth.Z.Bytes / sizeof(ULONG); ++i)
                        Written += ((volatile ULONG *)Z)[i] == DepthBits;
                Bad |= Written != Expected;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D%lu SRV %lux phase=%lu DB words=%lu expected=%lu\n",
                          Bpp * 8UL, Samples, Phase, Written, Expected);
            }
            else if (Split && Pass == 2UL)
            {
                const volatile UCHAR *Stencil = (const volatile UCHAR *)Z + Layout.StencilOffset;
                ULONG Written = 0UL;
                ULONG Expected = (Rect[2] - Rect[0]) * (Rect[3] - Rect[1]) * (Samples / 2UL);
                for (i = 0UL; i < Depth.Stencil.Bytes; ++i)
                    Written += Stencil[i] == Cmd.StencilRef;
                Bad |= Written != Expected;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D32S8 %lux phase=%lu DB stencil bytes=%lu expected=%lu\n",
                          Samples, Phase, Written, Expected);
            }
            else if (StencilRead)
            {
                ULONG Ref = (SMask & (1UL << Sample)) ? Cmd.StencilRef : Cmd.ClearStencil;
                ULONG Errors = Ps4Gfx7CheckMsaaStencilRect(Output, DstPitch, DstRows, Width, Height,
                                                         Cmd.ClearStencil, Ref, Guard, Rect);
                Bad |= Errors != 0UL;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D32S8 %lux phase=%lu stencil sample=%lu errors=%lu\n",
                          Samples, Phase, Sample, Errors);
            }
            else if (Pass >= ReadStart)
            {
                ULONG FirstBad, Errors;
                ULONG Expected = (ZMask & (1UL << Sample)) ? LoadBits : 0UL;
                Errors = Ps4Gfx7CheckResolveRect(Output, DstPitch, DstRows, Width, Height,
                                                Expected, Guard, Rect, &FirstBad);
                Bad |= Errors != 0UL;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D%lu SRV %lux phase=%lu sample=%lu errors=%lu first=%lu got=%08lx\n",
                          Bpp * 8UL, Samples, Phase, Sample, Errors, FirstBad,
                          Errors ? ((volatile ULONG *)Output)[FirstBad] : 0UL);
            }
        }
        for (i = Depth.Z.Bytes / sizeof(ULONG); i < PlaneReserve / sizeof(ULONG); ++i)
        {
            if (Split && i >= Layout.StencilOffset / sizeof(ULONG) && i < Layout.Bytes / sizeof(ULONG))
                continue;
            GuardErrors += ((volatile ULONG *)Z)[i] != Guard;
        }
        Bad |= GuardErrors != 0UL;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D%lu SRV %lux z_guard_errors=%lu\n", Bpp * 8UL, Samples, GuardErrors);
    }
    if (Bad)
        Status = STATUS_DATA_ERROR;
ReleaseDepthSrv:
    if (!InFlight)
    {
        Ps4Gmc7GttFree(Gfx3d->Gmc, Bo);
        if (Bo->Size != 0)
            Status = STATUS_DEVICE_NOT_READY;
    }
DoneDepthSrv:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

static VOID
Ps4WddmEmitOcclusionReduction(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Code,
    _In_ ULONG Count,
    _In_ BOOLEAN Accumulate,
    _In_ ULONGLONG Src,
    _In_ ULONGLONG Dst,
    _Out_writes_bytes_(PS4_3D_CS_TBL_SIZE) PULONG Table,
    _In_ ULONGLONG TableMc)
{
    const PS4_WDDM_3D_CMD Dispatch = {.DispatchGroups = {1UL, 1UL, 1UL}};
    const ULONG Threads[3] = {1UL, 1UL, 1UL};
    ULONG UserData[PS4_3D_CS_USER_SGPRS] = {0};
    PULONG Target = Table + PS4_3D_CS_TBL_UAV_OFFSET / sizeof(ULONG) + 8UL;

    RtlZeroMemory(Table, PS4_3D_CS_TBL_SIZE);
    UserData[0] = (ULONG)TableMc;
    UserData[1] = (ULONG)(TableMc >> 32);
    UserData[10] = Accumulate ? 1UL : 0UL;
    if (Count != 0UL)
        Ps4Gfx3dBuildBufDesc(Src, Count * sizeof(PS4_3D_OCCLUSION_RESULT), FALSE, UserData + 6);
    Ps4Gfx3dBuildBufDesc(Dst, sizeof(PS4_3D_OCCLUSION_PREDICATE), FALSE, Target);
    Ps4WddmEmitComputeSetup(Ib, Code, PS4_GCN_RSRC1_CS_OCCLUSION_PROBE,
                            Ps4WddmComputeRsrc2(0UL, 0UL), Threads, UserData);
    Ps4WddmEmitDispatch(Ib, &Dispatch, 0ULL, 0ULL, 0ULL);
}

static VOID
Ps4WddmEmitIndexCut(
    _Inout_ PS4_IB_BUILDER *Ib,
    _In_ BOOLEAN D3dDraw,
    _In_ ULONG DrawFlags)
{
    if (!D3dDraw || (DrawFlags & PS4_3D_DRAW_INDEXED) == 0)
        return;

    /* D3D11.3 section 8.12: the maximum index cuts lists as well as strips. */
    Ps4IbSetContextReg(Ib, mmVGT_MULTI_PRIM_IB_RESET_INDX,
                      (DrawFlags & PS4_3D_DRAW_INDEX_32BIT) ? MAXULONG : MAXUSHORT);
    Ps4IbSetContextReg(Ib, mmVGT_MULTI_PRIM_IB_RESET_EN, 1UL);
}

static ULONG
Ps4WddmDrawDbShaderControl(
    _In_ BOOLEAN PsDepthExport,
    _In_ BOOLEAN EarlyDepthStencil,
    _In_ BOOLEAN ExecOnNoop,
    _In_ ULONG DrawFlags)
{
    ULONG Control = PsDepthExport ? CIK_DB_SHADER_Z_EXPORT_ENABLE : CIK_DB_SHADER_EARLY_Z_THEN_LATE_Z;

    if ((DrawFlags & PS4_3D_DRAW_PS_KILL_ENABLE) != 0)
        Control |= CIK_DB_SHADER_KILL_ENABLE;
    if (EarlyDepthStencil)
        Control |= CIK_DB_SHADER_DEPTH_BEFORE_SHADER;
    if (ExecOnNoop)
        Control |= CIK_DB_SHADER_EXEC_ON_NOOP;
    return Control;
}

static BOOLEAN
Ps4WddmBuildPsUavTable(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _Out_writes_(PS4_3D_MAX_CS_UAVS * 8) PULONG Table)
{
    ULONG i;

    RtlZeroMemory(Table, PS4_3D_MAX_CS_UAVS * 32UL);
    for (i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
    {
        const PS4_3D_SRV_BINDING *Uav = &Cmd->CsUavs[i];
        PULONG Desc = Table + i * 8UL;

        if (!Addrs->CsUavs[i])
            continue;
        if (i == 0 || (Addrs->CsUavs[i] & 3ULL) || !Ps4WddmValidPsBufferUav(Uav))
            return FALSE;
        Ps4WddmBuildSrvDesc(Addrs->CsUavs[i], Uav, Desc);
        if (Uav->Flags & PS4_3D_PS_UAV_FLAG_STRUCTURED)
        {
            /* GFX7 NUM_RECORDS counts elements when STRIDE is nonzero. */
            Desc[1] |= Uav->PitchBytes << 16;
            Desc[2] = Uav->Width;
        }
    }
    return TRUE;
}

static VOID
Ps4WddmBuildVsSrvTable(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _Out_writes_bytes_(PS4_3D_VS_SRV_TABLE_BYTES) PULONG Table)
{
    ULONG i;

    RtlZeroMemory(Table, PS4_3D_VS_SRV_TABLE_BYTES);
    for (i = 0; i < PS4_3D_MAX_VS_SRVS; ++i)
    {
        const PS4_3D_SRV_BINDING *Srv = &Cmd->VsSrvs[i];
        PULONG Dim = Table + PS4_3D_VS_SRV_DIM_OFFSET / sizeof(ULONG) + 4UL * i;

        if (Addrs->VsSrvs[i] == 0ULL)
            continue;
        Ps4WddmBuildSrvDesc(Addrs->VsSrvs[i], Srv, Table + 8UL * i);
        Dim[0] = Srv->Width;
        Dim[1] = Srv->Height;
        Dim[2] = Srv->DepthOrArray;
        Dim[3] = Srv->MipLevels;
    }
}

/* The D3D vertex shader, which runs as hardware VS or as ES ahead of a GS. */
static VOID
Ps4WddmVertexStage(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _Out_ PS4_GFX7_STAGE *Stage)
{
    Stage->Address = Addrs->VsCode;
    Stage->Rsrc1 = Cmd->Vs.PgmRsrc1;
    if ((Cmd->DrawFlags & PS4_3D_DRAW_VS_INSTANCED) != 0)
        Stage->Rsrc1 = (Stage->Rsrc1 & ~(3UL << 24)) | (3UL << 24); /* VGPR_COMP_CNT [25:24] = 3 -> v3 = InstanceID */
    else if ((Cmd->Version & PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID) != 0)
        Stage->Rsrc1 = (Stage->Rsrc1 & ~(3UL << 24)) | (2UL << 24); /* v2 = VSPrimID */
    Stage->Rsrc2 = Cmd->Vs.PgmRsrc2;
    if (((Stage->Rsrc2 >> 1) & 0x1FUL) == 0)
        Stage->Rsrc2 |= (PS4_3D_VS_USER_SGPRS << 1);
}

/* The D3D domain shader, which runs as hardware VS or as ES ahead of a GS. */
static VOID
Ps4WddmDomainStage(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _Out_ PS4_GFX7_STAGE *Stage)
{
    const PS4_3D_TESS_DRAW *Tess = Ps4WddmTess(Cmd);

    Stage->Address = Addrs->TessDsCode;
    Stage->Rsrc1 = Tess->Ds.PgmRsrc1;
    Stage->Rsrc2 = Tess->Ds.PgmRsrc2;
}

/* Program address, RSRC1/2 and the 16 USER_DATA SGPRs of the frozen ps4_wddm_3d.h
 * ABI. The VS and ES banks use the same register layout. */
static VOID
Ps4WddmEmitVertexStage(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONG PgmLo,
    _In_ ULONGLONG VsTblMc,
    _In_ const ULONG *VsTbl)
{
    PS4_GFX7_STAGE Stage;
    ULONG i;

    Ps4WddmVertexStage(Cmd, Addrs, &Stage);
    Ps4IbSetShRegSeq(Ib, PgmLo, 4UL + PS4_3D_VS_USER_SGPRS, FALSE);
    Ps4IbWrite(Ib, (ULONG)(Stage.Address >> 8));
    Ps4IbWrite(Ib, (ULONG)(Stage.Address >> 40));
    Ps4IbWrite(Ib, Stage.Rsrc1);
    Ps4IbWrite(Ib, Stage.Rsrc2);
    Ps4IbWrite(Ib, (ULONG)(VsTblMc & 0xFFFFFFFFULL));                /* s0 */
    Ps4IbWrite(Ib, (ULONG)(VsTblMc >> 32));                          /* s1 */
    for (i = 0; i < 4; i++)
        Ps4IbWrite(Ib, VsTbl[PS4_3D_VS_TBL_CB_OFFSET / 4UL + i]);    /* s[2:5] */
    for (i = 0; i < 4; i++)
        Ps4IbWrite(Ib, VsTbl[PS4_3D_VS_TBL_VB_OFFSET / 4UL + i]);    /* s[6:9] */
    Ps4IbWrite(Ib, (Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) != 0 ?
               (ULONG)Cmd->BaseVertexLocation : Cmd->StartVertexOrIndex); /* s10 */
    Ps4IbWrite(Ib, Cmd->StartInstanceLocation);                      /* s11 */
    for (i = 0; i < 4; i++)
        Ps4IbWrite(Ib, Cmd->Vbs[i].Stride);                          /* s[12:15] */
}

/* Replaces the hardware VS with the copy shader and enables ES and GS. EsTbl is the table
 * that the ES reads: that of the vertex shader or of the domain shader. */
static BOOLEAN
Ps4WddmEmitGeometryDraw(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ const PS4_3D_POINT_GS_DRAW *Geometry,
    _In_ ULONG InputVertices,
    _In_ ULONG Instances,
    _In_ ULONGLONG GsTable,
    _In_ ULONGLONG VsTblMc,
    _Inout_ PULONG EsTbl)
{
    PS4_GFX7_STAGE Es, Gs, GsCopyVs;

    if (Addrs->VsCode == 0ULL || Addrs->GsCode == 0ULL ||
        Addrs->GsCopyVsCode == 0ULL || Addrs->PointGsRing == 0ULL)
        return FALSE;
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
        Ps4WddmDomainStage(Cmd, Addrs, &Es);
    else
        Ps4WddmVertexStage(Cmd, Addrs, &Es);
    Gs.Address = Addrs->GsCode;
    Gs.Rsrc1 = Geometry->Gs.PgmRsrc1;
    Gs.Rsrc2 = Geometry->Gs.PgmRsrc2;
    GsCopyVs.Address = Addrs->GsCopyVsCode;
    GsCopyVs.Rsrc1 = Geometry->GsCopyVs.PgmRsrc1;
    GsCopyVs.Rsrc2 = Geometry->GsCopyVs.PgmRsrc2;
    Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_ES, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
    Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_GS, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
    if (Geometry->OutputPrimitive == 1UL)
        Ps4IbSetContextReg(Ib, mmPA_SU_LINE_CNTL, CIK_LINE_WIDTH_ONE_PIXEL);
    return Ps4Gfx7EmitGeometryGsPipeline(
        Ib, &Es, &Gs, &GsCopyVs, InputVertices,
        Geometry->EsItemDwords, Geometry->GsVertexDwords,
        Geometry->MaxVertices, Instances, Geometry->OutputPrimitive,
        Addrs->PointGsRing, Geometry->RingBytes, GsTable, VsTblMc,
        EsTbl + PS4_3D_VS_SO_DESC_OFFSET / sizeof(ULONG));
}

static ULONG
Ps4WddmPsTableCbOffset(_In_ ULONG Slot)
{
    return Slot < 4UL ? PS4_3D_PS_TBL_CB_OFFSET + Slot * 16UL
                      : PS4_3D_PS_TBL_CB_EXT_OFFSET + (Slot - 4UL) * 16UL;
}

static ULONG
Ps4WddmPsTableSamplerOffset(_In_ ULONG Slot)
{
    return Slot < 4UL ? PS4_3D_PS_TBL_SAMP_OFFSET + Slot * 16UL
                      : PS4_3D_PS_TBL_SAMP_EXT_OFFSET + (Slot - 4UL) * 16UL;
}

static ULONG
Ps4WddmPsTableSrvOffset(_In_ ULONG Slot)
{
    return Slot < 8UL ? PS4_3D_PS_TBL_SRV_OFFSET + Slot * 32UL
                      : PS4_3D_PS_TBL_SRV_EXT_OFFSET + (Slot - 8UL) * 32UL;
}

static ULONG
Ps4WddmPsTableDimOffset(_In_ ULONG Slot)
{
    return Slot < 8UL ? PS4_3D_PS_TBL_DIM_OFFSET + Slot * 16UL
                      : PS4_3D_PS_TBL_DIM_EXT_OFFSET + (Slot - 8UL) * 16UL;
}

static VOID
Ps4WddmBuildSrvDims(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ BOOLEAN Compute,
    _Out_writes_(4) PULONG Dim)
{
    ULONG SrvDim = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags);
    ULONG DepthOrArray = Srv->DepthOrArray ? Srv->DepthOrArray : 1UL;
    /* A native mip view gives the size of level 0 of the resource. */
    ULONG First = (Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL ? PS4_3D_SRV_MIP2D_FIRST(Srv->Flags) : 0UL;

    if (Compute && (Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
    {
        Dim[0] = Srv->Width ? Srv->Width : Srv->ByteSize / 4UL;
        Dim[1] = 1UL;
        Dim[2] = 1UL;
        Dim[3] = Srv->PitchBytes ? Srv->PitchBytes : 4UL;
        return;
    }
    if (SrvDim == PS4_3D_SRV_DIM_3D)
        DepthOrArray = max(1UL, DepthOrArray >> First);
    Dim[0] = First != 0UL ? max(1UL, Srv->Width >> First) : Srv->Width;
    Dim[1] = SrvDim == PS4_3D_SRV_DIM_1D_ARRAY ? DepthOrArray :
             First != 0UL ? max(1UL, Srv->Height >> First) : Srv->Height;
    Dim[2] = SrvDim == PS4_3D_SRV_DIM_CUBE ? (DepthOrArray >= 6UL ? DepthOrArray / 6UL : 1UL) :
                                             DepthOrArray;
    Dim[3] = Srv->MipLevels ? Srv->MipLevels : 1UL;
}

/* Draw slot offsets of the SRV slots that an extension section may fill. */
static BOOLEAN
Ps4WddmExtSrvOffsets(
    _In_ ULONG Stage,
    _In_ ULONG Slot,
    _Out_ PULONG DescOffset,
    _Out_ PULONG DimOffset)
{
    ULONG Table, Block;

    if (Slot >= PS4_3D_SRV_SLOTS)
        return FALSE;
    switch (Stage)
    {
        case PS4_3D_EXT_STAGE_VS:
            if (Slot < PS4_3D_SRV_BASE_SLOTS)
            {
                Table = PS4_3D_SRV_EXT_VS_FRAME + PS4_WDDM_3D_SLOT_PS_TBL_OFF;
                break;
            }
            Block = PS4_3D_SRV_EXT_VS_FRAME + PS4_3D_VS_TBL_SRV_BLOCK;
            goto InBlock;
        case PS4_3D_EXT_STAGE_GS:
            if (Slot < PS4_3D_SRV_BASE_SLOTS)
            {
                Table = PS4_3D_GS_TBL_OFFSET;
                break;
            }
            Block = PS4_3D_GS_TBL_OFFSET + PS4_3D_GS_TBL_SRV_BLOCK;
            goto InBlock;
        case PS4_3D_EXT_STAGE_HS:
            if (Slot < PS4_3D_SRV_BASE_SLOTS)
            {
                Table = PS4_3D_TESS_HS_TBL_OFFSET;
                break;
            }
            Block = PS4_3D_TESS_HS_TBL_OFFSET + PS4_3D_HS_TBL_SRV_BLOCK;
            goto InBlock;
        case PS4_3D_EXT_STAGE_DS:
            if (Slot < PS4_3D_SRV_BASE_SLOTS)
            {
                Table = PS4_3D_TESS_DS_TBL_OFFSET + PS4_WDDM_3D_SLOT_PS_TBL_OFF;
                break;
            }
            Block = PS4_3D_TESS_DS_TBL_OFFSET + PS4_3D_VS_TBL_SRV_BLOCK;
            goto InBlock;
        case PS4_3D_EXT_STAGE_PS:
            Block = PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SRV_BLOCK;
            goto InBlock;
        case PS4_3D_EXT_STAGE_CS:
            Block = PS4_WDDM_3D_SLOT_CS_TBL_OFF + PS4_3D_CS_TBL_SRV_BLOCK;
            goto InBlock;
        default:
            return FALSE;
    }
    *DescOffset = Table + Ps4WddmPsTableSrvOffset(Slot);
    *DimOffset = Table + Ps4WddmPsTableDimOffset(Slot);
    return TRUE;

InBlock:
    if (Slot < PS4_3D_SRV_BASE_SLOTS)
        return FALSE;
    *DescOffset = PS4_3D_SRV_BLOCK_DESC(Block, Slot);
    *DimOffset = PS4_3D_SRV_BLOCK_DIM(Block, Slot);
    return TRUE;
}

BOOLEAN
Ps4Gfx3dExtSrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes)
{
    PS4_WDDM_IMG_FMT Format;
    ULONG Dim = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags);
    ULONG Slices = Srv->DepthOrArray ? Srv->DepthOrArray : 1UL;
    ULONG Elements, Rows, PitchElements;
    ULONGLONG Span;
    BOOLEAN Tiled;

    if (Ps4WddmIsMsaaSrv(Srv))
        return FALSE;
    if ((Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
    {
        /* Both buffer descriptors end at ByteSize. */
        *Bytes = Srv->ByteSize;
        return Srv->ByteSize != 0UL &&
               (Srv->Flags & ~(PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER)) == 0UL;
    }
    if (!Ps4WddmValidResourceMinLod(Srv))
        return FALSE;
    if (Srv->Format == PS4_3D_FMT_S8_UINT_IN_Y)
        return Ps4Gfx3dStencilSrvSpan(Srv, Bytes);
    if ((Srv->Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
        return Ps4Gfx3dBcTiledSrvSpan(Cmd, Srv, Bytes);
    if ((Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL)
        return Ps4Gfx3dNativeMip2dSrvSpan(Srv, Bytes);
    if ((Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
        return Dim != PS4_3D_SRV_DIM_3D && Ps4Gfx3dNativeMipsSrvSpan(Srv, Bytes);

    /* Volumes need the mip tables, which only the base slots have. */
    if ((Srv->Flags & ~(PS4_3D_SRV_FLAG_DIM_MASK | PS4_3D_SRV_FLAG_DEPTH_1D_TILED |
                        PS4_3D_SRV_FLAG_LUMINANCE | PS4_3D_SRV_MIP2D_MINLOD_MASK)) != 0UL ||
        Dim == PS4_3D_SRV_DIM_3D || Dim > PS4_3D_SRV_DIM_CUBE ||
        (Dim == PS4_3D_SRV_DIM_CUBE && Slices < 6UL) || Slices > 2048UL * 6UL ||
        Srv->Width == 0UL || Srv->Width > PS4_WDDM_RASTER_MAX_DIM ||
        Srv->Height == 0UL || Srv->Height > PS4_WDDM_RASTER_MAX_DIM ||
        !Ps4WddmMapImgFormat(Srv->Format, &Format) || Format.Bpp == 0UL ||
        Srv->PitchBytes % Format.Bpp != 0UL)
        return FALSE;

    Tiled = Format.Depth1dTiled || (Srv->Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL;
    Elements = Format.BlockCompressed ? (Srv->Width + 3UL) / 4UL : Srv->Width;
    Rows = Format.BlockCompressed ? (Srv->Height + 3UL) / 4UL : Srv->Height;
    PitchElements = Srv->PitchBytes / Format.Bpp;
    /* The descriptor holds the pitch in texels, 14 bits wide. */
    if (PitchElements < Elements ||
        PitchElements > PS4_WDDM_RASTER_MAX_DIM / (Format.BlockCompressed ? 4UL : 1UL) ||
        (Tiled && Format.BlockCompressed) ||
        /* LINEAR_ALIGNED and tiled surfaces have a 256-byte pitch granularity. */
        ((Tiled || (PitchElements & 63UL) == 0UL) && (Srv->PitchBytes & 255UL) != 0UL))
        return FALSE;
    if (Tiled)
        Rows = (Rows + 7UL) & ~7UL;

    Span = (ULONGLONG)Srv->PitchBytes * Rows * Slices;
    *Bytes = max(Span, (ULONGLONG)Srv->ByteSize);
    return TRUE;
}

VOID
Ps4Gfx3dResetExtSrvTables(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Inout_updates_bytes_(PS4_3D_TESS_TBL_END) PVOID SlotCpuBase)
{
    PUCHAR Slot = SlotCpuBase;

    if (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_PS) || Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_CS))
        RtlZeroMemory(Slot + PS4_3D_SRV_EXT_BASE, PS4_3D_SRV_EXT_BLOCK_BYTES);
    if (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_GS))
        RtlZeroMemory(Slot + PS4_3D_SRV_EXT_GS_BASE, PS4_3D_SRV_EXT_BLOCK_BYTES);
    if (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_HS))
        RtlZeroMemory(Slot + PS4_3D_TESS_HS_BLOCK, PS4_3D_SRV_EXT_BLOCK_BYTES);
    if (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_DS))
        RtlZeroMemory(Slot + PS4_3D_TESS_DS_BLOCK, PS4_3D_SRV_EXT_BLOCK_BYTES);
    if (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_VS))
    {
        /* The builder has already filled the VS table and the VB extension. */
        RtlZeroMemory(Slot + PS4_3D_SRV_EXT_VS_FRAME + PS4_WDDM_3D_SLOT_PS_TBL_OFF,
                      PS4_3D_VS_TBL_VB_EXT_OFFSET - PS4_WDDM_3D_SLOT_PS_TBL_OFF);
        RtlZeroMemory(Slot + PS4_3D_SRV_EXT_VS_FRAME + PS4_3D_VS_TBL_SRV_BLOCK,
                      PS4_3D_SRV_EXT_BLOCK_BYTES);
    }
}

BOOLEAN
Ps4Gfx3dWriteExtSrv(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG Stage,
    _In_ ULONG Slot,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONGLONG McAddr,
    _In_ BOOLEAN Msaa,
    _Inout_updates_bytes_(PS4_3D_TESS_TBL_END) PVOID SlotCpuBase)
{
    /* Image descriptors drop the low 8 address bits. */
    const ULONGLONG AlignMask = (Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) == 0UL ? 255ULL :
                                (Srv->Flags & PS4_3D_SRV_FLAG_TYPED_BUFFER) == 0UL ? 3ULL : 0ULL;
    ULONG Desc[8], Dim[4], DescOffset, DimOffset;

    if ((McAddr & AlignMask) != 0ULL || PS4_3D_SRV_IS_VOLUME(Srv->Flags) ||
        !Ps4WddmExtSrvOffsets(Stage, Slot, &DescOffset, &DimOffset) ||
        !Ps4Gfx3dBuildSrvBindingDesc(Gfx3d, Cmd, Srv, McAddr, Msaa, Desc))
        return FALSE;
    Ps4WddmBuildSrvDims(Srv, Stage == PS4_3D_EXT_STAGE_CS, Dim);
    if (!Msaa && (Srv->Flags & (PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_NATIVE_MIP2D)) ==
                     PS4_3D_SRV_FLAG_NATIVE_MIP2D)
        Ps4WddmSetNativeMip2d(Srv, Desc, Dim);
    RtlCopyMemory((PUCHAR)SlotCpuBase + DescOffset, Desc, sizeof(Desc));
    RtlCopyMemory((PUCHAR)SlotCpuBase + DimOffset, Dim, sizeof(Dim));
    return TRUE;
}

static ULONG
Ps4WddmVsTableCbOffset(_In_ ULONG Slot)
{
    return Slot < 4UL ? PS4_3D_VS_TBL_CB_OFFSET + Slot * 16UL
                      : PS4_3D_VS_TBL_CB_EXT_OFFSET + (Slot - 4UL) * 16UL;
}

/* Copies the descriptors the map selects out of the finished VS and PS tables. A
 * DomainTable has CBs and samplers like a VS table and the SRVs of a PS table behind it. */
static VOID
Ps4WddmBuildMappedTable(
    _In_ const PS4_3D_GS_BINDING_MAP *Map,
    _In_ const UCHAR *VsTbl,
    _In_ const UCHAR *PsTbl,
    _In_ BOOLEAN DomainTable,
    _Out_ PUCHAR Tbl)
{
    const PUCHAR SrvTbl = Tbl + (DomainTable ? PS4_WDDM_3D_SLOT_PS_TBL_OFF : 0UL);
    ULONG i, Source;

    RtlZeroMemory(Tbl, (ULONG)(SrvTbl - Tbl) + PS4_3D_PS_TBL_SIZE);
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
    {
        Source = Map->Cbs[i];
        if (Source == PS4_3D_GS_BINDING_UNUSED)
            continue;
        RtlCopyMemory(Tbl + (DomainTable ? Ps4WddmVsTableCbOffset(i) : Ps4WddmPsTableCbOffset(i)),
                      Source >= PS4_3D_MAX_VS_CBS ?
                          PsTbl + Ps4WddmPsTableCbOffset(Source - PS4_3D_MAX_VS_CBS) :
                          VsTbl + Ps4WddmVsTableCbOffset(Source),
                      16);
    }
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        Source = Map->Samplers[i];
        if (Source == PS4_3D_GS_BINDING_UNUSED)
            continue;
        RtlCopyMemory(Tbl + (DomainTable ? PS4_3D_VS_TBL_SAMP_OFFSET + i * 16UL :
                                           Ps4WddmPsTableSamplerOffset(i)),
                      Source >= PS4_3D_MAX_PS_SAMPLERS ?
                          PsTbl + Ps4WddmPsTableSamplerOffset(Source - PS4_3D_MAX_PS_SAMPLERS) :
                          VsTbl + PS4_3D_VS_TBL_SAMP_OFFSET + Source * 16UL,
                      16);
    }
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        Source = Map->Srvs[i];
        if (Source == PS4_3D_GS_BINDING_UNUSED)
            continue;
        RtlCopyMemory(SrvTbl + Ps4WddmPsTableSrvOffset(i),
                      PsTbl + Ps4WddmPsTableSrvOffset(Source), 32);
        RtlCopyMemory(SrvTbl + Ps4WddmPsTableDimOffset(i),
                      PsTbl + Ps4WddmPsTableDimOffset(Source), 16);
    }
}

/* The mip descriptors of the volumes that a hull or domain shader reads. */
static BOOLEAN
Ps4WddmBuildMappedVolumes(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ const PS4_3D_GS_BINDING_MAP *Map,
    _Out_ PULONG Tbl)
{
    ULONGLONG Span;
    ULONG i;

    RtlZeroMemory(Tbl, PS4_3D_VOLUME_TABLE_SIZE);
    for (i = 0; i < PS4_3D_MAX_VOLUME_SRVS; ++i)
    {
        const ULONG Source = Map->Srvs[i];

        if (Source != PS4_3D_GS_BINDING_UNUSED && Addrs->PsSrvs[Source] != 0ULL &&
            PS4_3D_SRV_IS_VOLUME(Cmd->PsSrvs[Source].Flags) &&
            !Ps4WddmVolumeSrvLayout(&Cmd->PsSrvs[Source], Addrs->PsSrvs[Source],
                                    Tbl + i * (PS4_3D_VOLUME_SRV_SIZE / sizeof(ULONG)), &Span))
            return FALSE;
    }
    return TRUE;
}

static BOOLEAN
Ps4Gfx3dEmitPointGsDraw(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONGLONG GsTable,
    _In_ ULONGLONG VsTblMc,
    _Inout_ PULONG EsTbl)
{
    if (Ib == NULL || Cmd == NULL || Addrs == NULL || EsTbl == NULL ||
        !Ps4WddmValidPointGsDraw(Cmd))
        return FALSE;
    return Ps4WddmEmitGeometryDraw(Ib, Cmd, Addrs, &Cmd->PointGs,
                                   Ps4WddmPointGsInputVertices(Cmd),
                                   Ps4WddmPointGsInstances(Cmd), GsTable, VsTblMc, EsTbl);
}

static BOOLEAN
Ps4Gfx3dEmitGsSoDraw(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONGLONG GsTable,
    _In_ ULONGLONG VsTblMc,
    _Inout_ PULONG EsTbl)
{
    if (Ib == NULL || Cmd == NULL || Addrs == NULL || EsTbl == NULL ||
        !PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) || !Cmd->GsSo.Geometry.MaxVertices)
        return FALSE;
    return Ps4WddmEmitGeometryDraw(Ib, Cmd, Addrs, &Cmd->GsSo.Geometry,
                                   Cmd->GsSo.Geometry.InputVertices,
                                   Cmd->GsSo.Geometry.Instances ?
                                       Cmd->GsSo.Geometry.Instances : 1UL,
                                   GsTable, VsTblMc, EsTbl);
}

/* The vertex shader of the record runs as LS, with the user SGPRs of a VS. */
static BOOLEAN
Ps4Gfx3dEmitTessDraw(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONGLONG PsTblMc,
    _In_ ULONGLONG VsTblMc,
    _In_ const ULONG *VsTbl,
    _In_ const UCHAR *Slot,
    _In_ ULONGLONG SlotMc)
{
    const PS4_3D_TESS_DRAW *Tess = Ps4WddmTess(Cmd);
    PS4_GFX7_STAGE Ls;
    PS4_GFX7_TESS_DRAW Draw = {0};

    Draw.Hs.Address = Addrs->TessHsCode;
    Draw.Hs.Rsrc1 = Tess->Hs.PgmRsrc1;
    Draw.Hs.Rsrc2 = Tess->Hs.PgmRsrc2;
    Ps4WddmDomainStage(Cmd, Addrs, &Draw.Ds);
    Draw.Geometry = Ps4WddmTessHasGs(Cmd) != 0;
    Draw.RingMc = Addrs->TessRing;
    Draw.InputPoints = Ps4WddmTessInputPoints(Cmd);
    Draw.OutputPoints = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_OUTPUT_CP_SHIFT, 0x3FUL);
    Draw.Domain = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_DOMAIN_SHIFT, 0xFUL);
    Draw.Partitioning = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_PARTITION_SHIFT, 0xFUL);
    Draw.Topology = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_TOPOLOGY_SHIFT, 0xFUL);
    Draw.LdsBytesPerPatch = Tess->LdsBytesPerPatch;
    Draw.OffchipBytesPerPatch = Tess->OffchipBytesPerPatch;
    Draw.UsesPrimitiveId = (Tess->Flags & PS4_3D_TESS_USES_PRIMITIVE_ID) != 0UL;
    Draw.Instanced = (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) != 0UL || Cmd->InstanceCount > 1UL;
    Ps4WddmVertexStage(Cmd, Addrs, &Ls);
    Ps4WddmEmitVertexStage(Ib, Cmd, Addrs, PS4_GFX7_REG_PGM_LO_LS, VsTblMc, VsTbl);
    /* The tables of the other stages stand in for a stage that reads no resource. Both
     * table layouts begin with the V# of b0, which the stage takes in its user SGPRs. */
    Draw.HsTableMc = PsTblMc;
    Draw.DsTableMc = VsTblMc;
    if ((Tess->Flags & PS4_3D_TESS_HS_TABLE) != 0UL)
    {
        Draw.HsTableMc = SlotMc + PS4_3D_TESS_HS_TBL_OFFSET;
        RtlCopyMemory(Draw.HsCb0, Slot + PS4_3D_TESS_HS_TBL_OFFSET, sizeof(Draw.HsCb0));
    }
    if ((Tess->Flags & PS4_3D_TESS_DS_TABLE) != 0UL)
    {
        Draw.DsTableMc = SlotMc + PS4_3D_TESS_DS_TBL_OFFSET;
        RtlCopyMemory(Draw.DsCb0, Slot + PS4_3D_TESS_DS_TBL_OFFSET, sizeof(Draw.DsCb0));
    }
    return Ps4Gfx7EmitTessellationPipeline(Ib, &Ls, &Draw);
}

/*
 * Every stage finds the V# of the scratch ring in the table that it receives,
 * so the tables have to be complete by now. A shader without a table of its own
 * gets that of the VS or PS.
 */
static VOID
Ps4WddmBuildScratchDescs(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONGLONG RingMc,
    _Inout_updates_bytes_(PS4_3D_SRV_EXT_END) PUCHAR Slot)
{
    ULONG Desc[4];

    Ps4Gfx7BuildScratchDesc(RingMc, Desc);
    if (Cmd->Op == PS4_3D_OP_DISPATCH)
    {
        RtlCopyMemory(Slot + PS4_WDDM_3D_SLOT_CS_TBL_OFF + PS4_3D_CS_TBL_SCRATCH, Desc, sizeof(Desc));
        return;
    }
    RtlCopyMemory(Slot + PS4_WDDM_3D_SLOT_VS_TBL_OFF + PS4_3D_VS_TBL_SCRATCH, Desc, sizeof(Desc));
    if (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_VS))
        RtlCopyMemory(Slot + PS4_3D_SRV_EXT_VS_FRAME + PS4_3D_VS_TBL_SCRATCH, Desc, sizeof(Desc));
    RtlCopyMemory(Slot + PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SCRATCH, Desc, sizeof(Desc));
    if (Ps4WddmDrawUsesGsTable(Cmd))
        RtlCopyMemory(Slot + PS4_3D_GS_TBL_OFFSET + PS4_3D_PS_TBL_SCRATCH, Desc, sizeof(Desc));
    if (Ps4WddmDrawUsesTessTables(Cmd))
    {
        RtlCopyMemory(Slot + PS4_3D_TESS_HS_TBL_OFFSET + PS4_3D_PS_TBL_SCRATCH, Desc, sizeof(Desc));
        RtlCopyMemory(Slot + PS4_3D_TESS_DS_TBL_OFFSET + PS4_3D_VS_TBL_SCRATCH, Desc, sizeof(Desc));
    }
}

/*
 * The ring size must not change while a wave uses the ring. A vertex wave can
 * outlive the pixel flush that ends every draw, and dispatches share the ring.
 */
static VOID
Ps4WddmEmitScratchRing(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ const PS4_3D_SRV_BINDING *Ring,
    _In_ BOOLEAN Compute)
{
    Ps4IbEventWrite(Ib, PM4_EVENT_VS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
    Ps4IbEventWrite(Ib, PM4_EVENT_PS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
    Ps4IbEventWrite(Ib, PM4_EVENT_CS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
    if (Compute)
    {
        Ps4IbSetShReg(Ib, PS4_GFX7_REG_COMPUTE_TMPRING_SIZE, Ps4Gfx7ScratchTmpring(Ring), TRUE);
        return;
    }
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_SPI_TMPRING_SIZE, Ps4Gfx7ScratchTmpring(Ring));
    /* A vertex wave that waits for parameter space must not hold a ring slot. */
    Ps4IbSetShReg(Ib, PS4_GFX7_REG_LATE_ALLOC_VS, 0UL, FALSE);
}

NTSTATUS
Ps4Gfx3dBuildWddmCmdIb(
    _In_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ BOOLEAN D3dDraw,
    _Out_writes_bytes_(SlotSizeBytes) PVOID SlotCpuBase,
    _In_ ULONGLONG SlotMcBase,
    _In_ ULONG SlotSizeBytes,
    _Out_ PULONGLONG OutIbMcAddr,
    _Out_ PULONG OutIbDwords)
{
    PUCHAR SlotBytes;
    PULONG IbCpu;
    ULONGLONG IbMcAddr;
    ULONG MaxIbDwords;
    ULONG IbOffset = PS4_WDDM_3D_SLOT_IB_OFF;
    ULONG IbEnd = SlotSizeBytes;
    PULONG VolumeMips = NULL;
    PULONG BorderTable = NULL;
    ULONGLONG BorderMc = 0ULL;
    PS4_IB_BUILDER Ib;
    ULONG ScissorTl;
    ULONG ScissorBr;
    ULONG i;
    ULONG ResourcePredicateLength = 0UL;
    BOOLEAN PredicateResource;
    ULONGLONG PipelineStats = 0ULL;
    const PS4_3D_SRV_BINDING *ScratchRing;

    if (OutIbMcAddr != NULL)
        *OutIbMcAddr = 0ULL;
    if (OutIbDwords != NULL)
        *OutIbDwords = 0UL;

    if (Gfx3d == NULL || !Gfx3d->Initialized || Gfx3d->Gmc == NULL ||
        Cmd == NULL || Addrs == NULL || SlotCpuBase == NULL ||
        SlotMcBase == 0ULL || (SlotMcBase & 0xFFULL) != 0ULL ||
        SlotSizeBytes < PS4_WDDM_3D_SLOT_MIN_BYTES ||
        OutIbMcAddr == NULL || OutIbDwords == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if ((PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) &&
         !Ps4WddmGeometryGsQualified(Cmd, Gfx3d->PointGsProbePassed,
                                     Gfx3d->GeometryGsProbePassed || Addrs->ProbeGeometryGs)) ||
        (Ps4WddmDrawUsesGsTable(Cmd) && !Gfx3d->GeometryGsProbePassed && !Addrs->ProbeGeometryGs) ||
        (Ps4WddmDrawUsesGsStreams(Cmd) && !Gfx3d->GsSoProbePassed && !Addrs->ProbeGeometryGs) ||
        ((Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0UL &&
         (!PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) ||
          (!Gfx3d->SoStatsProbePassed && !Addrs->ProbeSoStats))) ||
        (PS4_WDDM_3D_CMD_HAS_TESS(Cmd) && !Addrs->ProbeTess &&
         !Ps4WddmTessQualified(Cmd, Gfx3d->TessProbePassed, Gfx3d->TessGsProbePassed)))
        return STATUS_NOT_SUPPORTED;

    if ((Cmd->Version & PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS) != 0UL)
    {
        if (!PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd) ||
            (Cmd->Op == PS4_3D_OP_DRAW && !D3dDraw) ||
            !Ps4WddmValidPipelineStatsAddress(Addrs->Src))
            return STATUS_INVALID_PARAMETER;
        PipelineStats = Addrs->Src;
    }

    ScratchRing = Ps4WddmScratchRing(Cmd);
    if (ScratchRing != NULL && !Gfx3d->ShaderScratchEnabled)
        return STATUS_NOT_SUPPORTED;
    if (ScratchRing != NULL && Addrs->Scratch == 0ULL)
        return STATUS_INVALID_PARAMETER;

    SlotBytes = (PUCHAR)SlotCpuBase;
    if (PS4_WDDM_3D_CMD_HAS_PS_UAVS(Cmd))
    {
        if (!Gfx3d->ExperimentalPsUavsEnabled)
            return STATUS_NOT_SUPPORTED;
        if (!D3dDraw || !Addrs->Rtv || Addrs->Dsv || !Addrs->VsCode || !Addrs->PsCode ||
            Addrs->Mrt || Addrs->ProbeMsaa || Addrs->MsaaSrvMask ||
            (Cmd->DrawFlags & (PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDIRECT |
                               PS4_3D_DRAW_OCCLUSION | PS4_3D_DRAW_PS_DEPTH_EXPORT)))
            return STATUS_INVALID_PARAMETER;
        IbOffset = PS4_WDDM_3D_SLOT_PS_UAV_IB_OFF;
        if (SlotSizeBytes < IbOffset + PS4_WDDM_3D_SLOT_MIN_BYTES)
            return STATUS_BUFFER_TOO_SMALL;
        if (!Ps4WddmBuildPsUavTable(Cmd, Addrs, (PULONG)(SlotBytes + PS4_WDDM_3D_SLOT_PS_UAV_OFF)))
            return STATUS_INVALID_PARAMETER;
    }
    else if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
    {
        if (!Gfx3d->SeparateVsSrvsProbePassed && !Addrs->ProbeSeparateVsSrvs)
            return STATUS_NOT_SUPPORTED;
        if (!D3dDraw || Addrs->Rtv == 0ULL || Addrs->VsCode == 0ULL || Addrs->PsCode == 0ULL ||
            Addrs->Mrt != NULL || Addrs->ProbeMsaa != NULL)
            return STATUS_INVALID_PARAMETER;
        IbOffset = PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF;
        if (SlotSizeBytes < IbOffset + PS4_WDDM_3D_SLOT_MIN_BYTES)
            return STATUS_BUFFER_TOO_SMALL;
        Ps4WddmBuildVsSrvTable(Cmd, Addrs, (PULONG)(SlotBytes + PS4_3D_VS_SRV_TABLE_OFFSET));
    }
    else if (PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd))
    {
        IbOffset = PS4_WDDM_3D_SLOT_VOLUME_IB_OFF;
        if (SlotSizeBytes < IbOffset + PS4_WDDM_3D_SLOT_MIN_BYTES)
            return STATUS_BUFFER_TOO_SMALL;
        VolumeMips = (PULONG)(SlotBytes + PS4_WDDM_3D_SLOT_VOLUME_DATA_OFF);
        RtlZeroMemory(VolumeMips, PS4_3D_VOLUME_TABLE_SIZE);
    }
    if (PS4_WDDM_3D_CMD_HAS_EXT(Cmd) || Ps4WddmDrawUsesTessTables(Cmd))
    {
        /* The caller fills the SRV tables of the extension in this gap. */
        IbOffset = !Ps4WddmDrawUsesTessTables(Cmd) ? PS4_3D_SRV_EXT_END :
                   VolumeMips != NULL ? PS4_3D_TESS_VOLUME_END : PS4_3D_TESS_TBL_END;
        if (SlotSizeBytes < IbOffset + PS4_WDDM_3D_SLOT_MIN_BYTES)
            return STATUS_BUFFER_TOO_SMALL;
    }
    if ((D3dDraw && Cmd->Op == PS4_3D_OP_DRAW) || Cmd->Op == PS4_3D_OP_DISPATCH)
    {
        for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
        {
            if (Ps4WddmSamplerNeedsBorderTable(&Cmd->PsSamplers[i]) ||
                (Cmd->Op == PS4_3D_OP_DRAW &&
                 Ps4WddmSamplerNeedsBorderTable(&Cmd->VsSamplers[i])))
            {
                IbEnd = (SlotSizeBytes & ~(PS4_WDDM_BORDER_TABLE_ALIGN - 1UL)) -
                        PS4_WDDM_BORDER_TABLE_BYTES;
                if (IbEnd <= IbOffset)
                    return STATUS_BUFFER_TOO_SMALL;
                BorderTable = (PULONG)(SlotBytes + IbEnd);
                BorderMc = SlotMcBase + IbEnd;
                RtlZeroMemory(BorderTable, PS4_WDDM_BORDER_TABLE_BYTES);
                break;
            }
        }
    }
    IbCpu = (PULONG)(SlotBytes + IbOffset);
    IbMcAddr = SlotMcBase + IbOffset;
    MaxIbDwords = (IbEnd - IbOffset) / (ULONG)sizeof(ULONG);
    Ps4IbInit(&Ib, IbCpu, MaxIbDwords);
    PredicateResource = PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) &&
                        PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd);
    if (PredicateResource && Cmd->Op != PS4_3D_OP_RESOLVE_RGBA8)
    {
        if (!Ps4ValidPredicateAddress(Addrs->Predicate))
            return STATUS_INVALID_ADDRESS;
        ResourcePredicateLength = Ps4IbBeginPredicate(&Ib, Addrs->Predicate);
    }

    switch (Cmd->Op)
    {
        case PS4_3D_OP_TIMESTAMP:
            if (!Ps4WddmEmitTimestamp(&Ib, Addrs->Dst))
                return STATUS_INVALID_ADDRESS;
            break;

        case PS4_3D_OP_RESOLVE_RGBA8:
            return Ps4Gfx3dBuildWddmResolveIb(Gfx3d, Cmd, Addrs, SlotCpuBase, SlotSizeBytes,
                                             SlotMcBase, OutIbMcAddr, OutIbDwords);

        case PS4_3D_OP_COPY_MSAA_RGBA8:
        {
            if (Ps4WddmIsMsaaDepthFormat(Cmd->CopyFormat))
            {
                if (!Ps4Gfx3dMsaaCopyDepth(&Ib, Cmd, Addrs))
                    return STATUS_INVALID_ADDRESS;
            }
            else
            {
                PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
                ULONGLONG Src, Dst;
                NTSTATUS Status = Ps4Gfx3dMsaaTransferAddresses(Cmd, Addrs, &Layout, &Src, &Dst);
                if (!NT_SUCCESS(Status))
                    return Status;
                Ps4Gfx7EmitLinearDma(&Ib, Src, Dst, Layout.Color.Bytes);
            }
            Ps4IbSurfaceSync(&Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA);
            break;
        }

        case PS4_3D_OP_REDUCE_OCCLUSION:
            if ((Cmd->CopyHeight & ~PS4_3D_OCCLUSION_REDUCE_ACCUMULATE) ||
                !Ps4WddmOcclusionReduceAddressesValid(Cmd->CopyWidth, Addrs->Src, Addrs->Dst))
                return STATUS_INVALID_ADDRESS;
            Ps4WddmEmitOcclusionReduction(&Ib, Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_OCCLUSION_PROBE_OFFSET,
                                          Cmd->CopyWidth, Cmd->CopyHeight != 0UL,
                                          Addrs->Src, Addrs->Dst, (PULONG)SlotBytes, SlotMcBase);
            break;

        case PS4_3D_OP_COPY_LINEAR:
            if (!PredicateResource)
                return STATUS_NOT_SUPPORTED;
            if (!Ps4Gfx7LinearDmaValid(Addrs->Src, Addrs->Dst, Cmd->CopyWidth))
                return STATUS_INVALID_ADDRESS;
            if (Addrs->Src == Addrs->Dst)
                return STATUS_SUCCESS;
            Ps4Gfx7EmitLinearDma(&Ib, Addrs->Src, Addrs->Dst, Cmd->CopyWidth);
            Ps4IbSurfaceSync(&Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA);
            break;

        case PS4_3D_OP_CLEAR_RTV:
        {
            PPS4GPU_VERTEX Verts = (PPS4GPU_VERTEX)(SlotBytes + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
            ULONGLONG VertsMc = SlotMcBase + PS4_WDDM_3D_SLOT_SCRATCH_OFF;
            ULONG VbDesc[4];
            ULONG TargetW = Cmd->RtvWidth;
            ULONG TargetH = Cmd->RtvHeight;
            ULONG Export = CIK_SPI_SHADER_32_ABGR, Packed[4], PackedCount = 0UL;
            ULONGLONG PsCode = Gfx3d->PsColorMcAddr;
            BOOLEAN Integer = PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) && Ps4WddmIsMsaaIntegerFormat(Cmd->RtvFormat);

            if (Addrs->Rtv == 0ULL || !Ps4WddmValidRasterExtent(TargetW, TargetH))
            {
                return STATUS_INVALID_PARAMETER;
            }
            if (Addrs->ProbeMsaa && (Addrs->ProbeMsaa->Depth || !Ps4WddmIsMsaaColorFormat(Cmd->RtvFormat)))
                return STATUS_INVALID_PARAMETER;
            if (Integer)
            {
                if (!Addrs->ProbeMsaa || (!Addrs->ProbeMsaaIntegerClear &&
                                          !Ps4Gfx3dMsaaFormatQualified(Gfx3d, Cmd->RtvFormat)))
                    return STATUS_INVALID_PARAMETER;
                PackedCount = Ps4Gfx7PackMsaaIntegerClear(Cmd->ClearColor, Cmd->RtvFormat, Packed);
                PsCode = Gfx3d->ShaderBo.GpuMcAddr + (PackedCount == 4UL ?
                    PS4_GCN_PS_MSAA_INTEGER32_CLEAR_OFFSET : PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET);
                if (PackedCount == 2UL)
                    Export = Ps4WddmNarrowIntegerExport(Cmd->RtvFormat);
            }

            if (!Ps4WddmComputeScissor(Cmd, TargetW, TargetH, &ScissorTl, &ScissorBr))
                return STATUS_SUCCESS; /* Empty scissor -> no-op */

            RtlZeroMemory(Verts, 3 * sizeof(PS4GPU_VERTEX));
            Verts[0].X = -1.0f; Verts[0].Y = -1.0f;
            Verts[1].X =  3.0f; Verts[1].Y = -1.0f;
            Verts[2].X = -1.0f; Verts[2].Y =  3.0f;
            for (i = 0; i < 3; i++)
            {
                Verts[i].Z = 0.0f;
                Verts[i].W = 1.0f;
                Verts[i].R = Cmd->ClearColor[0];
                Verts[i].G = Cmd->ClearColor[1];
                Verts[i].B = Cmd->ClearColor[2];
                Verts[i].A = Cmd->ClearColor[3];
            }

            Ps4WddmEmitCommonContext(&Ib,
                                     Gfx3d,
                                     TargetW,
                                     TargetH,
                                     ScissorTl,
                                     ScissorBr,
                                     0.0f,
                                     0.0f,
                                     (float)TargetW,
                                     (float)TargetH,
                                     0.0f,
                                     1.0f,
                                     FALSE,
                                     FALSE,
                                     (1UL << 19) | (1UL << 24),
                                     0UL,
                                     Export,
                                     0UL,
                                     FALSE,
                                     FALSE,
                                     FALSE);

            Ps4WddmDisableDsv(&Ib, 0UL);

            if (!Ps4WddmEmitRtv(&Ib, 0UL,
                                 Addrs->Rtv,
                                 Cmd->RtvFormat,
                                 TargetW,
                                 TargetH,
                                 Cmd->RtvPitchBytes,
                                 0x0000000FUL,
                                 FALSE,
                                 FALSE,
                                 NULL,
                                 NULL))
            {
                return STATUS_INVALID_PARAMETER;
            }
            if (Addrs->ProbeMsaa)
            {
                PS4_GFX7_MSAA_DRAW_PROBE ClearProbe = *Addrs->ProbeMsaa;
                ClearProbe.Mask = MAXULONG;
                ClearProbe.PerSample = FALSE;
                if (!Ps4WddmEmitMsaaProbeTarget(&Ib, Cmd, &ClearProbe))
                    return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            }

            Ps4IbSetContextRegSeq(&Ib, mmVGT_MAX_VTX_INDX, 3UL);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 0UL);

            Ps4IbSetContextRegSeq(&Ib, mmSPI_PS_INPUT_ENA, 3UL);
            Ps4IbWrite(&Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
            Ps4IbWrite(&Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
            Ps4IbWrite(&Ib, 0UL);

            Ps4IbSetContextReg(&Ib, mmSPI_VS_OUT_CONFIG, 0UL);
            Ps4IbSetContextReg(&Ib, mmSPI_PS_IN_CONTROL, 1UL);
            Ps4IbSetContextReg(&Ib, mmSPI_PS_INPUT_CNTL_0, 0UL);

            Ps4Gfx3dBuildBufDesc(VertsMc, 3UL * (ULONG)sizeof(PS4GPU_VERTEX), TRUE, VbDesc);
            Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_VS, 8UL, FALSE);
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->VsColorMcAddr >> 8));
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->VsColorMcAddr >> 40));
            Ps4IbWrite(&Ib, PS4_GCN_RSRC1_VS_COLOR);
            Ps4IbWrite(&Ib, PS4_GCN_RSRC2_VS_COLOR);
            for (i = 0; i < 4; i++)
                Ps4IbWrite(&Ib, VbDesc[i]);

            Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_PS, 4UL + PackedCount, FALSE);
            Ps4IbWrite(&Ib, (ULONG)(PsCode >> 8));
            Ps4IbWrite(&Ib, (ULONG)(PsCode >> 40));
            Ps4IbWrite(&Ib, Integer ? PS4_GCN_RSRC1_PS_OCCLUSION_PROBE : PS4_GCN_RSRC1_PS_COLOR);
            Ps4IbWrite(&Ib, Integer ? PackedCount << 1 : PS4_GCN_RSRC2_PS_COLOR);
            for (i = 0; i < PackedCount; ++i)
                Ps4IbWrite(&Ib, Packed[i]);

            Ps4IbSetUconfigReg(&Ib, mmVGT_PRIMITIVE_TYPE, CIK_DI_PT_TRILIST);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_NUM_INSTANCES, 0UL));
            Ps4IbWrite(&Ib, 1UL);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
            Ps4IbWrite(&Ib, 3UL);
            Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_AUTO_INDEX);

            Ps4WddmEmitPostFlush(&Ib, 1UL, FALSE);
            if (Addrs->ProbeMsaa)
                Ps4WddmResetProbeMsaa(&Ib);
            break;
        }

        case PS4_3D_OP_CLEAR_DSV:
        {
            PPS4GPU_VERTEX Verts = (PPS4GPU_VERTEX)(SlotBytes + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
            ULONGLONG VertsMc = SlotMcBase + PS4_WDDM_3D_SLOT_SCRATCH_OFF;
            ULONG VbDesc[4];
            ULONG TargetW = Cmd->DsvWidth;
            ULONG TargetH = Cmd->DsvHeight;
            float ClearZ = Cmd->ClearDepth;
            BOOLEAN ClearDepth = ((Cmd->ClearFlags & PS4_3D_CLEAR_DEPTH) != 0);
            BOOLEAN ClearStencil = ((Cmd->ClearFlags & PS4_3D_CLEAR_STENCIL) != 0 &&
                                    Ps4WddmDsvHasStencil(Cmd->DsvFormat));
            ULONG DepthCtrl = 0UL;
            ULONG StencilCtrl = 0UL;
            ULONG StencilRefMask = 0x01000000UL;

            if (Addrs->Dsv == 0ULL || !Ps4WddmValidRasterExtent(TargetW, TargetH))
            {
                return STATUS_INVALID_PARAMETER;
            }
            if (Addrs->ProbeMsaa && !Addrs->ProbeMsaa->Depth)
                return STATUS_INVALID_PARAMETER;

            if (!ClearDepth && !ClearStencil)
                return STATUS_SUCCESS;

            if (!Ps4WddmComputeScissor(Cmd, TargetW, TargetH, &ScissorTl, &ScissorBr))
                return STATUS_SUCCESS;

            if (ClearZ < 0.0f) ClearZ = 0.0f;
            if (ClearZ > 1.0f) ClearZ = 1.0f;

            RtlZeroMemory(Verts, 3 * sizeof(PS4GPU_VERTEX));
            Verts[0].X = -1.0f; Verts[0].Y = -1.0f;
            Verts[1].X =  3.0f; Verts[1].Y = -1.0f;
            Verts[2].X = -1.0f; Verts[2].Y =  3.0f;
            for (i = 0; i < 3; i++)
            {
                Verts[i].Z = ClearDepth ? ClearZ : 0.0f;
                Verts[i].W = 1.0f;
                Verts[i].A = 1.0f;
            }

            Ps4WddmEmitCommonContext(&Ib,
                                     Gfx3d,
                                     TargetW,
                                     TargetH,
                                     ScissorTl,
                                     ScissorBr,
                                     0.0f,
                                     0.0f,
                                     (float)TargetW,
                                     (float)TargetH,
                                     0.0f,
                                     1.0f,
                                     FALSE,
                                     FALSE,
                                     (1UL << 19) | (1UL << 24),
                                     0UL,
                                     CIK_SPI_SHADER_32_ABGR,
                                     0UL,
                                     FALSE,
                                     FALSE,
                                     FALSE);

            Ps4WddmDisableRtv0(&Ib);

            if (ClearDepth)
            {
                /* Z_ENABLE | Z_WRITE_ENABLE | ZFUNC = ALWAYS (7) */
                DepthCtrl |= (1UL << 1) | (1UL << 2) | (7UL << 4);
            }
            if (ClearStencil)
            {
                /* STENCIL_ENABLE | STENCILFUNC = ALWAYS (7); REPLACE_TEST (3) writes STENCILTESTVAL */
                DepthCtrl |= (1UL << 0) | (7UL << 8) | (7UL << 20);
                StencilCtrl = (3UL << 4) | (3UL << 8) | (3UL << 16) | (3UL << 20);
                StencilRefMask = ((Cmd->ClearStencil & 0xFFUL) << 0) |
                                 (0xFFUL << 8) |
                                 (0xFFUL << 16) |
                                 (0x01UL << 24);
            }

            if (!Ps4WddmEmitDsv(&Ib,
                                Addrs->Dsv,
                                Cmd->DsvFormat,
                                TargetW,
                                TargetH,
                                Cmd->DsvPitchBytes,
                                DepthCtrl,
                                StencilCtrl,
                                StencilRefMask,
                                CIK_DB_SHADER_EARLY_Z_THEN_LATE_Z,
                                Addrs->ProbeMsaa))
            {
                return STATUS_INVALID_PARAMETER;
            }
            if (Addrs->ProbeMsaa &&
                !Ps4Gfx7EmitMsaaRasterState(&Ib, Addrs->ProbeMsaa->Samples, MAXULONG, FALSE, FALSE,
                                          CIK_PA_SC_VPORT_SCISSOR_ENABLE, 0UL))
                return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;

            Ps4IbSetContextRegSeq(&Ib, mmVGT_MAX_VTX_INDX, 3UL);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 0UL);

            Ps4IbSetContextRegSeq(&Ib, mmSPI_PS_INPUT_ENA, 3UL);
            Ps4IbWrite(&Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
            Ps4IbWrite(&Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
            Ps4IbWrite(&Ib, 0UL);

            Ps4IbSetContextReg(&Ib, mmSPI_VS_OUT_CONFIG, 0UL);
            Ps4IbSetContextReg(&Ib, mmSPI_PS_IN_CONTROL, 1UL);
            Ps4IbSetContextReg(&Ib, mmSPI_PS_INPUT_CNTL_0, 0UL);

            Ps4Gfx3dBuildBufDesc(VertsMc, 3UL * (ULONG)sizeof(PS4GPU_VERTEX), TRUE, VbDesc);
            Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_VS, 8UL, FALSE);
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->VsColorMcAddr >> 8));
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->VsColorMcAddr >> 40));
            Ps4IbWrite(&Ib, PS4_GCN_RSRC1_VS_COLOR);
            Ps4IbWrite(&Ib, PS4_GCN_RSRC2_VS_COLOR);
            for (i = 0; i < 4; i++)
                Ps4IbWrite(&Ib, VbDesc[i]);

            Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_PS, 4UL, FALSE);
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->PsColorMcAddr >> 8));
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->PsColorMcAddr >> 40));
            Ps4IbWrite(&Ib, PS4_GCN_RSRC1_PS_COLOR);
            Ps4IbWrite(&Ib, PS4_GCN_RSRC2_PS_COLOR);

            Ps4IbSetUconfigReg(&Ib, mmVGT_PRIMITIVE_TYPE, CIK_DI_PT_TRILIST);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_NUM_INSTANCES, 0UL));
            Ps4IbWrite(&Ib, 1UL);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
            Ps4IbWrite(&Ib, 3UL);
            Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_AUTO_INDEX);

            Ps4WddmEmitPostFlush(&Ib, 0UL, TRUE);
            if (Addrs->ProbeMsaa)
                Ps4WddmResetProbeMsaa(&Ib);
            break;
        }

        case PS4_3D_OP_DRAW:
        {
            BOOLEAN NativeMrt = PS4_WDDM_3D_CMD_HAS_MRT(Cmd);
            BOOLEAN PointGs = PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd);
            BOOLEAN GsSo = PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) &&
                           Cmd->GsSo.GeometryPresent;
            BOOLEAN RasterizedGsSo = PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) &&
                           Cmd->GsSo.RasterizedStream != UINT_MAX;
            BOOLEAN Tess = PS4_WDDM_3D_CMD_HAS_TESS(Cmd);
            ULONG RasterTopology = Ps4WddmStageTopology(Cmd);
            BOOLEAN ProbeDrawAuto = Addrs->ProbeDrawAutoCounter != 0ULL;
            BOOLEAN DrawAuto = PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd);
            BOOLEAN StreamOutput = PS4_WDDM_3D_CMD_HAS_SO(Cmd);
            ULONG ProbeVsSoPass = Addrs->ProbeVsSoPass;
            ULONGLONG ProbeVsSoMc = SlotMcBase + PS4_WDDM_3D_SLOT_SCRATCH_OFF;
            ULONG ProbeVsSoWords = Addrs->ProbeVsSoCompiled ? PS4_VS_SO_DXBC_BUFFER_DWORDS : PS4_GFX7_SO_PROBE_WORDS;
            ULONG ProbeVsSoStride = Addrs->ProbeVsSoCompiled ? PS4_VS_SO_DXBC_STRIDE_DWORDS : 1UL;
            ULONGLONG ProbeVsSoCursorMc = ProbeVsSoMc + ProbeVsSoWords * sizeof(ULONG);
            BOOLEAN Predicated = PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd);
            ULONG PredicateLength = 0UL;
            BOOLEAN Adjacency = PS4_3D_TOPO_IS_ADJACENCY(Cmd->Topology);
            BOOLEAN HasRtv = (Addrs->Rtv != 0ULL && Cmd->RtvWidth > 0 && Cmd->RtvHeight > 0);
            ULONG ColorSlots = HasRtv ? 1UL : 0UL;
            BOOLEAN HasDsv = (Addrs->Dsv != 0ULL && Cmd->DsvWidth > 0 && Cmd->DsvHeight > 0);
            BOOLEAN Indexed = ((Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) != 0);
            BOOLEAN Is32BitIdx = ((Cmd->DrawFlags & PS4_3D_DRAW_INDEX_32BIT) != 0);
            BOOLEAN Indirect = ((Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) != 0);
            BOOLEAN DepthOn = (HasDsv && (Cmd->DrawFlags & PS4_3D_DRAW_DEPTH_ENABLE) != 0);
            BOOLEAN DepthWrite = (DepthOn && (Cmd->DrawFlags & PS4_3D_DRAW_DEPTH_WRITE) != 0);
            BOOLEAN StencilOn = (HasDsv &&
                                 Ps4WddmDsvHasStencil(Cmd->DsvFormat) &&
                                 (Cmd->DrawFlags & PS4_3D_DRAW_STENCIL_ENABLE) != 0);
            BOOLEAN DsvActive = (DepthOn || StencilOn);
            BOOLEAN BlendEnable = ((Cmd->DrawFlags & PS4_3D_DRAW_BLEND_ENABLE) != 0);
            BOOLEAN DualSourceBlend = ((Cmd->DrawFlags & PS4_3D_DRAW_DUAL_SOURCE_BLEND) != 0);
            BOOLEAN UsesSrc1 = HasRtv && BlendEnable && (Cmd->ColorWriteMask & 0xFUL) != 0 &&
                (Ps4WddmIsSrc1BlendFactor(Cmd->SrcBlend) || Ps4WddmIsSrc1BlendFactor(Cmd->DestBlend) ||
                 Ps4WddmIsSrc1BlendFactor(Cmd->SrcBlendAlpha) || Ps4WddmIsSrc1BlendFactor(Cmd->DestBlendAlpha));
            BOOLEAN HasUserPs = (Addrs->PsCode != 0ULL);
            BOOLEAN PsDepthExport = (HasUserPs && (Cmd->DrawFlags & PS4_3D_DRAW_PS_DEPTH_EXPORT) != 0);
            BOOLEAN PsMaskExport = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_MASK_EXPORT) != 0;
            BOOLEAN AlphaCoverage = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_ALPHA_COVERAGE) != 0;
            BOOLEAN EarlyDepthStencil = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL) != 0;
            BOOLEAN DepthBias = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS) != 0;
            BOOLEAN TwoSidedStencil = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL) != 0;
            BOOLEAN PrimitiveId = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID) != 0;
            BOOLEAN NarrowInteger = (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER) != 0;
            ULONG IntegerFormats = 0UL;
            ULONG VsDistanceMasks = 0UL;
            BOOLEAN CountSamples = (Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0;
            BOOLEAN CountStreams = (Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0;
            BOOLEAN NoAttachments;
            ULONG TargetW = HasRtv ? Cmd->RtvWidth : Cmd->DsvWidth;
            ULONG TargetH = HasRtv ? Cmd->RtvHeight : Cmd->DsvHeight;
            ULONG ClipCntl;
            ULONG SuScModeCntl = 0UL;
            ULONG ColorExportFormat = CIK_SPI_SHADER_32_ABGR;
            ULONG ColorShaderMask = 0UL;
            ULONG DbShaderCntl;
            ULONG VsPgmLo;
            ULONG PsRsrc1;
            ULONG PsRsrc2;
            ULONG BaseOrStartVtx;
            ULONG InstanceCount;
            /* VS SRV sections move the VS table away from the PS SRVs behind it. */
            ULONG VsTblOffset = Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_VS) ? PS4_3D_SRV_EXT_VS_FRAME :
                                                                               PS4_WDDM_3D_SLOT_VS_TBL_OFF;
            ULONGLONG VsTblMc = SlotMcBase + VsTblOffset;
            ULONGLONG PsTblMc = SlotMcBase + PS4_WDDM_3D_SLOT_PS_TBL_OFF;
            ULONGLONG GsTblMc = 0ULL;
            PULONG VsTbl = (PULONG)(SlotBytes + VsTblOffset);
            PULONG PsTbl = (PULONG)(SlotBytes + PS4_WDDM_3D_SLOT_PS_TBL_OFF);
            ULONG PsCb0[4];
            ULONG PsSrv0[8];
            PS4_GFX7_SO_BUFFER SoBuffers[4] = {{0}};
            ULONG SoStarts[4] = {0};
            ULONGLONG SoRestores[4] = {0}, SoSaves[4] = {0};
            PULONG StageTbl; /* Of the ES or the stream-output VS. */
            BOOLEAN SoPrepared = FALSE;
            BOOLEAN HasSoTarget = FALSE;

            if (StreamOutput)
                HasSoTarget = Ps4Gfx3dHasSoTarget(Addrs);

            if ((DepthBias && !D3dDraw) ||
                (Predicated && (!D3dDraw || !Ps4ValidPredicateAddress(Addrs->Predicate))) ||
                (ProbeDrawAuto && (!D3dDraw || Indexed || Indirect || Predicated)) ||
                (DrawAuto && (!D3dDraw || !Ps4WddmValidDrawAuto(Cmd) ||
                              Addrs->DrawAutoCursor == 0ULL)) ||
                (StreamOutput && (!D3dDraw || !Ps4WddmValidSoDraw(Cmd) ||
                                  (!RasterizedGsSo && (HasRtv || HasDsv || HasUserPs)) ||
                                  !HasSoTarget ||
                                  ProbeVsSoPass || ProbeDrawAuto)) ||
                (ProbeVsSoPass && (!D3dDraw || Indexed || Indirect || Predicated || ProbeDrawAuto ||
                  ProbeVsSoPass > 2UL || Cmd->Topology != PS4_3D_TOPO_POINTLIST)) ||
                (Addrs->ProbeMsaa && (!D3dDraw || Addrs->Mrt ||
                 HasDsv != (Addrs->ProbeMsaa->Depth != NULL) || (!HasRtv && !HasDsv) ||
                 (HasRtv && !Ps4WddmIsMsaaColorFormat(Cmd->RtvFormat)))))
                return STATUS_INVALID_PARAMETER;
            if (PointGs &&
                (!Ps4WddmValidPointGsDraw(Cmd) || !D3dDraw ||
                 StreamOutput || ProbeVsSoPass || ProbeDrawAuto ||
                 Addrs->ProbeAdvanced || Addrs->ProbeTessTri ||
                 Addrs->GsCode == 0ULL || Addrs->GsCopyVsCode == 0ULL ||
                 Addrs->PointGsRing == 0ULL || PS4_WDDM_3D_CMD_HAS_PS_UAVS(Cmd)))
                return STATUS_INVALID_PARAMETER;
            if (Tess != (Cmd->Topology == PS4_3D_TOPO_PATCHLIST))
                return STATUS_INVALID_PARAMETER;
            if (Tess &&
                (!Ps4WddmValidTessDraw(Cmd) || !D3dDraw || (Addrs->Mrt != NULL) != NativeMrt ||
                 ProbeVsSoPass || ProbeDrawAuto || Addrs->ProbeAdvanced || Addrs->ProbeTessTri ||
                 Addrs->TessHsCode == 0ULL || Addrs->TessDsCode == 0ULL || Addrs->TessRing == 0ULL ||
                 ((Addrs->TessHsCode | Addrs->TessDsCode) & 0xFFULL) != 0ULL))
                return STATUS_INVALID_PARAMETER;
            if (GsSo &&
                (!Ps4WddmValidSoDraw(Cmd) || !D3dDraw || Predicated ||
                 ProbeVsSoPass || ProbeDrawAuto || DrawAuto ||
                 Addrs->GsCode == 0ULL || Addrs->GsCopyVsCode == 0ULL ||
                 Addrs->PointGsRing == 0ULL))
                return STATUS_INVALID_PARAMETER;
            if (Adjacency != ((Cmd->Version & PS4_WDDM_3D_CMD_VERSION_ADJACENCY) != 0) ||
                (Adjacency && !D3dDraw))
                return STATUS_INVALID_PARAMETER;
            if (EarlyDepthStencil && (!D3dDraw || !HasUserPs || PsDepthExport))
                return STATUS_INVALID_PARAMETER;
            if ((PsMaskExport || AlphaCoverage) && (!Addrs->ProbeMsaa || !HasUserPs ||
                (AlphaCoverage && (!HasRtv || PsMaskExport))))
                return STATUS_INVALID_PARAMETER;
            if (!Ps4WddmValidInterpolation(Cmd, D3dDraw, HasUserPs))
                return STATUS_INVALID_PARAMETER;
            if (TwoSidedStencil && (!D3dDraw || !StencilOn ||
                !Ps4WddmValidStencilFace(&Cmd->FrontStencil) || !Ps4WddmValidStencilFace(&Cmd->BackStencil)))
                return STATUS_INVALID_PARAMETER;
            if (D3dDraw && (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES))
            {
                ULONG Clip = Cmd->Vs.VsDistanceMasks & 0xFFUL;
                ULONG Cull = (Cmd->Vs.VsDistanceMasks >> 8) & 0xFFUL;
                ULONG Slots = Clip | Cull;

                VsDistanceMasks = Cmd->Vs.VsDistanceMasks;
                if ((VsDistanceMasks & ~0xFFFFUL) || (Clip & Cull) ||
                    Slots == 0UL || (Slots & (Slots + 1UL)))
                    return STATUS_INVALID_PARAMETER;
                /* A GS copy shader already folded the distances of point output. */
                if (!PointGs && !GsSo)
                    VsDistanceMasks = Ps4WddmVsDistanceMasksForTopology(
                        VsDistanceMasks, RasterTopology);
            }
            if (NativeMrt && (Addrs->Mrt == NULL || Cmd->Ps.Mrt0Export != 0UL || DualSourceBlend))
                return STATUS_INVALID_PARAMETER;
            if (NarrowInteger && (!D3dDraw || !HasUserPs || DualSourceBlend || Cmd->Ps.Mrt0Export != 0UL))
                return STATUS_INVALID_PARAMETER;

            if (Addrs->Mrt != NULL)
            {
                BOOLEAN AnyExtraBlend = FALSE;
                if (HasUserPs && HasRtv && (Addrs->Mrt->ExportMask & 1UL))
                    IntegerFormats = Ps4WddmNarrowIntegerExport(Cmd->RtvFormat);
                for (i = 0UL; i < RTL_NUMBER_OF(Addrs->Mrt->Rtvs); ++i)
                {
                    const PS4GPU_MRT_TARGET *Rtv = &Addrs->Mrt->Rtvs[i];
                    if (Rtv->Address == 0ULL)
                        continue;
                    if (HasUserPs && (Addrs->Mrt->ExportMask & (2UL << i)))
                        IntegerFormats |= Ps4WddmNarrowIntegerExport(Rtv->Format) << (4UL * (i + 1UL));
                    if (ColorSlots != 0UL || HasDsv)
                    {
                        TargetW = min(TargetW, Rtv->Width);
                        TargetH = min(TargetH, Rtv->Height);
                    }
                    else
                    {
                        TargetW = Rtv->Width;
                        TargetH = Rtv->Height;
                    }
                    ColorSlots |= 2UL << i;
                    AnyExtraBlend |= Rtv->BlendEnable != 0UL && Rtv->ColorWriteMask != 0UL;
                }
                if (!NativeMrt && AnyExtraBlend && Ps4WddmUsesSrc1(&Cmd->Blend))
                    return STATUS_INVALID_PARAMETER;

                if (HasDsv)
                {
                    TargetW = min(TargetW, Cmd->DsvWidth);
                    TargetH = min(TargetH, Cmd->DsvHeight);
                }
                Ps4WddmMrtExportFormats(Addrs->Mrt->ExportMask, NativeMrt ? Ps4WddmMrt(Cmd)->Fp16Mask : 0UL,
                                        IntegerFormats, PsDepthExport, &ColorExportFormat, &ColorShaderMask);
                if (NativeMrt && !HasUserPs)
                    ColorExportFormat = CIK_SPI_SHADER_32_ABGR; /* Built-in PS still exports MRT0. */
            }
            else if (HasUserPs && HasRtv && (NarrowInteger || Cmd->ColorWriteMask != 0UL))
            {
                IntegerFormats = Ps4WddmNarrowIntegerExport(Cmd->RtvFormat);
                if (IntegerFormats != 0UL)
                    ColorExportFormat = IntegerFormats;
            }
            if (NarrowInteger != (IntegerFormats != 0UL))
                return STATUS_NOT_SUPPORTED;

            if (CountSamples &&
                (Addrs->Dst == 0ULL || (Addrs->Dst & 7ULL) != 0ULL ||
                 Gfx3d->Gfx->Config.NumRbPipes > PS4_3D_OCCLUSION_MAX_RBS))
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (CountStreams &&
                (!StreamOutput || CountSamples || Addrs->Dst == 0ULL || (Addrs->Dst & 7ULL) != 0ULL))
                return STATUS_INVALID_PARAMETER;

            NoAttachments = ColorSlots == 0UL && !HasDsv;
            if ((!Indirect && !DrawAuto && Cmd->VertexOrIndexCount == 0) ||
                (NoAttachments && !StreamOutput && (!D3dDraw || (CountSamples && !HasUserPs) ||
                                   (!CountSamples && PipelineStats == 0ULL))))
            {
                if (CountSamples)
                    return STATUS_INVALID_PARAMETER;
                if (PipelineStats == 0ULL)
                    return STATUS_SUCCESS;
                Ps4WddmEmitPipelineSnapshot(&Ib, PipelineStats, TRUE);
                Ps4WddmEmitPipelineSnapshot(&Ib, PipelineStats, FALSE);
                break;
            }

            if (NoAttachments)
            {
                /* The viewport/scissor, not any color or depth surface, clips this draw. */
                TargetW = TargetH = PS4_WDDM_RASTER_MAX_DIM;
            }

            if (Addrs->VsCode == 0ULL || (Addrs->VsCode & 0xFFULL) != 0ULL)
                return STATUS_INVALID_PARAMETER;

            if (HasUserPs && (Addrs->PsCode & 0xFFULL) != 0ULL)
                return STATUS_INVALID_PARAMETER;

            if (DualSourceBlend != UsesSrc1 ||
                (DualSourceBlend && (!HasUserPs || Cmd->BlendOp < PS4_3D_BLEND_OP_ADD ||
                                     Cmd->BlendOp > PS4_3D_BLEND_OP_REV_SUBTRACT ||
                                     Cmd->BlendOpAlpha < PS4_3D_BLEND_OP_ADD ||
                                     Cmd->BlendOpAlpha > PS4_3D_BLEND_OP_REV_SUBTRACT)))
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (Cmd->Ps.Mrt0Export != 0UL)
            {
                if (Cmd->Ps.Mrt0Export != PS4_3D_PS_EXPORT_FP16_ABGR ||
                    !HasUserPs || !HasRtv ||
                    !Ps4WddmNeedsPackedBlendExport((PS4_3D_FORMAT)Cmd->RtvFormat))
                {
                    return STATUS_NOT_SUPPORTED;
                }

                ColorExportFormat = CIK_SPI_SHADER_FP16_ABGR;
            }
            if (DualSourceBlend)
                ColorExportFormat |= ColorExportFormat << 4;

            if (Indexed && Addrs->Ib == 0ULL)
                return STATUS_INVALID_PARAMETER;

            if (Indirect && (Addrs->Indirect == 0ULL || (Addrs->Indirect & 3ULL) != 0ULL))
                return STATUS_INVALID_PARAMETER;

            if (!Ps4WddmValidRasterExtent(TargetW, TargetH))
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (StreamOutput && !RasterizedGsSo)
            {
                TargetW = TargetH = 8UL;
                ScissorTl = 1UL << 31;
                ScissorBr = 8UL | (8UL << 16);
            }
            else if (!Ps4WddmComputeScissor(Cmd, TargetW, TargetH, &ScissorTl, &ScissorBr))
            {
                if (StreamOutput || PipelineStats != 0ULL || Ps4WddmUsesViewportArray(Cmd))
                {
                    /* Viewport 0 is empty, but the front end still has work to count
                     * or stream out and the geometry shader may select another viewport. */
                    ScissorTl = 1UL << 31;
                    ScissorBr = 0UL;
                }
                else
                {
                    if (!CountSamples)
                        return STATUS_SUCCESS;
                    Ps4IbSetContextReg(&Ib, mmDB_COUNT_CONTROL, CIK_DB_COUNT_OCCLUSION);
                    Ps4WddmEmitZpassSnapshot(&Ib, Addrs->Dst);
                    Ps4WddmEmitZpassSnapshot(&Ib, Addrs->Dst + sizeof(ULONGLONG));
                    Ps4IbSetContextReg(&Ib, mmDB_COUNT_CONTROL, 0UL);
                    break;
                }
            }

            /* Build VS Resource Descriptor Table at Slot + 0x000. */
            Ps4Gfx3dResetVsDrawTable(VsTbl);
            for (i = 0; i < PS4_3D_MAX_VS_CBS; i++)
            {
                ULONG Offset = i < 4UL
                    ? PS4_3D_VS_TBL_CB_OFFSET + i * 16UL
                    : PS4_3D_VS_TBL_CB_EXT_OFFSET + (i - 4UL) * 16UL;
                PULONG Dst = VsTbl + Offset / 4UL;
                if (Addrs->VsCbs[i] != 0ULL && Cmd->VsCbs[i].ByteSize > 0)
                    Ps4Gfx3dBuildBufDesc(Addrs->VsCbs[i], Cmd->VsCbs[i].ByteSize, TRUE, Dst);
            }
            for (i = 0; i < Ps4WddmVbCount(Cmd); i++)
            {
                const PS4_3D_BUFFER_BINDING *Binding = Ps4WddmVb(Cmd, i);
                ULONG Offset = i < PS4_3D_MAX_VBS
                    ? PS4_3D_VS_TBL_VB_OFFSET + i * 16UL
                    : PS4_3D_VS_TBL_VB_EXT_OFFSET +
                      (i - PS4_3D_MAX_VBS) * 16UL;
                PULONG Dst = VsTbl + Offset / 4UL;
                if (Addrs->Vbs[i] != 0ULL && Binding->ByteSize > 0)
                    Ps4Gfx3dBuildBufDesc(Addrs->Vbs[i], Binding->ByteSize, TRUE, Dst);
                if (i >= PS4_3D_MAX_VBS)
                    VsTbl[PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET / 4UL +
                          i - PS4_3D_MAX_VBS] = Binding->Stride;
            }
            BaseOrStartVtx = Indexed ? (ULONG)Cmd->BaseVertexLocation : Cmd->StartVertexOrIndex;
            {
                PULONG Meta = VsTbl + (PS4_3D_VS_TBL_META_OFFSET / 4UL);
                Meta[0] = BaseOrStartVtx;
                Meta[1] = Cmd->StartInstanceLocation;
                Meta[2] = Cmd->Vbs[0].Stride;
                Meta[3] = Cmd->Vbs[1].Stride;
                Meta[4] = Cmd->Vbs[2].Stride;
                Meta[5] = Cmd->Vbs[3].Stride;
                Meta[6] = 0UL;
                Meta[7] = 0UL;
            }
            for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
            {
                PULONG Dst = VsTbl + PS4_3D_VS_TBL_SAMP_OFFSET / 4UL + i * 4UL;
                Ps4WddmBuildBorderSamplerDesc(&Cmd->VsSamplers[i], i, BorderTable, Dst);
            }

            /* Build PS Resource Descriptor Table at Slot + 0x300. */
            RtlZeroMemory(PsTbl, PS4_3D_PS_TBL_SIZE);
            for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
            {
                PULONG Dst = PsTbl + Ps4WddmPsTableCbOffset(i) / 4UL;
                if (Addrs->PsCbs[i] != 0ULL && Cmd->PsCbs[i].ByteSize > 0)
                    Ps4Gfx3dBuildBufDesc(Addrs->PsCbs[i], Cmd->PsCbs[i].ByteSize, TRUE, Dst);
            }
            for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
            {
                PULONG Dst = PsTbl + Ps4WddmPsTableSrvOffset(i) / 4UL;
                PULONG Dim = PsTbl + Ps4WddmPsTableDimOffset(i) / 4UL;
                if (Addrs->PsSrvs[i] != 0ULL)
                {
                    if (Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y)
                    {
                        ULONGLONG Span;
                        if ((Addrs->PsSrvs[i] & 255ULL) != 0ULL ||
                            !Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], &Span))
                            return STATUS_INVALID_PARAMETER;
                    }
                    if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
                    {
                        ULONGLONG Span;
                        if ((Addrs->PsSrvs[i] & 255ULL) != 0ULL ||
                            !Ps4Gfx3dBcTiledSrvSpan(Cmd, &Cmd->PsSrvs[i], &Span))
                            return STATUS_INVALID_PARAMETER;
                    }
                    if (!Ps4Gfx3dBuildBoundSrvDesc(Gfx3d, Cmd, Addrs, i, Dst))
                        return STATUS_INVALID_PARAMETER;
                    /* The HS and DS also use the slots that no VS or PS loads volume mips from. */
                    if (VolumeMips != NULL && PS4_3D_SRV_IS_VOLUME(Cmd->PsSrvs[i].Flags) &&
                        (i < PS4_3D_MAX_VOLUME_SRVS || !Ps4WddmDrawUsesTessTables(Cmd)))
                    {
                        ULONGLONG Span;
                        if (i >= PS4_3D_MAX_VOLUME_SRVS)
                            return STATUS_NOT_SUPPORTED;
                        if (!Ps4WddmVolumeSrvLayout(&Cmd->PsSrvs[i], Addrs->PsSrvs[i],
                                                   VolumeMips + i * (PS4_3D_VOLUME_SRV_SIZE / sizeof(ULONG)), &Span))
                            return STATUS_INVALID_PARAMETER;
                    }
                    Ps4WddmBuildSrvDims(&Cmd->PsSrvs[i], FALSE, Dim);
                    if ((Addrs->NativeMip2dMask & (1UL << i)) != 0UL)
                        Ps4WddmSetNativeMip2d(&Cmd->PsSrvs[i], Dst, Dim);
                }
            }
            for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; i++)
            {
                PULONG Dst = PsTbl + Ps4WddmPsTableSamplerOffset(i) / 4UL;
                Ps4WddmBuildBorderSamplerDesc(&Cmd->PsSamplers[i],
                                              PS4_3D_MAX_PS_SAMPLERS + i, BorderTable, Dst);
            }
            if (Ps4WddmDrawUsesGsTable(Cmd))
            {
                if (VolumeMips != NULL)
                    return STATUS_NOT_SUPPORTED;
                GsTblMc = SlotMcBase + PS4_3D_GS_TBL_OFFSET;
                Ps4WddmBuildMappedTable(&Cmd->GsBindings, (const UCHAR *)VsTbl, (const UCHAR *)PsTbl,
                                        FALSE, SlotBytes + PS4_3D_GS_TBL_OFFSET);
            }
            if (Ps4WddmDrawUsesTessTables(Cmd))
            {
                if ((Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_HS_TABLE) != 0UL)
                    Ps4WddmBuildMappedTable(&Ps4WddmTess(Cmd)->Hs.Bindings, (const UCHAR *)VsTbl, (const UCHAR *)PsTbl,
                                            FALSE, SlotBytes + PS4_3D_TESS_HS_TBL_OFFSET);
                if ((Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_DS_TABLE) != 0UL)
                    Ps4WddmBuildMappedTable(&Ps4WddmTess(Cmd)->Ds.Bindings, (const UCHAR *)VsTbl, (const UCHAR *)PsTbl,
                                            TRUE, SlotBytes + PS4_3D_TESS_DS_TBL_OFFSET);
                if (VolumeMips != NULL &&
                    (((Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_HS_TABLE) != 0UL &&
                      !Ps4WddmBuildMappedVolumes(Cmd, Addrs, &Ps4WddmTess(Cmd)->Hs.Bindings,
                                                 (PULONG)(SlotBytes + PS4_3D_TESS_HS_VOLUMES))) ||
                     ((Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_DS_TABLE) != 0UL &&
                      !Ps4WddmBuildMappedVolumes(Cmd, Addrs, &Ps4WddmTess(Cmd)->Ds.Bindings,
                                                 (PULONG)(SlotBytes + PS4_3D_TESS_DS_VOLUMES)))))
                    return STATUS_INVALID_PARAMETER;
            }
            if (ScratchRing != NULL)
                Ps4WddmBuildScratchDescs(Cmd, Addrs->Scratch, SlotBytes);
            RtlCopyMemory(PsCb0,  PsTbl + (PS4_3D_PS_TBL_CB_OFFSET / 4UL),  sizeof(PsCb0));
            RtlCopyMemory(PsSrv0, PsTbl + (PS4_3D_PS_TBL_SRV_OFFSET / 4UL), sizeof(PsSrv0));

            /* Clip & Rasterizer control */
            {
                BOOLEAN YUp = ((Cmd->DrawFlags & PS4_3D_DRAW_Y_UP) != 0);
                BOOLEAN GlClipZ = ((Cmd->DrawFlags & PS4_3D_DRAW_GL_CLIP_Z) != 0);
                BOOLEAN FrontCcw = ((Cmd->DrawFlags & PS4_3D_DRAW_FRONT_CCW) != 0);
                float VpW = (Cmd->ViewportWidth > 0.0f) ? Cmd->ViewportWidth : (float)TargetW;
                float VpH = (Cmd->ViewportHeight > 0.0f) ? Cmd->ViewportHeight : (float)TargetH;
                float VpMinZ = Cmd->ViewportMinDepth;
                float VpMaxZ = Cmd->ViewportMaxDepth;

                ClipCntl = (GlClipZ ? 0UL : (1UL << 19)) | /* DX_CLIP_SPACE_DEF (Z in [0,W]) unless GL [-W,+W] */
                           (1UL << 24);                    /* DX_LINEAR_ATTR_CLIP_ENA */
                if ((Cmd->DrawFlags & PS4_3D_DRAW_DEPTH_CLIP_DISABLE) != 0)
                    ClipCntl |= (1UL << 26) | (1UL << 27);
                if (NoAttachments && !HasUserPs && !StreamOutput)
                    ClipCntl |= CIK_PA_CL_DX_RASTERIZATION_KILL;

                /* Under YSCALE < 0 (D3D/default FB): CW front -> FACE=1, CCW -> FACE=0.
                 * Under YSCALE > 0 (OpenGL Y_UP FBO): screen-space winding is inverted. */
                if (YUp)
                    FrontCcw = !FrontCcw;
                if (Cmd->CullMode == PS4_3D_CULL_FRONT)
                    SuScModeCntl |= (1UL << 0);
                else if (Cmd->CullMode == PS4_3D_CULL_BACK)
                    SuScModeCntl |= (1UL << 1);
                if (!FrontCcw)
                    SuScModeCntl |= (1UL << 2);
                if ((Cmd->DrawFlags & PS4_3D_DRAW_WIREFRAME) != 0)
                    SuScModeCntl |= (1UL << 3) | (1UL << 5) | (1UL << 8); /* dual-mode lines */
                if ((Cmd->DrawFlags & PS4_3D_DRAW_PROVOKING_LAST) != 0)
                    SuScModeCntl |= CIK_PA_SU_PROVOKING_VTX_LAST;
                if (DepthBias)
                    SuScModeCntl |= CIK_PA_SU_POLY_OFFSET_FRONT_ENABLE | CIK_PA_SU_POLY_OFFSET_BACK_ENABLE;

                Ps4WddmEmitCommonContext(&Ib,
                                         Gfx3d,
                                         TargetW,
                                         TargetH,
                                         ScissorTl,
                                         ScissorBr,
                                         Cmd->ViewportX,
                                         Cmd->ViewportY,
                                         VpW,
                                         VpH,
                                         VpMinZ,
                                         VpMaxZ,
                                         YUp,
                                         GlClipZ,
                                         ClipCntl,
                                         SuScModeCntl,
                                         ColorExportFormat,
                                         VsDistanceMasks,
                                         Tess ? !PointGs && !GsSo &&
                                                    Ps4Gfx7StageHasPrimitiveId(Ps4WddmTess(Cmd)->Ds.PgmRsrc1) :
                                                PrimitiveId,
                                         (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES) != 0UL,
                                         Addrs->ProbeTessTri != NULL || Addrs->ProbeAdvanced != NULL);
                if (ScratchRing != NULL)
                    Ps4WddmEmitScratchRing(&Ib, ScratchRing, FALSE);
                if (PointGs && Cmd->PointGs.OutputFlags != 0U)
                    Ps4WddmEmitGsOutputState(&Ib, Cmd, VsDistanceMasks);
                if (Ps4WddmUsesViewportArray(Cmd))
                    Ps4WddmEmitViewportArray(&Ib, Cmd, TargetW, TargetH);
                if (RasterTopology == PS4_3D_TOPO_POINTLIST ||
                    (PointGs && Cmd->PointGs.OutputPrimitive == 0UL) ||
                    (GsSo && Cmd->GsSo.GeometryPresent &&
                     Cmd->GsSo.Geometry.OutputPrimitive == 0UL &&
                     Cmd->GsSo.RasterizedStream != UINT_MAX))
                {
                    /* D3D11 point primitives are one physical pixel wide.
                     * Leaving PA_SU_POINT_SIZE at its reset value rasterizes no samples. */
                    Ps4IbSetContextRegSeq(&Ib, 0xA280UL, 2UL);
                    Ps4IbWrite(&Ib, (8UL << 16) | 8UL);
                    Ps4IbWrite(&Ib, 0xffff0000UL);
                }
                if (DepthBias && !Ps4WddmEmitDepthBias(&Ib, Cmd, HasDsv))
                    return STATUS_INVALID_PARAMETER;
            }

            /* RTV0 setup */
            if (HasRtv)
            {
                ULONG WriteMask = (Cmd->ColorWriteMask != 0) ? (Cmd->ColorWriteMask & 0xFUL) : 0x0UL;
                if (!Ps4WddmEmitRtv(&Ib, 0UL,
                                     Addrs->Rtv,
                                     Cmd->RtvFormat,
                                     Cmd->RtvWidth,
                                     Cmd->RtvHeight,
                                     Cmd->RtvPitchBytes,
                                     WriteMask,
                                     BlendEnable,
                                     DualSourceBlend,
                                     Cmd,
                                     NULL))
                {
                    return STATUS_INVALID_PARAMETER;
                }
            }
            else
            {
                Ps4WddmDisableRtv0(&Ib);
            }
            if (Addrs->Mrt != NULL && !Ps4WddmEmitMrt(&Ib, Addrs->Mrt, Cmd, HasRtv, ColorShaderMask))
                return STATUS_INVALID_PARAMETER;
            if (Addrs->ProbeMsaa && HasRtv &&
                !Ps4WddmEmitMsaaProbeTarget(&Ib, Cmd, Addrs->ProbeMsaa))
                return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;

            /* DSV setup */
            DbShaderCntl = Ps4WddmDrawDbShaderControl(PsDepthExport, EarlyDepthStencil,
                                                     NoAttachments && HasUserPs, Cmd->DrawFlags);
            /* Memory side effects must run even when CB/DB have no work. */
            if (PS4_WDDM_3D_CMD_HAS_PS_UAVS(Cmd))
                DbShaderCntl = (DbShaderCntl & ~CIK_DB_SHADER_EARLY_Z_THEN_LATE_Z) | CIK_DB_SHADER_EXEC_ON_NOOP;
            if (PsMaskExport)
            {
                DbShaderCntl |= CIK_DB_SHADER_MASK_EXPORT_ENABLE;
                Ps4IbSetContextReg(&Ib, mmSPI_SHADER_Z_FORMAT,
                                   PsDepthExport ? CIK_SPI_SHADER_32_ABGR : CIK_SPI_SHADER_UINT16_ABGR);
            }
            else if (PsDepthExport)
                Ps4IbSetContextReg(&Ib, mmSPI_SHADER_Z_FORMAT, CIK_SPI_SHADER_32_R);
            if (AlphaCoverage)
                Ps4IbSetContextReg(&Ib, mmDB_ALPHA_TO_MASK, 0xAA01UL); /* Non-dithered, offset 2 for all quads. */

            if (DsvActive)
            {
                ULONG DepthCtrl = 0UL;
                ULONG StencilCtrl = 0UL;
                ULONG StencilRefMask = ((Cmd->StencilRef & 0xFFUL) << 0) |
                                       ((Cmd->StencilReadMask & 0xFFUL) << 8) |
                                       ((Cmd->StencilWriteMask & 0xFFUL) << 16) |
                                       (0x01UL << 24);

                if (DepthOn)
                {
                    ULONG ZFunc = Ps4WddmMapCompareFunc(Cmd->DepthFunc);
                    DepthCtrl |= (1UL << 1) | /* Z_ENABLE */
                                 (DepthWrite ? (1UL << 2) : 0UL) |
                                 (ZFunc << 4);
                }
                if (StencilOn)
                    Ps4WddmBuildStencilState(Cmd, TwoSidedStencil, &DepthCtrl, &StencilCtrl);

                if (!Ps4WddmEmitDsv(&Ib,
                                    Addrs->Dsv,
                                    Cmd->DsvFormat,
                                    Cmd->DsvWidth,
                                    Cmd->DsvHeight,
                                    Cmd->DsvPitchBytes,
                                    DepthCtrl,
                                    StencilCtrl,
                                    StencilRefMask,
                                    DbShaderCntl,
                                    Addrs->ProbeMsaa))
                {
                    return STATUS_INVALID_PARAMETER;
                }
            }
            else
            {
                Ps4WddmDisableDsv(&Ib, DbShaderCntl);
            }
            if (!Ps4WddmEmitLayeredViews(&Ib, Cmd, Addrs, DsvActive))
                return STATUS_INVALID_PARAMETER;
            if (Addrs->ProbeMsaa && !HasRtv &&
                !Ps4Gfx7EmitMsaaRasterState(&Ib, Addrs->ProbeMsaa->Samples, Addrs->ProbeMsaa->Mask,
                                          Addrs->ProbeMsaa->PerSample, Addrs->ProbeMsaa->Center,
                                          CIK_PA_SC_VPORT_SCISSOR_ENABLE, 0UL))
                return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;

            /* VGT index bounds & offset: keep VGT_INDX_OFFSET=0 so hardware v0
             * matches D3D11 SV_VertexID and VS adds BaseVertex/StartVertex from s10
             * identically for both direct and DRAW_INDIRECT/DRAW_INDEX_INDIRECT. */
            Ps4IbSetContextRegSeq(&Ib, mmVGT_MAX_VTX_INDX, 3UL);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 0UL);

            Ps4WddmEmitPixelInterpolation(&Ib, Cmd, HasUserPs);

            /* A GS moves the vertex shader to ES; its copy shader takes the VS bank below.
             * A hull shader moves it to LS. */
            VsPgmLo = Tess ? PS4_GFX7_REG_PGM_LO_LS :
                      PointGs || GsSo ? mmSPI_SHADER_PGM_LO_ES : mmSPI_SHADER_PGM_LO_VS;
            if (!Tess)
                Ps4WddmEmitVertexStage(&Ib, Cmd, Addrs, VsPgmLo, VsTblMc, VsTbl);

            StageTbl = VsTbl;
            if (Tess && (Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_DS_TABLE) != 0UL)
                StageTbl = (PULONG)(SlotBytes + PS4_3D_TESS_DS_TBL_OFFSET);
            if (ProbeVsSoPass)
            {
                ULONG Desc[4];
                C_ASSERT(PS4_3D_VS_USER_SGPRS == 16);
                Ps4Gfx3dBuildBufDesc(ProbeVsSoMc, ProbeVsSoWords * sizeof(ULONG), FALSE, Desc);
                if (Addrs->ProbeVsSoCompiled)
                    RtlCopyMemory(VsTbl + PS4_VS_SO_DXBC_DESC_OFFSET / sizeof(ULONG), Desc, sizeof(Desc));
                else
                {
                    Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_USER_DATA_VS_0 + 4UL, 4UL, FALSE);
                    for (i = 0; i < 4; ++i)
                        Ps4IbWrite(&Ib, Desc[i]);
                }
            }
            else if (StreamOutput)
            {
                PULONG SoTbl = GsSo ? VsTbl : StageTbl; /* The copy VS keeps the VS table. */

                if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
                    Ps4Gfx3dBuildBufDesc(Addrs->SoBuffers[0], Cmd->So.BufferBytes, FALSE,
                                        SoTbl + PS4_VS_SO_DXBC_DESC_OFFSET / sizeof(ULONG));
                else
                {
                    for (i = 0; i < 4UL; ++i)
                    {
                        const PS4_3D_SO_TARGET *Target =
                            PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS
                                ? &Cmd->SoSlots[i] : &Cmd->GsSo.Targets[i];
                        if (Target->Enabled)
                            Ps4Gfx3dBuildBufDesc(Addrs->SoBuffers[i], Target->BufferBytes,
                                                 FALSE, SoTbl + PS4_3D_VS_SO_SLOTS_DESC_OFFSET /
                                                 sizeof(ULONG) + i * 4UL);
                    }
                }
            }

            /* PS program + 16 USER_DATA SGPRs per frozen ps4_wddm_3d.h ABI */
            if (HasUserPs)
            {
                PsRsrc1 = Cmd->Ps.PgmRsrc1;
                PsRsrc2 = Cmd->Ps.PgmRsrc2;
                if (((PsRsrc2 >> 1) & 0x1FUL) == 0)
                    PsRsrc2 |= (PS4_3D_PS_USER_SGPRS << 1);

                Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_PS, 4UL + PS4_3D_PS_USER_SGPRS, FALSE);
                Ps4IbWrite(&Ib, (ULONG)(Addrs->PsCode >> 8));
                Ps4IbWrite(&Ib, (ULONG)(Addrs->PsCode >> 40));
                Ps4IbWrite(&Ib, PsRsrc1);
                Ps4IbWrite(&Ib, PsRsrc2);
                Ps4IbWrite(&Ib, (ULONG)(PsTblMc & 0xFFFFFFFFULL));   /* s0 */
                Ps4IbWrite(&Ib, (ULONG)(PsTblMc >> 32));             /* s1 */
                for (i = 0; i < 4; i++)
                    Ps4IbWrite(&Ib, PsCb0[i]);                       /* s[2:5] */
                for (i = 0; i < 8; i++)
                    Ps4IbWrite(&Ib, PsSrv0[i]);                      /* s[6:13] */
                Ps4IbWrite(&Ib, TargetW);                            /* s14 */
                Ps4IbWrite(&Ib, TargetH);                            /* s15 */
            }
            else
            {
                /* Depth-only draw without PS: bind built-in dummy PS while CB is disabled */
                Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_PS, 4UL, FALSE);
                Ps4IbWrite(&Ib, (ULONG)(Gfx3d->PsColorMcAddr >> 8));
                Ps4IbWrite(&Ib, (ULONG)(Gfx3d->PsColorMcAddr >> 40));
                Ps4IbWrite(&Ib, PS4_GCN_RSRC1_PS_COLOR);
                Ps4IbWrite(&Ib, PS4_GCN_RSRC2_PS_COLOR);
            }

            if (RasterTopology == PS4_3D_TOPO_LINELIST || RasterTopology == PS4_3D_TOPO_LINESTRIP ||
                RasterTopology == PS4_3D_TOPO_LINELIST_ADJ || RasterTopology == PS4_3D_TOPO_LINESTRIP_ADJ)
                Ps4IbSetContextReg(&Ib, mmPA_SU_LINE_CNTL, CIK_LINE_WIDTH_ONE_PIXEL);

            if (PointGs)
            {
                if (!Ps4Gfx3dEmitPointGsDraw(&Ib, Cmd, Addrs, GsTblMc, VsTblMc, StageTbl))
                    return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            }
            else if (GsSo)
            {
                if (!Ps4Gfx3dEmitGsSoDraw(&Ib, Cmd, Addrs, GsTblMc, VsTblMc, StageTbl))
                    return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            }
            /* Behind the geometry stages, because it has the enables of all stages. */
            if (Tess &&
                !Ps4Gfx3dEmitTessDraw(&Ib, Cmd, Addrs, PsTblMc, VsTblMc, VsTbl, SlotBytes, SlotMcBase))
                return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;

            /* Primitive topology, instance count, and direct/indirect draw packet */
            if (!Tess) /* The tessellation state has set the patch type. */
            {
                Ps4IbSetUconfigReg(&Ib, mmVGT_PRIMITIVE_TYPE, Ps4WddmMapTopology(Cmd->Topology));
                /* Every index of a patch list is a vertex: a patch has no strip to cut. */
                Ps4WddmEmitIndexCut(&Ib, D3dDraw, Cmd->DrawFlags);
            }
            if (BorderTable != NULL)
                Ps4WddmSetBorderTable(&Ib, BorderMc, FALSE);

            if (PipelineStats != 0ULL)
                Ps4WddmEmitPipelineSnapshot(&Ib, PipelineStats, TRUE);

            if (CountSamples)
            {
                if (!Ps4Gfx7EmitZpassControl(&Ib, Addrs->ProbeMsaa ? Addrs->ProbeMsaa->Samples : 1UL))
                    return STATUS_INVALID_PARAMETER;
                Ps4WddmEmitZpassSnapshot(&Ib, Addrs->Dst);
            }

            if (Predicated)
                PredicateLength = Ps4IbBeginPredicate(&Ib, Addrs->Predicate);

            if (StreamOutput)
            {
                if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
                {
                    BOOLEAN Append = Cmd->So.OffsetBytes == PS4_3D_SO_APPEND;
                    SoBuffers[0].SizeDwords = Cmd->So.BufferBytes / sizeof(ULONG);
                    SoBuffers[0].StrideDwords = Cmd->So.StrideBytes / sizeof(ULONG);
                    if (Append)
                        SoRestores[0] = Addrs->SoCursors[0];
                    else
                        SoStarts[0] = Cmd->So.OffsetBytes / sizeof(ULONG);
                    SoSaves[0] = Addrs->SoCursors[0];
                }
                else
                {
                    for (i = 0UL; i < 4UL; ++i)
                    {
                        const PS4_3D_SO_TARGET *Target =
                            PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) ==
                                PS4_WDDM_3D_CMD_VERSION_SO_SLOTS
                                ? &Cmd->SoSlots[i] : &Cmd->GsSo.Targets[i];
                        if (!Target->Enabled)
                            continue;
                        SoBuffers[i].SizeDwords = Target->BufferBytes / sizeof(ULONG);
                        SoBuffers[i].StrideDwords = Target->StrideBytes / sizeof(ULONG);
                        SoBuffers[i].Stream =
                            PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd)
                                ? Cmd->GsSo.Streams[i] : 0UL;
                        if (Target->OffsetBytes == PS4_3D_SO_APPEND)
                            SoRestores[i] = Addrs->SoCursors[i];
                        else
                            SoStarts[i] = Target->OffsetBytes / sizeof(ULONG);
                        SoSaves[i] = Addrs->SoCursors[i];
                    }
                }
                if (CountStreams)
                    Ps4WddmEmitSoStats(&Ib, Cmd, Addrs->Dst, PipelineStats != 0ULL, TRUE);
                if (!Ps4Gfx7EmitStreamOutputBegin(&Ib, SoBuffers, SoStarts, SoRestores,
                                                  RasterizedGsSo ? 1UL << Cmd->GsSo.RasterizedStream : 0UL))
                    return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
                SoPrepared = TRUE;
            }

            if (Addrs->ProbeAdvanced)
            {
                if (Addrs->ProbeTessTri || !D3dDraw || Indexed || Indirect || Predicated ||
                    CountSamples || ProbeVsSoPass || StreamOutput || ProbeDrawAuto ||
                    !HasUserPs || !HasRtv || HasDsv || Addrs->ProbeMsaa || NativeMrt ||
                    PipelineStats || Cmd->InstanceCount != 1UL ||
                    Cmd->Topology != PS4_3D_TOPO_POINTLIST ||
                    Cmd->VertexOrIndexCount != 1UL ||
                    !Ps4Gfx7EmitAdvancedProbeDraw(&Ib, Addrs->ProbeAdvanced, VsTblMc, VsTbl))
                    return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            }
            else if (Addrs->ProbeTessTri)
            {
                if (!D3dDraw || Indexed || Indirect || Predicated || CountSamples ||
                    ProbeVsSoPass || ProbeDrawAuto || !HasUserPs || !HasRtv ||
                    !Ps4Gfx7BuildTessTriDraw(&Ib, Addrs->ProbeTessTri))
                    return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            }
            else if (Indirect)
            {
                /* USER_DATA_0 follows PGM_LO/HI and RSRC1/2; s10 and s11 are the draw offsets. */
                const ULONG BaseVtxLoc = (VsPgmLo + 4UL + 10UL) - PM4_SET_SH_REG_START;
                const ULONG StartInstLoc = (VsPgmLo + 4UL + 11UL) - PM4_SET_SH_REG_START;

                /* Ensure prior CS/UAV/sDMA writes to indirect args buffer are visible to PFP/ME */
                Ps4IbSurfaceSync(&Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA);

                if (Indexed)
                {
                    ULONG IdxStride = Is32BitIdx ? 4UL : 2UL;
                    ULONG MaxIndices = (Cmd->IndexBufferByteSize / IdxStride);

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
                    Ps4IbWrite(&Ib, Is32BitIdx ? 1UL : 0UL);

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_BASE, 1UL));
                    Ps4IbWrite(&Ib, (ULONG)(Addrs->Ib & 0xFFFFFFFEULL));
                    Ps4IbWrite(&Ib, (ULONG)(Addrs->Ib >> 32));

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_BUFFER_SIZE, 0UL));
                    Ps4IbWrite(&Ib, MaxIndices);

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_SET_BASE, 2UL));
                    Ps4IbWrite(&Ib, 1UL); /* indirect args base */
                    Ps4IbWrite(&Ib, (ULONG)(Addrs->Indirect & 0xFFFFFFFFULL));
                    Ps4IbWrite(&Ib, (ULONG)(Addrs->Indirect >> 32));

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_INDIRECT, 3UL));
                    Ps4IbWrite(&Ib, 0UL);
                    Ps4IbWrite(&Ib, BaseVtxLoc);
                    Ps4IbWrite(&Ib, StartInstLoc);
                    Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_DMA);
                }
                else
                {
                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
                    Ps4IbWrite(&Ib, 0UL);

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_SET_BASE, 2UL));
                    Ps4IbWrite(&Ib, 1UL); /* indirect args base */
                    Ps4IbWrite(&Ib, (ULONG)(Addrs->Indirect & 0xFFFFFFFFULL));
                    Ps4IbWrite(&Ib, (ULONG)(Addrs->Indirect >> 32));

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDIRECT, 3UL));
                    Ps4IbWrite(&Ib, 0UL);
                    Ps4IbWrite(&Ib, BaseVtxLoc);
                    Ps4IbWrite(&Ib, StartInstLoc);
                    Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_AUTO_INDEX);
                }
            }
            else
            {
                InstanceCount = (Cmd->InstanceCount > 0) ? Cmd->InstanceCount : 1UL;
                Ps4IbWrite(&Ib, PM4_PACKET3(PM4_NUM_INSTANCES, 0UL));
                Ps4IbWrite(&Ib, InstanceCount);

                if (Indexed)
                {
                    ULONG IdxStride = Is32BitIdx ? 4UL : 2UL;
                    ULONGLONG ByteOff = (ULONGLONG)Cmd->StartVertexOrIndex * (ULONGLONG)IdxStride;
                    ULONGLONG IbAddr = Addrs->Ib + ByteOff;
                    ULONG MaxIndices;

                    if (Cmd->IndexBufferByteSize > ByteOff)
                        MaxIndices = (ULONG)((Cmd->IndexBufferByteSize - ByteOff) / IdxStride);
                    else
                        MaxIndices = Cmd->VertexOrIndexCount;

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
                    Ps4IbWrite(&Ib, Is32BitIdx ? 1UL : 0UL);

                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_2, 4UL));
                    Ps4IbWrite(&Ib, MaxIndices);
                    Ps4IbWrite(&Ib, (ULONG)(IbAddr & 0xFFFFFFFFULL));
                    Ps4IbWrite(&Ib, (ULONG)(IbAddr >> 32));
                    Ps4IbWrite(&Ib, Cmd->VertexOrIndexCount);
                    Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_DMA);
                }
                else
                {
                    Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
                    Ps4IbWrite(&Ib, 0UL);

                    if (ProbeVsSoPass)
                    {
                        if (!Ps4Gfx7EmitVsSoProbeDraw(&Ib, Cmd->VertexOrIndexCount,
                                ProbeVsSoWords, ProbeVsSoStride,
                                ProbeVsSoPass == 2UL ? ProbeVsSoCursorMc : 0ULL,
                                ProbeVsSoCursorMc + (ProbeVsSoPass - 1UL) * sizeof(ULONG)))
                            return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
                    }
                    else if (StreamOutput)
                    {
                        Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
                        Ps4IbWrite(&Ib, Cmd->VertexOrIndexCount);
                        Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_AUTO_INDEX);
                    }
                    else if (ProbeDrawAuto)
                    {
                        if (!Ps4Gfx7EmitDrawAuto(&Ib, Addrs->ProbeDrawAutoCounter,
                                Addrs->ProbeDrawAutoOffset, Addrs->ProbeDrawAutoStride))
                            return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
                    }
                    else if (DrawAuto)
                    {
                        if (!Ps4Gfx7EmitDrawAuto(&Ib, Addrs->DrawAutoCursor,
                                Cmd->DrawAuto.OffsetBytes, Cmd->DrawAuto.StrideBytes))
                            return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
                    }
                    else
                    {
                        Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
                        Ps4IbWrite(&Ib, Cmd->VertexOrIndexCount);
                        Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_AUTO_INDEX);
                    }
                }
            }

            if (SoPrepared &&
                !Ps4Gfx7EmitStreamOutputEnd(&Ib, SoBuffers, SoSaves))
                return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            if (CountStreams)
                Ps4WddmEmitSoStats(&Ib, Cmd, Addrs->Dst, PipelineStats != 0ULL, FALSE);
            if (Predicated)
                Ps4IbEndConditional(&Ib, PredicateLength);

            if (BorderTable != NULL || PipelineStats != 0ULL || ScratchRing != NULL)
            {
                /* VS may run even when no fragments reach the PS. */
                Ps4IbEventWrite(&Ib, PM4_EVENT_VS_PARTIAL_FLUSH, PM4_EVENT_INDEX_PARTIAL_FLUSH);
            }
            if (CountSamples)
            {
                Ps4WddmEmitZpassSnapshot(&Ib, Addrs->Dst + sizeof(ULONGLONG));
                Ps4IbSetContextReg(&Ib, mmDB_COUNT_CONTROL, 0UL);
            }
            Ps4WddmEmitPostFlush(&Ib, ColorSlots, DsvActive);
            if (AlphaCoverage)
                Ps4IbSetContextReg(&Ib, mmDB_ALPHA_TO_MASK, 0UL);
            if (Addrs->ProbeMsaa)
                Ps4WddmResetProbeMsaa(&Ib);
            if (PipelineStats != 0ULL)
                Ps4WddmEmitPipelineSnapshot(&Ib, PipelineStats, FALSE);
            break;
        }

        case PS4_3D_OP_BLT_VOLUME_SLICE:
        case PS4_3D_OP_BLT_CONVERT:
        case PS4_3D_OP_COPY_2D:
        {
            if (Cmd->Op == PS4_3D_OP_COPY_2D &&
                (PredicateResource || PS4_WDDM_3D_CMD_COPY_2D_RAW_DMA(Cmd)))
            {
                PS4_3D_COPY_RECT Rect;
                BOOLEAN EqualPitch = Cmd->SrcPitchBytes == Cmd->DstPitchBytes;
                if (!Ps4WddmCopyRectLayout(Cmd, &Rect) ||
                    !Ps4Gfx7RectDmaValid(&Rect, Addrs->Src, Addrs->Dst, EqualPitch))
                    return STATUS_INVALID_ADDRESS;
                if (EqualPitch && Addrs->Src + Rect.SrcStart == Addrs->Dst + Rect.DstStart)
                    return STATUS_SUCCESS;
                Ps4Gfx7EmitRectDma(&Ib, Cmd, &Rect, Addrs->Src, Addrs->Dst);
                Ps4IbSurfaceSync(&Ib, PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA);
                break;
            }
            BOOLEAN VolumeBlit = Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE;
            ULONGLONG PsMc = VolumeBlit ? Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_VOLUME_BLIT_OFFSET
                                       : Gfx3d->PsTexMcAddr;
            PPS4GPU_VERTEX Verts = (PPS4GPU_VERTEX)(SlotBytes + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
            ULONGLONG VertsMc = SlotMcBase + PS4_WDDM_3D_SLOT_SCRATCH_OFF;
            ULONGLONG DstMc = (VolumeBlit || Addrs->Dst != 0ULL) ? Addrs->Dst : Addrs->Rtv;
            ULONG DstFmt = (Cmd->RtvFormat != 0) ? Cmd->RtvFormat : Cmd->CopyFormat;
            ULONG SrcFmt = (Cmd->CopyFormat != 0) ? Cmd->CopyFormat : Cmd->RtvFormat;
            ULONG DstW = (Cmd->DstWidth > 0) ? Cmd->DstWidth : Cmd->RtvWidth;
            ULONG DstH = (Cmd->DstHeight > 0) ? Cmd->DstHeight : Cmd->RtvHeight;
            ULONG DstPitch = (Cmd->DstPitchBytes > 0) ? Cmd->DstPitchBytes : Cmd->RtvPitchBytes;
            ULONG SrcW = Cmd->SrcWidth;
            ULONG SrcH = Cmd->SrcHeight;
            LONG SrcL = Cmd->SrcX;
            LONG SrcT = Cmd->SrcY;
            LONG SrcR = Cmd->SrcRight;
            LONG SrcB = Cmd->SrcBottom;
            LONG DstL = Cmd->DstX;
            LONG DstT = Cmd->DstY;
            LONG DstR = Cmd->DstRight;
            LONG DstB = Cmd->DstBottom;
            PS4_3D_SRV_BINDING SrcSrv;
            ULONG VbDesc[4];
            ULONG ImgDesc[8];
            ULONG SampDesc[4];
            float X0, Y0, X1, Y1;
            float U0, V0, U1, V1;

            if (Addrs->Src == 0ULL || DstMc == 0ULL ||
                !Ps4WddmValidBltExtent(Cmd, SrcFmt, Addrs->Src, DstW, DstH))
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (SrcR <= SrcL)
                SrcR = (Cmd->CopyWidth > 0) ? (SrcL + (LONG)Cmd->CopyWidth) : (LONG)SrcW;
            if (SrcB <= SrcT)
                SrcB = (Cmd->CopyHeight > 0) ? (SrcT + (LONG)Cmd->CopyHeight) : (LONG)SrcH;
            if (DstR <= DstL)
                DstR = (Cmd->CopyWidth > 0) ? (DstL + (LONG)Cmd->CopyWidth) : (LONG)DstW;
            if (DstB <= DstT)
                DstB = (Cmd->CopyHeight > 0) ? (DstT + (LONG)Cmd->CopyHeight) : (LONG)DstH;

            if (SrcR <= SrcL || SrcB <= SrcT || DstR <= DstL || DstB <= DstT)
                return STATUS_SUCCESS;

            if (!Ps4WddmComputeScissor(Cmd, DstW, DstH, &ScissorTl, &ScissorBr))
                return STATUS_SUCCESS;

            /* Build 4-vertex TRISTRIP (192 bytes <= 256B scratch area) */
            X0 = ((float)DstL / (float)DstW) * 2.0f - 1.0f;
            X1 = ((float)DstR / (float)DstW) * 2.0f - 1.0f;
            Y0 = 1.0f - ((float)DstT / (float)DstH) * 2.0f;
            Y1 = 1.0f - ((float)DstB / (float)DstH) * 2.0f;

            U0 = (float)SrcL / (float)SrcW;
            U1 = (float)SrcR / (float)SrcW;
            V0 = (float)SrcT / (float)SrcH;
            V1 = (float)SrcB / (float)SrcH;

            RtlZeroMemory(Verts, 4 * sizeof(PS4GPU_VERTEX));
            Verts[0].X = X0; Verts[0].Y = Y0; Verts[0].U = U0; Verts[0].V = V0;
            Verts[1].X = X1; Verts[1].Y = Y0; Verts[1].U = U1; Verts[1].V = V0;
            Verts[2].X = X0; Verts[2].Y = Y1; Verts[2].U = U0; Verts[2].V = V1;
            Verts[3].X = X1; Verts[3].Y = Y1; Verts[3].U = U1; Verts[3].V = V1;
            for (i = 0; i < 4; i++)
            {
                Verts[i].Z = 0.0f;
                Verts[i].W = 1.0f;
                Verts[i].R = 1.0f;
                Verts[i].G = 1.0f;
                Verts[i].B = 1.0f;
                Verts[i].A = 1.0f;
            }

            RtlZeroMemory(&SrcSrv, sizeof(SrcSrv));
            SrcSrv.Format = SrcFmt;
            SrcSrv.Width = SrcW;
            SrcSrv.Height = SrcH;
            SrcSrv.PitchBytes = Cmd->SrcPitchBytes;
            if (VolumeBlit)
            {
                ULONGLONG SrcBytes, DstBytes;
                if (((Addrs->Src | DstMc) & 255ULL) != 0 ||
                    !Ps4Gfx3dVolumeBlitSpans(Cmd, &SrcBytes, &DstBytes))
                    return STATUS_INVALID_PARAMETER;
                SrcSrv.DepthOrArray = Cmd->BltVolume.SrcDepth & ~PS4_3D_BLT_VOLUME_NATIVE;
                SrcSrv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
                if ((Cmd->BltVolume.SrcDepth & PS4_3D_BLT_VOLUME_NATIVE) != 0UL)
                    SrcSrv.Flags |= PS4_3D_SRV_FLAG_PADDED_ROWS;
            }
            Ps4WddmBuildSrvDesc(Addrs->Src, &SrcSrv, ImgDesc);
            if (ImgDesc[0] == 0 && ImgDesc[1] == 0)
                return STATUS_INVALID_PARAMETER;

            Ps4Gfx3dBuildSampDesc((Cmd->BltLinearFilter == 0), FALSE, SampDesc);
            if (VolumeBlit)
                SampDesc[2] |= CIK_SQ_TEX_Z_FILTER_LINEAR << 24;

            Ps4WddmEmitCommonContext(&Ib,
                                     Gfx3d,
                                     DstW,
                                     DstH,
                                     ScissorTl,
                                     ScissorBr,
                                     0.0f,
                                     0.0f,
                                     (float)DstW,
                                     (float)DstH,
                                     0.0f,
                                     1.0f,
                                     FALSE,
                                     FALSE,
                                     (1UL << 19) | (1UL << 24),
                                     0UL,
                                     CIK_SPI_SHADER_32_ABGR,
                                     0UL,
                                     FALSE,
                                     FALSE,
                                     FALSE);

            Ps4WddmDisableDsv(&Ib, 0UL);

            if (!Ps4WddmEmitRtv(&Ib, 0UL,
                                 DstMc,
                                 DstFmt,
                                 DstW,
                                 DstH,
                                 DstPitch,
                                 0x0000000FUL,
                                 FALSE,
                                 FALSE,
                                 NULL,
                                 NULL))
            {
                return STATUS_INVALID_PARAMETER;
            }

            Ps4IbSetContextRegSeq(&Ib, mmVGT_MAX_VTX_INDX, 3UL);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 0UL);

            Ps4IbSetContextRegSeq(&Ib, mmSPI_PS_INPUT_ENA, 3UL);
            Ps4IbWrite(&Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
            Ps4IbWrite(&Ib, CIK_SPI_PS_PERSP_CENTER_ENA);
            Ps4IbWrite(&Ib, 0UL);

            Ps4IbSetContextReg(&Ib, mmSPI_VS_OUT_CONFIG, (1UL << 1));
            Ps4IbSetContextReg(&Ib, mmSPI_PS_IN_CONTROL, 2UL);
            Ps4IbSetContextRegSeq(&Ib, mmSPI_PS_INPUT_CNTL_0, 2UL);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 1UL);

            Ps4Gfx3dBuildBufDesc(VertsMc, 4UL * (ULONG)sizeof(PS4GPU_VERTEX), TRUE, VbDesc);
            Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_VS, 8UL, FALSE);
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->VsTexMcAddr >> 8));
            Ps4IbWrite(&Ib, (ULONG)(Gfx3d->VsTexMcAddr >> 40));
            Ps4IbWrite(&Ib, PS4_GCN_RSRC1_VS_TEX);
            Ps4IbWrite(&Ib, PS4_GCN_RSRC2_VS_TEX);
            for (i = 0; i < 4; i++)
                Ps4IbWrite(&Ib, VbDesc[i]);

            Ps4IbSetShRegSeq(&Ib, mmSPI_SHADER_PGM_LO_PS, VolumeBlit ? 17UL : 16UL, FALSE);
            Ps4IbWrite(&Ib, (ULONG)(PsMc >> 8));
            Ps4IbWrite(&Ib, (ULONG)(PsMc >> 40));
            Ps4IbWrite(&Ib, PS4_GCN_RSRC1_PS_TEX);
            Ps4IbWrite(&Ib, VolumeBlit ? PS4_GCN_RSRC2_PS_VOLUME_BLIT : PS4_GCN_RSRC2_PS_TEX);
            for (i = 0; i < 8; i++)
                Ps4IbWrite(&Ib, ImgDesc[i]);
            for (i = 0; i < 4; i++)
                Ps4IbWrite(&Ib, SampDesc[i]);
            if (VolumeBlit)
                Ps4IbWrite(&Ib, Ps4FloatToBits(((float)Cmd->BltVolume.DstSlice + 0.5f) /
                                               (float)Cmd->BltVolume.DstDepth));

            Ps4IbSetUconfigReg(&Ib, mmVGT_PRIMITIVE_TYPE, CIK_DI_PT_TRISTRIP);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_NUM_INSTANCES, 0UL));
            Ps4IbWrite(&Ib, 1UL);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
            Ps4IbWrite(&Ib, 4UL);
            Ps4IbWrite(&Ib, CIK_DI_SRC_SEL_AUTO_INDEX);

            Ps4WddmEmitPostFlush(&Ib, 1UL, FALSE);
            break;
        }

        case PS4_3D_OP_DISPATCH:
        {
            BOOLEAN Indirect = ((Cmd->DispatchFlags & PS4_3D_DISPATCH_INDIRECT) != 0UL);
            BOOLEAN Predicated = PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd);
            ULONGLONG CsTblMc = SlotMcBase + PS4_WDDM_3D_SLOT_CS_TBL_OFF;
            PULONG CsTbl = (PULONG)(SlotBytes + PS4_WDDM_3D_SLOT_CS_TBL_OFF);
            ULONG TgX = (Cmd->ThreadGroupSize[0] != 0UL) ? Cmd->ThreadGroupSize[0] : 1UL;
            ULONG TgY = (Cmd->ThreadGroupSize[1] != 0UL) ? Cmd->ThreadGroupSize[1] : 1UL;
            ULONG TgZ = (Cmd->ThreadGroupSize[2] != 0UL) ? Cmd->ThreadGroupSize[2] : 1UL;
            ULONG CsRsrc1;
            ULONG CsRsrc2;
            ULONG LdsBytes;
            ULONG LdsBlocks;
            ULONG Threads[3] = {TgX, TgY, TgZ};
            ULONG UserData[PS4_3D_CS_USER_SGPRS];

            if (Predicated && !Ps4ValidPredicateAddress(Addrs->Predicate))
                return STATUS_INVALID_PARAMETER;

            if (!Indirect)
            {
                if (Cmd->DispatchGroups[0] == 0UL ||
                    Cmd->DispatchGroups[1] == 0UL ||
                    Cmd->DispatchGroups[2] == 0UL)
                {
                    if (PipelineStats == 0ULL)
                        return STATUS_SUCCESS;
                    Ps4WddmEmitPipelineSnapshot(&Ib, PipelineStats, TRUE);
                    Ps4WddmEmitPipelineSnapshot(&Ib, PipelineStats, FALSE);
                    break;
                }
            }
            else if (Addrs->Indirect == 0ULL || (Addrs->Indirect & 3ULL) != 0ULL)
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (Addrs->CsCode == 0ULL || (Addrs->CsCode & 0xFFULL) != 0ULL)
                return STATUS_INVALID_PARAMETER;

            if (TgX > 1024UL || TgY > 1024UL || TgZ > 64UL ||
                ((ULONGLONG)TgX * (ULONGLONG)TgY * (ULONGLONG)TgZ) > 1024ULL)
            {
                return STATUS_INVALID_PARAMETER;
            }

            /* Build CS Resource Descriptor Table at Slot + 0x000. */
            RtlZeroMemory(CsTbl, PS4_3D_CS_TBL_SIZE);
            for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
            {
                ULONG Offset = i < 4UL
                    ? PS4_3D_CS_TBL_CB_OFFSET + i * 16UL
                    : PS4_3D_CS_TBL_CB_EXT_OFFSET + (i - 4UL) * 16UL;
                PULONG Dst = CsTbl + Offset / 4UL;
                if (Addrs->PsCbs[i] != 0ULL && Cmd->PsCbs[i].ByteSize > 0UL)
                    Ps4Gfx3dBuildBufDesc(Addrs->PsCbs[i], Cmd->PsCbs[i].ByteSize, TRUE, Dst);
            }
            for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
            {
                ULONG SrvOffset = i < 8UL
                    ? PS4_3D_CS_TBL_SRV_OFFSET + i * 32UL
                    : PS4_3D_CS_TBL_SRV_EXT_OFFSET + (i - 8UL) * 32UL;
                ULONG DimOffset = i < 8UL
                    ? PS4_3D_CS_TBL_SRV_DIM_OFFSET + i * 16UL
                    : PS4_3D_CS_TBL_DIM_EXT_OFFSET + (i - 8UL) * 16UL;
                PULONG Dst = CsTbl + SrvOffset / 4UL;
                PULONG Dim = CsTbl + DimOffset / 4UL;
                if (Addrs->PsSrvs[i] != 0ULL)
                {
                    if (Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y)
                    {
                        ULONGLONG Span;
                        if ((Addrs->PsSrvs[i] & 255ULL) != 0ULL ||
                            !Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], &Span))
                            return STATUS_INVALID_PARAMETER;
                    }
                    if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
                    {
                        ULONGLONG Span;
                        if ((Addrs->PsSrvs[i] & 255ULL) != 0ULL ||
                            !Ps4Gfx3dBcTiledSrvSpan(Cmd, &Cmd->PsSrvs[i], &Span))
                            return STATUS_INVALID_PARAMETER;
                    }
                    if (!Ps4Gfx3dBuildBoundSrvDesc(Gfx3d, Cmd, Addrs, i, Dst))
                        return STATUS_INVALID_PARAMETER;
                    if (VolumeMips != NULL && PS4_3D_SRV_IS_VOLUME(Cmd->PsSrvs[i].Flags))
                    {
                        ULONGLONG Span;
                        if (i >= PS4_3D_MAX_VOLUME_SRVS)
                            return STATUS_NOT_SUPPORTED;
                        if (!Ps4WddmVolumeSrvLayout(&Cmd->PsSrvs[i], Addrs->PsSrvs[i],
                                                   VolumeMips + i * (PS4_3D_VOLUME_SRV_SIZE / sizeof(ULONG)), &Span))
                            return STATUS_INVALID_PARAMETER;
                    }
                    Ps4WddmBuildSrvDims(&Cmd->PsSrvs[i], TRUE, Dim);
                    if ((Addrs->NativeMip2dMask & (1UL << i)) != 0UL)
                        Ps4WddmSetNativeMip2d(&Cmd->PsSrvs[i], Dst, Dim);
                }
            }
            for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; i++)
            {
                ULONG Offset = i < 4UL
                    ? PS4_3D_CS_TBL_SAMP_OFFSET + i * 16UL
                    : PS4_3D_CS_TBL_SAMP_EXT_OFFSET + (i - 4UL) * 16UL;
                PULONG Dst = CsTbl + Offset / 4UL;
                Ps4WddmBuildBorderSamplerDesc(&Cmd->PsSamplers[i], i, BorderTable, Dst);
            }
            if (BorderTable != NULL)
                Ps4WddmSetBorderTable(&Ib, BorderMc, TRUE);
            for (i = 0; i < PS4_3D_MAX_CS_UAVS; i++)
            {
                PULONG Dst = CsTbl + (PS4_3D_CS_TBL_UAV_OFFSET / 4UL) + (i * 8UL);
                PULONG Dim = CsTbl + (PS4_3D_CS_TBL_UAV_DIM_OFFSET / 4UL) + (i * 4UL);
                if (Addrs->CsCounters[i] != 0ULL)
                {
                    PULONG Counter = CsTbl + (PS4_3D_CS_TBL_COUNTER_OFFSET / 4UL) + (i * 4UL);
                    Ps4Gfx3dBuildBufDesc(Addrs->CsCounters[i], PS4_3D_CS_COUNTER_BYTES, FALSE, Counter);
                }
                if (Addrs->CsUavs[i] != 0ULL)
                {
                    ULONG UavDim = PS4_3D_SRV_FLAG_GET_DIM(Cmd->CsUavs[i].Flags);
                    ULONG DepthOrArray = Cmd->CsUavs[i].DepthOrArray ? Cmd->CsUavs[i].DepthOrArray : 1UL;
                    ULONG MipLevels = Cmd->CsUavs[i].MipLevels ? Cmd->CsUavs[i].MipLevels : 1UL;

                    if (Cmd->CsUavs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y ||
                        Ps4WddmIsMsaaD32S8Srv(Cmd->CsUavs[i].Format))
                        return STATUS_INVALID_PARAMETER;
                    Ps4WddmBuildSrvDesc(Addrs->CsUavs[i], &Cmd->CsUavs[i], Dst);
                    if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
                    {
                        Dim[0] = (Cmd->CsUavs[i].Width != 0UL)
                            ? Cmd->CsUavs[i].Width
                            : (Cmd->CsUavs[i].ByteSize / 4UL);
                        Dim[1] = 1UL;
                        Dim[2] = 1UL;
                        Dim[3] = (Cmd->CsUavs[i].PitchBytes != 0UL) ? Cmd->CsUavs[i].PitchBytes : 4UL;
                    }
                    else
                    {
                        Dim[0] = Cmd->CsUavs[i].Width;
                        Dim[1] = (UavDim == PS4_3D_SRV_DIM_1D_ARRAY) ? DepthOrArray : Cmd->CsUavs[i].Height;
                        Dim[2] = DepthOrArray;
                        Dim[3] = MipLevels;
                    }
                }
            }
            UserData[0] = (ULONG)CsTblMc;
            UserData[1] = (ULONG)(CsTblMc >> 32);
            RtlCopyMemory(UserData + 2, CsTbl + PS4_3D_CS_TBL_CB_OFFSET / 4UL, 4UL * sizeof(ULONG));
            RtlCopyMemory(UserData + 6, CsTbl + PS4_3D_CS_TBL_UAV_OFFSET / 4UL, 4UL * sizeof(ULONG));
            RtlCopyMemory(UserData + 10, Threads, sizeof(Threads));
            for (i = 0; i < 3UL; ++i)
                UserData[13 + i] = Indirect ? 0UL : Cmd->DispatchGroups[i];

            CsRsrc1 = (Cmd->Cs.PgmRsrc1 != 0UL) ? Cmd->Cs.PgmRsrc1 : 0x000F0147UL;
            LdsBytes = Cmd->Cs.ParamCount;
            if (LdsBytes > 32768UL)
                LdsBytes = 32768UL;
            LdsBlocks = (LdsBytes + 511UL) / 512UL; /* CIK: 128 dwords = 512B per block */
            CsRsrc2 = Ps4WddmComputeRsrc2(Cmd->Cs.PgmRsrc2, LdsBlocks);
            Ps4WddmEmitComputeSetup(&Ib, Addrs->CsCode, CsRsrc1, CsRsrc2, Threads, UserData);
            if (ScratchRing != NULL)
            {
                Ps4WddmBuildScratchDescs(Cmd, Addrs->Scratch, SlotBytes);
                Ps4WddmEmitScratchRing(&Ib, ScratchRing, TRUE);
            }

            Ps4WddmEmitDispatch(&Ib, Cmd, Addrs->Indirect, PipelineStats, Predicated ? Addrs->Predicate : 0ULL);
            break;
        }

        case PS4_3D_OP_CLEAR_UAV:
        {
            const PS4_3D_SRV_BINDING *Uav = &Cmd->CsUavs[0];
            ULONG UavDesc[8];

            if (Addrs->CsUavs[0] == 0ULL)
                return STATUS_SUCCESS;

            if (Uav->Format == PS4_3D_FMT_S8_UINT_IN_Y || Ps4WddmIsMsaaD32S8Srv(Uav->Format))
                return STATUS_INVALID_PARAMETER;
            Ps4WddmBuildSrvDesc(Addrs->CsUavs[0], Uav, UavDesc);
            if (UavDesc[0] == 0UL && UavDesc[1] == 0UL)
                return STATUS_INVALID_PARAMETER;

            Ps4IbSurfaceSync(&Ib,
                             PM4_TC_WB_ACTION_ENA |
                             PM4_TC_ACTION_ENA |
                             PM4_TCL1_ACTION_ENA |
                             PM4_SH_ICACHE_ACTION_ENA);

            Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_STATIC_THREAD_MGMT_SE0, 2UL, TRUE);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_STATIC_THREAD_MGMT_SE2, 2UL, TRUE);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbWrite(&Ib, 0xFFFFFFFFUL);
            Ps4IbSetShReg(&Ib, mmCOMPUTE_RESOURCE_LIMITS, 0UL, TRUE);
            Ps4IbSetShReg(&Ib, mmCOMPUTE_TMPRING_SIZE, 0UL, TRUE);
            Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_START_X, 3UL, TRUE);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 0UL);
            Ps4IbWrite(&Ib, 0UL);

            if ((Uav->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
            {
                if ((Uav->Flags & PS4_3D_SRV_FLAG_TYPED_BUFFER) != 0UL)
                {
                    ULONG ElemCount = UavDesc[2];
                    ULONG GroupsX;

                    if (ElemCount == 0UL)
                        return STATUS_SUCCESS;
                    GroupsX = (ElemCount + 63UL) / 64UL;

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_NUM_THREAD_X, 3UL, TRUE);
                    Ps4IbWrite(&Ib, 64UL);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, 1UL);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_LO, 2UL, TRUE);
                    Ps4IbWrite(&Ib, (ULONG)(Gfx3d->CsClearTypedBufMcAddr >> 8));
                    Ps4IbWrite(&Ib, (ULONG)(Gfx3d->CsClearTypedBufMcAddr >> 40));

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_RSRC1, 2UL, TRUE);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC1_CS_CLEAR_TYPED_BUF);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC2_CS_CLEAR_TYPED_BUF);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_USER_DATA_0, 9UL, TRUE);
                    for (i = 0; i < 4; i++)
                        Ps4IbWrite(&Ib, UavDesc[i]);
                    Ps4IbWrite(&Ib, ElemCount);
                    for (i = 0; i < 4; i++)
                        Ps4IbWrite(&Ib, Cmd->ClearUavUint[i]);

                    Ps4IbWrite(&Ib, PM4_PACKET3_COMPUTE(PM4_DISPATCH_DIRECT, 3UL));
                    Ps4IbWrite(&Ib, GroupsX);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, CIK_COMPUTE_DISPATCH_INITIATOR);
                }
                else
                {
                    ULONG DwordCount = Uav->ByteSize / 4UL;
                    ULONG GroupsX;

                    if (DwordCount == 0UL)
                        return STATUS_SUCCESS;
                    GroupsX = (DwordCount + 63UL) / 64UL;

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_NUM_THREAD_X, 3UL, TRUE);
                    Ps4IbWrite(&Ib, 64UL);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, 1UL);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_LO, 2UL, TRUE);
                    Ps4IbWrite(&Ib, (ULONG)(Gfx3d->CsClearRawMcAddr >> 8));
                    Ps4IbWrite(&Ib, (ULONG)(Gfx3d->CsClearRawMcAddr >> 40));

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_RSRC1, 2UL, TRUE);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC1_CS_CLEAR_RAW);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC2_CS_CLEAR_RAW);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_USER_DATA_0, 6UL, TRUE);
                    for (i = 0; i < 4; i++)
                        Ps4IbWrite(&Ib, UavDesc[i]);
                    Ps4IbWrite(&Ib, DwordCount);
                    Ps4IbWrite(&Ib, Cmd->ClearUavUint[0]);

                    Ps4IbWrite(&Ib, PM4_PACKET3_COMPUTE(PM4_DISPATCH_DIRECT, 3UL));
                    Ps4IbWrite(&Ib, GroupsX);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, CIK_COMPUTE_DISPATCH_INITIATOR);
                }
            }
            else
            {
                ULONG UavDim = PS4_3D_SRV_FLAG_GET_DIM(Uav->Flags);
                ULONG Width = Uav->Width;
                ULONG Height = (Uav->Height != 0UL) ? Uav->Height : 1UL;
                ULONG DepthOrArray = (Uav->DepthOrArray != 0UL) ? Uav->DepthOrArray : 1UL;

                if (Width == 0UL)
                    return STATUS_SUCCESS;

                if (UavDim == PS4_3D_SRV_DIM_1D_ARRAY)
                {
                    ULONG GroupsX = (Width + 63UL) / 64UL;

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_NUM_THREAD_X, 3UL, TRUE);
                    Ps4IbWrite(&Ib, 64UL);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, 1UL);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_LO, 2UL, TRUE);
                    Ps4IbWrite(&Ib, (ULONG)(Gfx3d->CsClearImg1dDaMcAddr >> 8));
                    Ps4IbWrite(&Ib, (ULONG)(Gfx3d->CsClearImg1dDaMcAddr >> 40));

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_RSRC1, 2UL, TRUE);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC1_CS_CLEAR_IMG);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC2_CS_CLEAR_IMG_1D_DA);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_USER_DATA_0, 12UL, TRUE);
                    for (i = 0; i < 8; i++)
                        Ps4IbWrite(&Ib, UavDesc[i]);
                    for (i = 0; i < 4; i++)
                        Ps4IbWrite(&Ib, Cmd->ClearUavUint[i]);

                    Ps4IbWrite(&Ib, PM4_PACKET3_COMPUTE(PM4_DISPATCH_DIRECT, 3UL));
                    Ps4IbWrite(&Ib, GroupsX);
                    Ps4IbWrite(&Ib, DepthOrArray);
                    Ps4IbWrite(&Ib, 1UL);
                    Ps4IbWrite(&Ib, CIK_COMPUTE_DISPATCH_INITIATOR);
                }
                else
                {
                    BOOLEAN IsArray = (UavDim == PS4_3D_SRV_DIM_2D_ARRAY ||
                                       UavDim == PS4_3D_SRV_DIM_CUBE);
                    ULONGLONG KernelMc = IsArray
                        ? Gfx3d->CsClearImgDaMcAddr
                        : Gfx3d->CsClearImgMcAddr;
                    ULONG GroupsX = (Width + 7UL) / 8UL;
                    ULONG GroupsY = (Height + 7UL) / 8UL;

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_NUM_THREAD_X, 3UL, TRUE);
                    Ps4IbWrite(&Ib, 8UL);
                    Ps4IbWrite(&Ib, 8UL);
                    Ps4IbWrite(&Ib, 1UL);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_LO, 2UL, TRUE);
                    Ps4IbWrite(&Ib, (ULONG)(KernelMc >> 8));
                    Ps4IbWrite(&Ib, (ULONG)(KernelMc >> 40));

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_PGM_RSRC1, 2UL, TRUE);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC1_CS_CLEAR_IMG);
                    Ps4IbWrite(&Ib, PS4_GCN_RSRC2_CS_CLEAR_IMG);

                    Ps4IbSetShRegSeq(&Ib, mmCOMPUTE_USER_DATA_0, 12UL, TRUE);
                    for (i = 0; i < 8; i++)
                        Ps4IbWrite(&Ib, UavDesc[i]);
                    for (i = 0; i < 4; i++)
                        Ps4IbWrite(&Ib, Cmd->ClearUavUint[i]);

                    Ps4IbWrite(&Ib, PM4_PACKET3_COMPUTE(PM4_DISPATCH_DIRECT, 3UL));
                    Ps4IbWrite(&Ib, GroupsX);
                    Ps4IbWrite(&Ib, GroupsY);
                    Ps4IbWrite(&Ib, DepthOrArray);
                    Ps4IbWrite(&Ib, CIK_COMPUTE_DISPATCH_INITIATOR);
                }
            }

            Ps4IbWrite(&Ib, PM4_PACKET3(PM4_EVENT_WRITE, 0UL));
            Ps4IbWrite(&Ib, PM4_EVENT_CS_PARTIAL_FLUSH | (PM4_EVENT_INDEX_PARTIAL_FLUSH << 8));
            Ps4IbSurfaceSync(&Ib,
                             PM4_TC_WB_ACTION_ENA |
                             PM4_TC_ACTION_ENA |
                             PM4_TCL1_ACTION_ENA |
                             PM4_SH_KCACHE_ACTION_ENA);
            break;
        }

        default:
            return STATUS_NOT_SUPPORTED;
    }

    if (PredicateResource)
        Ps4IbEndConditional(&Ib, ResourcePredicateLength);
    if (Ib.Overflow)
        return STATUS_BUFFER_TOO_SMALL;

    KeMemoryBarrier();
    *OutIbMcAddr = IbMcAddr;
    *OutIbDwords = Ib.Pos;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gfx3dBuildTessTriProbeIb(PPS4_GFX3D_STATE Gfx3d, PS4_GFX7_TESS_TRI_BACKING *Backing,
                           ULONGLONG ReplacementMc, ULONG ReplacementDwords, ULONG ReplacementOffchip,
                           PULONG IbDwords)
{
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    PS4_IB_BUILDER Ib;
    ULONGLONG IbMc;
    PUCHAR IbCpu;
    ULONG DrawDwords;
    NTSTATUS Status;

    if (!IbDwords)
        return STATUS_INVALID_PARAMETER;
    *IbDwords = 0;
    if (!Gfx3d || !Gfx3d->Gmc || !Gfx3d->Gfx || !Backing || !Backing->Bo.CpuVa ||
        !Backing->Bo.Size || Backing->GpuReferenced || !Gfx3d->Initialized ||
        !Gfx3d->ShaderBo.GpuMcAddr ||
        Gfx3d->Gmc->PciDeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH ||
        Gfx3d->Gfx->Config.NumShaderEngines != 2UL ||
        Backing->FactorDwords != 0x6000UL || Backing->OffchipParam != 254UL ||
        Backing->Ls.Rsrc2 != 0UL)
        return STATUS_NOT_SUPPORTED;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
    Cmd.Topology = PS4_3D_TOPO_TRILIST; /* Overridden by the private packet fragment. */
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = 8UL;
    Cmd.RtvPitchBytes = 256UL;
    Cmd.ViewportWidth = Cmd.ViewportHeight = 8.0f;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 0xfUL;
    Cmd.ScissorLeft = 2;
    Cmd.ScissorTop = 5;
    Cmd.ScissorRight = 3;
    Cmd.ScissorBottom = 6;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
    Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
    Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
    Addrs.Rtv = Backing->RtvMc;
    Addrs.ProbeTessTri = Backing;
    IbCpu = (PUCHAR)Backing->Bo.CpuVa + (Backing->IbMc - Backing->Bo.GpuMcAddr);
    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, IbCpu, Backing->IbMc,
                                   PS4_TESS_TRI_IB_BYTES, &IbMc, &DrawDwords);
    if (!NT_SUCCESS(Status))
        return Status;
    if (IbMc != Backing->IbMc + PS4_WDDM_3D_SLOT_IB_OFF)
        return STATUS_INVALID_ADDRESS;

    Ps4IbInit(&Ib, (PULONG)(IbCpu + (IbMc - Backing->IbMc)),
              (PS4_TESS_TRI_IB_BYTES - (ULONG)(IbMc - Backing->IbMc)) / sizeof(ULONG));
    Ib.Pos = DrawDwords;
    if (!Ps4Gfx7EmitTessTriDetach(&Ib, Backing, ReplacementMc, ReplacementDwords, ReplacementOffchip))
        return Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
    Ps4WddmDisableRtv0(&Ib);
    if (Ib.Overflow)
        return STATUS_BUFFER_TOO_SMALL;

    *IbDwords = Ib.Pos;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4Gfx3dFinishTessTriProbeLocked(PPS4_GFX3D_STATE Gfx3d, PS4_GFX7_TESS_TRI_BACKING *Backing,
                                PULONGLONG Samples)
{
    NTSTATUS Status;

    if (!Backing->GpuReferenced || !Backing->Fence)
        return STATUS_INVALID_DEVICE_STATE;
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: tess tri wait for draw+detach fence=%I64u\n", Backing->Fence);
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Backing->Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    if (Status != STATUS_SUCCESS)
        return Status;
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: tess tri read ZPASS fence=%I64u\n", Backing->Fence);
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    if (!Ps4Gfx7ReadTessTriSamples(Backing, TRUE, Samples) || *Samples != 1ULL)
        Status = STATUS_DATA_ERROR;
    Ps4Gfx7ReleaseTessTriBacking(Gfx3d->Gmc, Backing, TRUE);
    return Status;
}

NTSTATUS
Ps4Gfx3dRetireTessTriProbe(PPS4_GFX3D_STATE Gfx3d, PS4_GFX7_TESS_TRI_BACKING *Backing,
                          PULONGLONG Samples)
{
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Backing || !Samples)
        return STATUS_INVALID_PARAMETER;
    *Samples = 0;
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dFinishTessTriProbeLocked(Gfx3d, Backing, Samples);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dRunTessTriProbe(PPS4_GFX3D_STATE Gfx3d, PS4_GFX7_TESS_TRI_BACKING *Backing,
                       ULONGLONG ReplacementMc, ULONG ReplacementDwords, ULONG ReplacementOffchip,
                       PULONGLONG Fence, PULONGLONG Samples)
{
    ULONG IbDwords;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Backing || !Fence || !Samples)
        return STATUS_INVALID_PARAMETER;
    *Fence = 0;
    *Samples = 0;
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: tess tri build IB\n");
    Status = Ps4Gfx3dBuildTessTriProbeIb(Gfx3d, Backing, ReplacementMc, ReplacementDwords,
                                        ReplacementOffchip, &IbDwords);
    if (!NT_SUCCESS(Status))
        goto Done;
    if (!Ps4Gfx7MarkTessTriSubmitted(Backing))
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: tess tri submit draw+detach, dwords=%lu\n", IbDwords);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, Backing->IbMc + PS4_WDDM_3D_SLOT_IB_OFF,
                            IbDwords, 0UL, Fence);
    if (Status != STATUS_SUCCESS || !*Fence)
    {
        if (Status == STATUS_SUCCESS)
            Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Backing->Fence = *Fence;
    Status = Ps4Gfx3dFinishTessTriProbeLocked(Gfx3d, Backing, Samples);

Done:
    if (Backing->GpuReferenced)
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: tess tri backing retained, fence=%I64u status=0x%08lx\n", *Fence, (ULONG)Status);
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeAdvancedRaster(PPS4_GFX3D_STATE Gfx3d)
{
    static const struct
    {
        const ULONG *Code;
        ULONG Bytes, Rsrc1, Rsrc2;
    } Shaders[3] = {
        {Ps4ProbeEsCode, sizeof(Ps4ProbeEsCode), PS4_PROBE_Es_RSRC1, PS4_PROBE_Es_RSRC2},
        {Ps4ProbeGsCode, sizeof(Ps4ProbeGsCode), PS4_PROBE_Gs_RSRC1, PS4_PROBE_Gs_RSRC2},
        {Ps4ProbeCopyVsCode, sizeof(Ps4ProbeCopyVsCode), PS4_PROBE_CopyVs_RSRC1, PS4_PROBE_CopyVs_RSRC2},
    };
    /* The scissor sample (1.5,6.5) is the exact GS point center. */
    const ULONG Align = 512UL;
    const ULONGLONG Limit = 1ULL << 40;
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    PS4_GFX7_ADVANCED_PROBE Probe = {0};
    PS4_IB_BUILDER Ib;
    PPS4_GPU_ALLOC Bo;
    ULONG EsBytes, GsBytes, i, CodeOffset, ZpassOffset, RtvOffset, SlotOffset, Bytes, Dwords;
    ULONGLONG Mc, IbMc, Fence = 0, Samples = 0;
    PUCHAR Cpu;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Gfx3d->Gmc || !Gfx3d->Gfx ||
        Gfx3d->Gmc->PciDeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH ||
        Gfx3d->Gfx->Config.NumShaderEngines != 2UL)
        return STATUS_NOT_SUPPORTED;

    if (!Ps4Gfx7PointGsRingSizes(2UL, PS4_PROBE_ES_ITEM_DWORDS, PS4_PROBE_GS_VERTEX_DWORDS,
                               PS4_PROBE_GS_MAX_VERTICES, &EsBytes, &GsBytes))
        return STATUS_INVALID_PARAMETER;
    Probe.RingBytes = (ULONGLONG)EsBytes + GsBytes;
    CodeOffset = (ULONG)Probe.RingBytes;
    ZpassOffset = CodeOffset + 4UL * 256UL;
    RtvOffset = ZpassOffset + ((sizeof(PS4_3D_OCCLUSION_RESULT) + 255UL) & ~255UL);
    SlotOffset = RtvOffset + 8UL * 256UL;
    Bytes = SlotOffset + PS4_TESS_TRI_IB_BYTES;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Bo = &Gfx3d->PointGsProbeBo;
    if (Gfx3d->AdvancedProbePending || Bo->Size)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Status = Ps4Gmc7VramAlloc(Gfx3d->Gmc, Bytes, Align, TRUE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;
    Cpu = Bo->CpuVa;
    Mc = Bo->GpuMcAddr;
    if (!Cpu || !Mc || (Mc & (Align - 1ULL)) || Bo->Size < Bytes ||
        Bo->Size > Limit || Mc > Limit - Bo->Size)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto FreeUnsubmitted;
    }

    Probe.RingMc = Mc;
    for (i = 0; i < RTL_NUMBER_OF(Probe.Stages); ++i)
    {
        ULONG Offset = CodeOffset + i * 256UL;
        RtlCopyMemory(Cpu + Offset, Shaders[i].Code, Shaders[i].Bytes);
        Probe.Stages[i].Address = Mc + Offset;
        Probe.Stages[i].Rsrc1 = Shaders[i].Rsrc1;
        Probe.Stages[i].Rsrc2 = Shaders[i].Rsrc2;
    }
    RtlCopyMemory(Cpu + CodeOffset + 3UL * 256UL, Ps4GcnPsOcclusionProbe, sizeof(Ps4GcnPsOcclusionProbe));
    RtlZeroMemory(Cpu + ZpassOffset, sizeof(PS4_3D_OCCLUSION_RESULT));
    Probe.ZpassMc = Mc + ZpassOffset;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
    Cmd.Topology = PS4_3D_TOPO_POINTLIST;
    Cmd.VertexOrIndexCount = 1UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = 8UL;
    Cmd.RtvPitchBytes = 256UL;
    Cmd.ViewportWidth = Cmd.ViewportHeight = 8.0f;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 0xfUL;
    Cmd.ScissorLeft = 1;
    Cmd.ScissorTop = 6;
    Cmd.ScissorRight = 2;
    Cmd.ScissorBottom = 7;
    /* The common raster builder requires VS metadata; the probe binds its
     * actual copy VS, including the user-data ABI, before the draw. */
    Cmd.Vs.CodeSizeBytes = Shaders[2].Bytes;
    Cmd.Vs.PgmRsrc1 = Probe.Stages[2].Rsrc1;
    Cmd.Vs.PgmRsrc2 = Probe.Stages[2].Rsrc2;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
    Addrs.VsCode = Probe.Stages[2].Address;
    Addrs.PsCode = Mc + CodeOffset + 3UL * 256UL;
    Addrs.Rtv = Mc + RtvOffset;
    Addrs.ProbeAdvanced = &Probe;
    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, Cpu + SlotOffset,
                                   Mc + SlotOffset, PS4_TESS_TRI_IB_BYTES, &IbMc, &Dwords);
    if (!NT_SUCCESS(Status))
        goto FreeUnsubmitted;
    if (IbMc != Mc + SlotOffset + PS4_WDDM_3D_SLOT_IB_OFF || !Dwords)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto FreeUnsubmitted;
    }
    Ps4IbInit(&Ib, (PULONG)(Cpu + (IbMc - Mc)),
              (PS4_TESS_TRI_IB_BYTES - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    Ib.Pos = Dwords;
    if (!Ps4Gfx7FinishAdvancedProbeIb(&Ib))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
        goto FreeUnsubmitted;
    }

    Gfx3d->AdvancedProbePending = TRUE;
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: advanced raster submit dwords=%lu\n", Ib.Pos);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, Ib.Pos, 0UL, &Fence);
    if (Status != STATUS_SUCCESS)
    {
        /* The blocking submit commits the IB only on success. */
        Gfx3d->AdvancedProbePending = FALSE;
        goto FreeUnsubmitted;
    }
    if (!Fence)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    if (Status != STATUS_SUCCESS)
        goto Done;
    Gfx3d->AdvancedProbePending = FALSE;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    if (!Ps4Gfx7ReadZpassCount((const volatile PS4_3D_OCCLUSION_RESULT *)(Cpu + ZpassOffset), &Samples) ||
        Samples != 1ULL)
        Status = STATUS_DATA_ERROR;
    else
        Gfx3d->PointGsProbePassed = TRUE;
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: advanced raster fence=%I64u samples=%I64u\n", Fence, Samples);
    goto Done;

FreeUnsubmitted:
    Ps4Gmc7VramFree(Gfx3d->Gmc, Bo);
Done:
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

/* Command state is too large for the kernel stack. */
typedef struct _PS4_GS_PROBE_WORK
{
    PS4_WDDM_3D_CMD Cmd;
    PS4_WDDM_3D_ADDRS Addrs;
    PS4_WDDM_3D_MRT Mrt;
} PS4_GS_PROBE_WORK;

#define PS4_GS_PROBE_TAG        '3G4P'
#define PS4_GS_PROBE_CODE_BYTES 4096UL
#define PS4_GS_PROBE_SLOT_BYTES 16384UL

/* Offsets of the parts after the rings in the probe allocation. */
typedef struct _PS4_GS_PROBE_LAYOUT
{
    ULONG Code, Data, Targets, Slots, Bytes;
} PS4_GS_PROBE_LAYOUT;

static BOOLEAN
Ps4GsProbeLayout(PS4_GS_PROBE_LAYOUT *Layout)
{
    ULONG i, EsBytes, GsBytes, RingBytes, MaxRing = 0UL;

    for (i = 0; i < RTL_NUMBER_OF(Ps4GsProbeCases); ++i)
    {
        if (!Ps4WddmGeometryGsRingSizes(Ps4GsProbeShaders[Ps4GsProbeCases[i].Shader].InputVertices,
                                        PS4_GS_PROBE_ES_ITEM_DWORDS, PS4_GS_PROBE_VERTEX_DWORDS,
                                        PS4_GS_PROBE_MAX_VERTICES, &EsBytes, &GsBytes, &RingBytes))
            return FALSE;
        if (RingBytes > MaxRing)
            MaxRing = RingBytes;
    }
    for (i = 0; i < RTL_NUMBER_OF(Ps4GsProbeShaders); ++i)
        if (Ps4GsProbeShaders[i].Bytes > PS4_GS_PROBE_CODE_BYTES)
            return FALSE;
    Layout->Code = (MaxRing + 4095UL) & ~4095UL;
    Layout->Data = Layout->Code + RTL_NUMBER_OF(Ps4GsProbeShaders) * PS4_GS_PROBE_CODE_BYTES;
    Layout->Targets = Layout->Data + 4096UL;
    Layout->Slots = Layout->Targets + 2UL * PS4_GS_PROBE_TARGET_BYTES;
    Layout->Bytes = Layout->Slots + RTL_NUMBER_OF(Ps4GsProbeCases) * PS4_GS_PROBE_SLOT_BYTES;
    return TRUE;
}

static VOID
Ps4GsProbeStage(PS4_3D_SHADER_BINDING *Binding, ULONG Shader, ULONGLONG CodeMc, PULONGLONG Address)
{
    *Address = CodeMc + Shader * PS4_GS_PROBE_CODE_BYTES;
    Binding->CodeAddress = *Address;
    Binding->CodeSizeBytes = Ps4GsProbeShaders[Shader].Bytes;
    Binding->PgmRsrc1 = Ps4GsProbeShaders[Shader].Rsrc1;
    Binding->PgmRsrc2 = Ps4GsProbeShaders[Shader].Rsrc2;
}

/* Fills the same record and addresses that a translated WDDM draw would carry. */
static BOOLEAN
Ps4GsProbeRecord(const PS4_GS_PROBE_CASE *Case, const PS4_GS_PROBE_LAYOUT *Layout,
                 ULONGLONG Mc, PS4_GS_PROBE_WORK *Work)
{
    PS4_WDDM_3D_CMD *Cmd = &Work->Cmd;
    PS4_WDDM_3D_ADDRS *Addrs = &Work->Addrs;
    const PS4_GS_PROBE_SHADER *Shader = &Ps4GsProbeShaders[Case->Shader];
    const ULONGLONG CodeMc = Mc + Layout->Code, DataMc = Mc + Layout->Data;
    const ULONGLONG TargetMc = Mc + Layout->Targets;
    ULONG i, EsBytes, GsBytes, RingBytes;

    if (!Ps4WddmGeometryGsRingSizes(Shader->InputVertices, PS4_GS_PROBE_ES_ITEM_DWORDS,
                                    PS4_GS_PROBE_VERTEX_DWORDS, PS4_GS_PROBE_MAX_VERTICES,
                                    &EsBytes, &GsBytes, &RingBytes))
        return FALSE;
    RtlZeroMemory(Work, sizeof(*Work));
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Size = sizeof(*Cmd);
    Cmd->Version = Case->Mrt ? PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT
                             : PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS;
    if (PS4_3D_TOPO_IS_ADJACENCY(Case->Topology))
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_ADJACENCY;
    Cmd->Op = PS4_3D_OP_DRAW;
    Cmd->Topology = Case->Topology;
    Cmd->VertexOrIndexCount = Case->VertexCount;
    Cmd->InstanceCount = 1UL;
    Cmd->CullMode = PS4_3D_CULL_NONE;
    Cmd->RtvFormat = PS4_3D_FMT_R32G32B32A32_FLOAT;
    Cmd->RtvWidth = PS4_GS_PROBE_WIDTH;
    Cmd->RtvHeight = PS4_GS_PROBE_HEIGHT;
    Cmd->RtvPitchBytes = PS4_GS_PROBE_PITCH_BYTES;
    Cmd->ViewportWidth = (float)PS4_GS_PROBE_WIDTH;
    Cmd->ViewportHeight = (float)PS4_GS_PROBE_HEIGHT;
    Cmd->ViewportMaxDepth = 1.0f;
    Cmd->ColorWriteMask = 0xFUL;
    Cmd->RtvAddress = Addrs->Rtv = TargetMc;

    Ps4GsProbeStage(&Cmd->Vs, PS4_GS_PROBE_ES, CodeMc, &Addrs->VsCode);
    Ps4GsProbeStage(&Cmd->Ps, Case->Mrt ? PS4_GS_PROBE_PS_MRT : PS4_GS_PROBE_PS, CodeMc, &Addrs->PsCode);
    Ps4GsProbeStage(&Cmd->PointGs.Gs, Case->Shader, CodeMc, &Addrs->GsCode);
    Ps4GsProbeStage(&Cmd->PointGs.GsCopyVs, PS4_GS_PROBE_COPY_VS, CodeMc, &Addrs->GsCopyVsCode);
    Cmd->Vs.ParamCount = Cmd->Ps.ParamCount = 2UL;
    Cmd->Ps.PsInputEna = PS4_GS_PROBE_PS_INPUT_ENA;
    Cmd->Ps.PsInputCntl[1] = 1UL;
    Cmd->PointGs.RingAddress = Addrs->PointGsRing = Mc;
    Cmd->PointGs.RingBytes = RingBytes;
    Cmd->PointGs.EsItemDwords = PS4_GS_PROBE_ES_ITEM_DWORDS;
    Cmd->PointGs.GsVertexDwords = PS4_GS_PROBE_VERTEX_DWORDS;
    Cmd->PointGs.MaxVertices = PS4_GS_PROBE_MAX_VERTICES;
    Cmd->PointGs.OutputPrimitive = Shader->OutputPrimitive;
    Cmd->PointGs.InputVertices = Shader->InputVertices;
    Cmd->PointGs.Instances = Shader->Instances;

    if (Shader->UsesTable)
    {
        PS4_3D_SRV_BINDING *Texture = &Cmd->PsSrvs[PS4_GS_PROBE_TEXTURE_SLOT];
        PS4_3D_SRV_BINDING *Raw = &Cmd->PsSrvs[PS4_GS_PROBE_RAW_SLOT];

        RtlFillMemory(&Cmd->GsBindings, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved),
                      PS4_3D_GS_BINDING_UNUSED);
        Cmd->GsBindings.Cbs[0] = PS4_GS_PROBE_VS_CB_SLOT;
        Cmd->GsBindings.Cbs[13] = PS4_3D_MAX_VS_CBS + PS4_GS_PROBE_PS_CB_SLOT;
        Cmd->GsBindings.Samplers[0] = PS4_3D_MAX_PS_SAMPLERS + PS4_GS_PROBE_PS_SAMPLER;
        Cmd->GsBindings.Srvs[0] = PS4_GS_PROBE_TEXTURE_SLOT;
        Cmd->GsBindings.Srvs[1] = PS4_GS_PROBE_RAW_SLOT;
        Cmd->VsCbs[PS4_GS_PROBE_VS_CB_SLOT].Address = Addrs->VsCbs[PS4_GS_PROBE_VS_CB_SLOT] =
            DataMc + PS4_GS_PROBE_CB0_OFFSET;
        Cmd->VsCbs[PS4_GS_PROBE_VS_CB_SLOT].ByteSize = 16UL;
        Cmd->PsCbs[PS4_GS_PROBE_PS_CB_SLOT].Address = Addrs->PsCbs[PS4_GS_PROBE_PS_CB_SLOT] =
            DataMc + PS4_GS_PROBE_CB13_OFFSET;
        Cmd->PsCbs[PS4_GS_PROBE_PS_CB_SLOT].ByteSize = 32UL;
        Texture->Address = Addrs->PsSrvs[PS4_GS_PROBE_TEXTURE_SLOT] = DataMc + PS4_GS_PROBE_TEXTURE_OFFSET;
        Texture->Format = PS4_3D_FMT_R32G32B32A32_FLOAT;
        Texture->Width = 2UL;
        Texture->Height = Texture->DepthOrArray = Texture->MipLevels = 1UL;
        Texture->PitchBytes = 256UL;
        Texture->ByteSize = 256UL;
        Texture->Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D);
        Raw->Address = Addrs->PsSrvs[PS4_GS_PROBE_RAW_SLOT] = DataMc + PS4_GS_PROBE_RAW_OFFSET;
        Raw->Format = PS4_3D_FMT_R32_UINT;
        Raw->Width = 8UL;
        Raw->Height = Raw->DepthOrArray = Raw->MipLevels = 1UL;
        Raw->PitchBytes = Raw->ByteSize = 32UL;
        Raw->Flags = PS4_3D_SRV_FLAG_BUFFER;
    }
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        Cmd->PsSamplers[i].AddressU = Cmd->PsSamplers[i].AddressV =
            Cmd->PsSamplers[i].AddressW = PS4_3D_ADDR_CLAMP;
        Cmd->PsSamplers[i].ComparisonFunc = PS4_3D_CMP_NEVER;
        Cmd->VsSamplers[i] = Cmd->PsSamplers[i];
    }
    if (Case->Mrt)
    {
        PS4_3D_MRT_DRAW *Mrt = Ps4WddmMrtMutable(Cmd);

        Mrt->ExportMask = Work->Mrt.ExportMask = 3UL;
        Mrt->Rtvs[0].Address = Work->Mrt.Rtvs[0].Address = TargetMc + PS4_GS_PROBE_TARGET_BYTES;
        Mrt->Rtvs[0].Format = Work->Mrt.Rtvs[0].Format = PS4_3D_FMT_R32G32B32A32_FLOAT;
        Mrt->Rtvs[0].Width = Work->Mrt.Rtvs[0].Width = PS4_GS_PROBE_WIDTH;
        Mrt->Rtvs[0].Height = Work->Mrt.Rtvs[0].Height = PS4_GS_PROBE_HEIGHT;
        Mrt->Rtvs[0].PitchBytes = Work->Mrt.Rtvs[0].PitchBytes = PS4_GS_PROBE_PITCH_BYTES;
        Mrt->Rtvs[0].ColorWriteMask = Work->Mrt.Rtvs[0].ColorWriteMask = 0xFUL;
        Addrs->Mrt = &Work->Mrt;
    }
    Addrs->ProbeGeometryGs = TRUE;
    return Ps4WddmValidPointGsDraw(Cmd);
}

/* Runs one probe record in its own slot and waits for it. *Unsubmitted turns
 * FALSE once the GPU may reference the allocation. */
static NTSTATUS
Ps4GsProbeRunLocked(PPS4_GFX3D_STATE Gfx3d, PS4_GS_PROBE_WORK *Work, PUCHAR SlotCpu,
                    ULONGLONG SlotMc, PBOOLEAN Unsubmitted)
{
    PS4_IB_BUILDER Ib;
    ULONGLONG IbMc, Fence = 0ULL;
    ULONG Dwords;
    NTSTATUS Status;

    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Work->Cmd, &Work->Addrs, TRUE, SlotCpu, SlotMc,
                                   PS4_GS_PROBE_SLOT_BYTES, &IbMc, &Dwords);
    if (!NT_SUCCESS(Status))
        return Status;
    if (IbMc != SlotMc + PS4_WDDM_3D_SLOT_IB_OFF || !Dwords)
        return STATUS_INVALID_DEVICE_STATE;
    Ps4IbInit(&Ib, (PULONG)(SlotCpu + PS4_WDDM_3D_SLOT_IB_OFF),
              (PS4_GS_PROBE_SLOT_BYTES - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    Ib.Pos = Dwords;
    if (!Ps4Gfx7FinishAdvancedProbeIb(&Ib))
        return STATUS_BUFFER_TOO_SMALL;

    Gfx3d->AdvancedProbePending = TRUE;
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, Ib.Pos, 0UL, &Fence);
    if (Status != STATUS_SUCCESS)
    {
        /* The blocking submit commits the IB only on success. */
        Gfx3d->AdvancedProbePending = FALSE;
        return NT_SUCCESS(Status) ? STATUS_IO_TIMEOUT : Status;
    }
    *Unsubmitted = FALSE;
    if (!Fence)
        return STATUS_INVALID_DEVICE_STATE;
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    if (Status != STATUS_SUCCESS)
        return NT_SUCCESS(Status) ? STATUS_IO_TIMEOUT : Status;
    Gfx3d->AdvancedProbePending = FALSE;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gfx3dProbeGeometryGs(PPS4_GFX3D_STATE Gfx3d)
{
    const ULONGLONG Limit = 1ULL << 40;
    PS4_GS_PROBE_LAYOUT Layout;
    PS4_GS_PROBE_WORK *Work;
    PPS4_GPU_ALLOC Bo;
    ULONG i, k, Target, FirstBad, Errors;
    ULONGLONG Mc;
    PUCHAR Cpu;
    PULONG Pixels;
    BOOLEAN Unsubmitted = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Gfx3d->Gmc || !Gfx3d->Gfx ||
        Gfx3d->Gmc->PciDeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH ||
        Gfx3d->Gfx->Config.NumShaderEngines != 2UL)
        return STATUS_NOT_SUPPORTED;
    Gfx3d->GeometryGsProbePassed = FALSE;
    if (!Ps4GsProbeLayout(&Layout))
        return STATUS_INVALID_PARAMETER;
    Work = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Work), PS4_GS_PROBE_TAG);
    if (!Work)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Bo = &Gfx3d->GeometryGsProbeBo;
    if (Gfx3d->AdvancedProbePending || !Gfx3d->PointGsProbePassed || Bo->Size)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Status = Ps4Gmc7VramAlloc(Gfx3d->Gmc, Layout.Bytes, 4096UL, TRUE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;
    Unsubmitted = TRUE;
    Cpu = Bo->CpuVa;
    Mc = Bo->GpuMcAddr;
    if (!Cpu || !Mc || (Mc & 4095ULL) || Bo->Size < Layout.Bytes ||
        Bo->Size > Limit || Mc > Limit - Bo->Size)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Done;
    }

    for (i = 0; i < RTL_NUMBER_OF(Ps4GsProbeShaders); ++i)
        RtlCopyMemory(Cpu + Layout.Code + i * PS4_GS_PROBE_CODE_BYTES,
                      Ps4GsProbeShaders[i].Code, Ps4GsProbeShaders[i].Bytes);
    for (i = 0; i < PS4_GS_PROBE_DATA_BYTES; i += sizeof(ULONG))
        *(PULONG)(Cpu + Layout.Data + i) = Ps4GsProbeData(i);
    Pixels = (PULONG)(Cpu + Layout.Targets);

    for (i = 0; i < RTL_NUMBER_OF(Ps4GsProbeCases); ++i)
    {
        const PS4_GS_PROBE_CASE *Case = &Ps4GsProbeCases[i];
        const ULONG Slot = Layout.Slots + i * PS4_GS_PROBE_SLOT_BYTES;

        for (k = 0; k < 2UL * PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++k)
            Pixels[k] = PS4_GS_PROBE_GUARD;
        if (!Ps4GsProbeRecord(Case, &Layout, Mc, Work))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: geometry GS case=%lu topology=%lu submit\n",
                  i, (ULONG)Case->Topology);
        Status = Ps4GsProbeRunLocked(Gfx3d, Work, Cpu + Slot, Mc + Slot, &Unsubmitted);
        if (Status != STATUS_SUCCESS)
            goto Done;
        for (Target = 0; Target < 2UL; ++Target)
        {
            const volatile ULONG *Color = Pixels + Target * PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG);

            Errors = Ps4GsProbeCheckTarget(Case, Target, Color, &FirstBad);
            Ps4GpuLog(Ps4GpuLogProbe,
                      "ps4gpu: geometry GS case=%lu topology=%lu target=%lu errors=%lu first=%lu "
                      "actual=%08lx %08lx %08lx %08lx\n",
                      i, (ULONG)Case->Topology, Target, Errors, FirstBad,
                      Color[FirstBad & ~3UL], Color[(FirstBad & ~3UL) + 1UL],
                      Color[(FirstBad & ~3UL) + 2UL], Color[(FirstBad & ~3UL) + 3UL]);
            if (Errors)
                Status = STATUS_DATA_ERROR;
        }
        if (Status != STATUS_SUCCESS)
            goto Done;
    }
    Gfx3d->GeometryGsProbePassed = TRUE;

Done:
    /* Once submitted, the ring registers may keep referencing the allocation. */
    if (Unsubmitted)
        Ps4Gmc7VramFree(Gfx3d->Gmc, Bo);
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    ExFreePoolWithTag(Work, PS4_GS_PROBE_TAG);
    return Status;
}

/* ------------------------------------------------ general tessellation probe -- */

/* Offsets of the parts after the rings in the probe allocation. */
typedef struct _PS4_TESS_PROBE_LAYOUT
{
    ULONG Code, Target, Slots, Bytes;
} PS4_TESS_PROBE_LAYOUT;

/* Offset of a program behind Layout->Code: LS, HS and DS of each pipeline, then the PS. */
static ULONG
Ps4TessProbeCodeOffset(ULONG Program)
{
    ULONG i, Offset = 0UL;

    for (i = 0; i < Program; ++i)
        Offset += (Ps4TessProbePipelines[i / 3UL].Stages[i % 3UL].Bytes + 255UL) & ~255UL;
    return Offset;
}

/* The DS of the register dump follows the PS. */
static ULONG
Ps4TessProbeDumpOffset(VOID)
{
    return Ps4TessProbeCodeOffset(3UL * RTL_NUMBER_OF(Ps4TessProbePipelines)) +
           ((Ps4TessProbePs.Bytes + 255UL) & ~255UL);
}

static VOID
Ps4TessProbeLayout(PS4_TESS_PROBE_LAYOUT *Layout)
{
    /* The instruction prefetch may read behind the last program. */
    const ULONG CodeBytes = Ps4TessProbeDumpOffset() + sizeof(Ps4TessProbeDumpDsCode) + 256UL;

    Layout->Code = (PS4_GFX7_TESS_RING_BYTES + 4095UL) & ~4095UL;
    Layout->Target = (Layout->Code + CodeBytes + 4095UL) & ~4095UL;
    Layout->Slots = (Layout->Target + PS4_TESS_PROBE_TARGET_BYTES + 4095UL) & ~4095UL;
    Layout->Bytes = Layout->Slots + (RTL_NUMBER_OF(Ps4TessProbeCases) + 1UL) * PS4_GS_PROBE_SLOT_BYTES;
}

static ULONGLONG
Ps4TessProbeBind(PS4_3D_SHADER_BINDING *Binding, const PS4_TESS_PROBE_SHADER *Shader, ULONGLONG Address)
{
    Binding->CodeAddress = Address;
    Binding->CodeSizeBytes = Shader->Bytes;
    Binding->PgmRsrc1 = Shader->Rsrc1;
    Binding->PgmRsrc2 = Shader->Rsrc2;
    return Address;
}

static BOOLEAN
Ps4TessProbeRecord(const PS4_TESS_PROBE_CASE *Case, const PS4_TESS_PROBE_LAYOUT *Layout,
                   ULONGLONG Mc, PS4_GS_PROBE_WORK *Work)
{
    PS4_WDDM_3D_CMD *Cmd = &Work->Cmd;
    PS4_WDDM_3D_ADDRS *Addrs = &Work->Addrs;
    PS4_3D_TESS_DRAW *Tess = &Cmd->Tess;
    const PS4_TESS_PROBE_PIPELINE *Pipeline = &Ps4TessProbePipelines[Case->Pipeline];
    const ULONGLONG CodeMc = Mc + Layout->Code;
    const ULONG First = 3UL * Case->Pipeline;

    RtlZeroMemory(Work, sizeof(*Work));
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Size = sizeof(*Cmd);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    Cmd->Op = PS4_3D_OP_DRAW;
    Cmd->Topology = PS4_3D_TOPO_PATCHLIST;
    Cmd->VertexOrIndexCount = Case->Patches * Pipeline->InputPoints;
    Cmd->InstanceCount = 1UL;
    Cmd->CullMode = Case->CullBack ? PS4_3D_CULL_BACK : PS4_3D_CULL_NONE;
    Cmd->RtvFormat = PS4_3D_FMT_R32G32B32A32_FLOAT;
    Cmd->RtvWidth = PS4_TESS_PROBE_WIDTH;
    Cmd->RtvHeight = PS4_TESS_PROBE_HEIGHT;
    Cmd->RtvPitchBytes = PS4_TESS_PROBE_PITCH_BYTES;
    Cmd->ViewportWidth = (float)PS4_TESS_PROBE_WIDTH;
    Cmd->ViewportHeight = (float)PS4_TESS_PROBE_HEIGHT;
    Cmd->ViewportMaxDepth = 1.0f;
    Cmd->ColorWriteMask = 0xFUL;
    Cmd->RtvAddress = Addrs->Rtv = Mc + Layout->Target;

    Addrs->VsCode = Ps4TessProbeBind(&Cmd->Vs, &Pipeline->Stages[0], CodeMc + Ps4TessProbeCodeOffset(First));
    Addrs->PsCode = Ps4TessProbeBind(&Cmd->Ps, &Ps4TessProbePs,
                                     CodeMc + Ps4TessProbeCodeOffset(3UL * RTL_NUMBER_OF(Ps4TessProbePipelines)));
    Cmd->Vs.ParamCount = Cmd->Ps.ParamCount = 1UL; /* DS to PS. */
    Cmd->Ps.PsInputEna = PS4_TESS_PROBE_PS_INPUT_ENA;

    Addrs->TessHsCode = Ps4TessProbeBind(&Tess->Hs, &Pipeline->Stages[1],
                                         CodeMc + Ps4TessProbeCodeOffset(First + 1UL));
    Addrs->TessDsCode = Ps4TessProbeBind(&Tess->Ds, &Pipeline->Stages[2],
                                         CodeMc + Ps4TessProbeCodeOffset(First + 2UL));
    Tess->RingAddress = Addrs->TessRing = Mc;
    Tess->RingBytes = PS4_GFX7_TESS_RING_BYTES;
    Tess->Config = Ps4WddmTessConfig(Pipeline->Domain, Pipeline->Partitioning, Pipeline->Topology,
                                     Pipeline->InputPoints, Pipeline->OutputPoints);
    Tess->LdsBytesPerPatch = Pipeline->LdsBytesPerPatch;
    Tess->OffchipBytesPerPatch = Pipeline->OffchipBytesPerPatch;
    Tess->Flags = Pipeline->UsesPrimitiveId ? PS4_3D_TESS_USES_PRIMITIVE_ID : 0UL;
    Addrs->ProbeTess = TRUE;
    return Ps4WddmValidTessDraw(Cmd);
}

/* Logs what the hull shaders wrote: every group starts with the control word. */
static VOID
Ps4TessProbeLogFactors(ULONG Case, const volatile ULONG *Factors)
{
    ULONG i, Groups = 0UL;

    for (i = 0; i < PS4_GFX7_TESS_FACTOR_DWORDS; ++i)
    {
        if (Factors[i] != PS4_TESS_PROBE_CONTROL_WORD)
            continue;
        if (++Groups <= 4UL && i + 6UL < PS4_GFX7_TESS_FACTOR_DWORDS)
            Ps4GpuLog(Ps4GpuLogProbe,
                      "ps4gpu: tessellation case=%lu factor ring dword=%lu %08lx %08lx %08lx %08lx %08lx %08lx\n",
                      Case, i, Factors[i + 1UL], Factors[i + 2UL], Factors[i + 3UL], Factors[i + 4UL],
                      Factors[i + 5UL], Factors[i + 6UL]);
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation case=%lu factor ring groups=%lu\n", Case, Groups);
}

/* Logs the start of the off-chip blocks that hull shaders wrote: control points as the HS
 * read them from LDS. */
static VOID
Ps4TessProbeLogOffchip(ULONG Case, const volatile ULONG *Offchip)
{
    ULONG Block, i, Written = 0UL;

    for (Block = 0; Block < PS4_GFX7_TESS_OFFCHIP_BLOCKS; ++Block)
    {
        const volatile ULONG *Data = Offchip + Block * (PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES / sizeof(ULONG));

        for (i = 0; i < PS4_TESS_PROBE_OFFCHIP_HEAD && Data[i] == PS4_TESS_PROBE_OFFCHIP_FILL; ++i)
            ;
        if (i == PS4_TESS_PROBE_OFFCHIP_HEAD)
            continue;
        if (++Written <= 4UL)
            Ps4GpuLog(Ps4GpuLogProbe,
                      "ps4gpu: tessellation case=%lu off-chip block=%lu %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx\n",
                      Case, Block, Data[0], Data[1], Data[2], Data[3], Data[4], Data[5], Data[6], Data[7]);
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation case=%lu off-chip blocks=%lu\n", Case, Written);
}

/* Logs the input registers of the dump DS for a patch of each thread group. */
static VOID
Ps4TessProbeLogDump(const volatile PS4_TESS_PROBE_DUMP *Dump)
{
    static const UCHAR Patches[] = {0, 1, 16, 32};
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Patches); ++i)
    {
        const volatile PS4_TESS_PROBE_DUMP *Record = &Dump[Patches[i]];

        Ps4GpuLog(Ps4GpuLogProbe,
                  "ps4gpu: tessellation DS patch=%lu s16=%08lx s17=%08lx v2=%08lx v3=%08lx s10=%08lx "
                  "v0=%08lx v1=%08lx one=%08lx\n",
                  (ULONG)Patches[i], Record->S16, Record->S17, Record->PatchInGroup, Record->PrimitiveId,
                  Record->PatchesPerGroup, Record->U, Record->V, Record->One);
    }
}

/* Compares the target of a completed case and logs what a failure needs. */
static BOOLEAN
Ps4TessProbeCheck(ULONG Index, const volatile ULONG *Target, const volatile ULONG *Factors,
                  const volatile ULONG *Offchip)
{
    const PS4_TESS_PROBE_CASE *Case = &Ps4TessProbeCases[Index];
    const PS4_TESS_PROBE_PIPELINE *Pipeline = &Ps4TessProbePipelines[Case->Pipeline];
    const ULONG Patches = Ps4Gfx7PlanTessPatches(Pipeline->InputPoints, Pipeline->OutputPoints,
                                                 Pipeline->LdsBytesPerPatch, Pipeline->OffchipBytesPerPatch);
    ULONG FirstBad, Expected, Written, X, Y, Patch, Errors;

    Errors = Ps4TessProbeCheckTarget(Case, Target, &FirstBad, &Expected, &Written);
    Ps4GpuLog(Ps4GpuLogProbe,
              "ps4gpu: tessellation case=%lu (%s) patches=%lu per-group=%lu groups=%lu pixels=%lu errors=%lu%s\n",
              Index, Case->Name, (ULONG)Case->Patches, Patches, (Case->Patches + Patches - 1UL) / Patches,
              Written, Errors, Case->Diagnostic ? " (diagnostic only)" : "");
    if (Errors == 0UL)
        return TRUE;
    X = FirstBad / 4UL % PS4_TESS_PROBE_PITCH;
    Y = FirstBad / 4UL / PS4_TESS_PROBE_PITCH;
    Patch = Ps4TessProbePatch(Case, X, Y);
    Ps4GpuLog(Ps4GpuLogProbe,
              "ps4gpu: tessellation case=%lu first=%lu x=%lu y=%lu.%lu patch=%ld expected=%08lx "
              "actual=%08lx %08lx %08lx %08lx\n",
              Index, FirstBad, X, Y, FirstBad % 4UL, (LONG)Patch, Expected, Target[FirstBad & ~3UL],
              Target[(FirstBad & ~3UL) + 1UL], Target[(FirstBad & ~3UL) + 2UL], Target[(FirstBad & ~3UL) + 3UL]);
    if (Patch != MAXULONG)
        Ps4GpuLog(Ps4GpuLogProbe,
                  "ps4gpu: tessellation case=%lu patch=%lu wants factors %lu %lu %lu %lu %lu %lu of %lu\n",
                  Index, Patch, Ps4TessProbeFactor(Case, Patch, 0UL), Ps4TessProbeFactor(Case, Patch, 1UL),
                  Ps4TessProbeFactor(Case, Patch, 2UL), Ps4TessProbeFactor(Case, Patch, 3UL),
                  Ps4TessProbeFactor(Case, Patch, 4UL), Ps4TessProbeFactor(Case, Patch, 5UL), Pipeline->FactorDwords);
    Ps4TessProbeLogFactors(Index, Factors);
    Ps4TessProbeLogOffchip(Index, Offchip);
    return FALSE;
}

NTSTATUS
Ps4Gfx3dProbeTessellation(PPS4_GFX3D_STATE Gfx3d)
{
    const ULONGLONG Limit = 1ULL << 40;
    PS4_TESS_PROBE_LAYOUT Layout;
    PS4_GS_PROBE_WORK *Work;
    PPS4_GPU_ALLOC Bo;
    PULONG Target, Factors, Offchip;
    ULONGLONG Mc;
    PUCHAR Cpu;
    ULONG i, k;
    BOOLEAN Unsubmitted = FALSE, Passed = TRUE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Gfx3d->Gmc || !Gfx3d->Gfx ||
        Gfx3d->Gmc->PciDeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH ||
        Gfx3d->Gfx->Config.NumShaderEngines != 2UL)
        return STATUS_NOT_SUPPORTED;
    Gfx3d->TessProbePassed = FALSE;
    Ps4TessProbeLayout(&Layout);
    Work = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Work), PS4_GS_PROBE_TAG);
    if (!Work)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Bo = &Gfx3d->TessProbeBo;
    if (Gfx3d->AdvancedProbePending || Bo->Size)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Status = Ps4Gmc7VramAlloc(Gfx3d->Gmc, Layout.Bytes, 65536UL, TRUE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;
    Unsubmitted = TRUE;
    Cpu = Bo->CpuVa;
    Mc = Bo->GpuMcAddr;
    if (!Cpu || !Mc || (Mc & 4095ULL) || Bo->Size < Layout.Bytes ||
        Bo->Size > Limit || Mc > Limit - Bo->Size)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Done;
    }

    RtlZeroMemory(Cpu + Layout.Code, Layout.Target - Layout.Code);
    for (i = 0; i < 3UL * RTL_NUMBER_OF(Ps4TessProbePipelines); ++i)
        RtlCopyMemory(Cpu + Layout.Code + Ps4TessProbeCodeOffset(i),
                      Ps4TessProbePipelines[i / 3UL].Stages[i % 3UL].Code,
                      Ps4TessProbePipelines[i / 3UL].Stages[i % 3UL].Bytes);
    RtlCopyMemory(Cpu + Layout.Code + Ps4TessProbeCodeOffset(i), Ps4TessProbePs.Code, Ps4TessProbePs.Bytes);
    RtlCopyMemory(Cpu + Layout.Code + Ps4TessProbeDumpOffset(), Ps4TessProbeDumpDsCode, sizeof(Ps4TessProbeDumpDsCode));
    Target = (PULONG)(Cpu + Layout.Target);
    Factors = (PULONG)(Cpu + PS4_GFX7_TESS_OFFCHIP_BYTES);
    Offchip = (PULONG)Cpu;
    for (k = 0; k < PS4_GFX7_TESS_OFFCHIP_BYTES / sizeof(ULONG); ++k)
        Offchip[k] = PS4_TESS_PROBE_OFFCHIP_FILL;

    /* A wrong image does not stop the probe: the later cases help to find the cause. */
    for (i = 0; i < RTL_NUMBER_OF(Ps4TessProbeCases); ++i)
    {
        const ULONG Slot = Layout.Slots + i * PS4_GS_PROBE_SLOT_BYTES;

        for (k = 0; k < PS4_TESS_PROBE_TARGET_BYTES / sizeof(ULONG); ++k)
            Target[k] = PS4_TESS_PROBE_GUARD;
        for (k = 0; k < PS4_GFX7_TESS_FACTOR_DWORDS; ++k)
            Factors[k] = PS4_TESS_PROBE_GUARD;
        for (k = 0; k < PS4_GFX7_TESS_OFFCHIP_BLOCKS * PS4_TESS_PROBE_OFFCHIP_HEAD; ++k)
            Offchip[k / PS4_TESS_PROBE_OFFCHIP_HEAD * (PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES / sizeof(ULONG)) +
                    k % PS4_TESS_PROBE_OFFCHIP_HEAD] = PS4_TESS_PROBE_OFFCHIP_FILL;
        Status = STATUS_INVALID_PARAMETER;
        if (Ps4TessProbeRecord(&Ps4TessProbeCases[i], &Layout, Mc, Work))
            Status = Ps4GsProbeRunLocked(Gfx3d, Work, Cpu + Slot, Mc + Slot, &Unsubmitted);
        if (Status != STATUS_SUCCESS)
        {
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation case=%lu (%s) did not run, status=0x%08lx\n",
                      i, Ps4TessProbeCases[i].Name, (ULONG)Status);
            /* On a hang, this tells whether the hull shaders ran. */
            if (Gfx3d->AdvancedProbePending)
                Ps4TessProbeLogFactors(i, Factors);
            goto Done;
        }
        if (!Ps4TessProbeCheck(i, Target, Factors, Offchip) && !Ps4TessProbeCases[i].Diagnostic)
            Passed = FALSE;
    }
    /* After a wrong image, the first pipeline runs again with a DS that stores its registers. */
    if (!Passed && Ps4TessProbeRecord(&Ps4TessProbeCases[0], &Layout, Mc, Work))
    {
        const ULONG Slot = Layout.Slots + i * PS4_GS_PROBE_SLOT_BYTES;

        Work->Cmd.Tess.Ds.CodeAddress = Work->Addrs.TessDsCode = Mc + Layout.Code + Ps4TessProbeDumpOffset();
        Work->Cmd.Tess.Ds.CodeSizeBytes = sizeof(Ps4TessProbeDumpDsCode);
        Work->Cmd.Tess.Ds.PgmRsrc1 = PS4_TESS_PROBE_DUMP_RSRC1;
        Work->Cmd.Tess.Ds.PgmRsrc2 = PS4_TESS_PROBE_DUMP_RSRC2;
        Status = Ps4GsProbeRunLocked(Gfx3d, Work, Cpu + Slot, Mc + Slot, &Unsubmitted);
        if (Status != STATUS_SUCCESS)
        {
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation DS dump did not run, status=0x%08lx\n", (ULONG)Status);
            goto Done;
        }
        Ps4TessProbeLogDump((const volatile PS4_TESS_PROBE_DUMP *)(Cpu + PS4_TESS_PROBE_DUMP_OFFSET));
    }
    Status = Passed ? STATUS_SUCCESS : STATUS_DATA_ERROR;
    Gfx3d->TessProbePassed = Passed;

Done:
    /* Once submitted, the ring registers may keep referencing the allocation. */
    if (Unsubmitted)
        Ps4Gmc7VramFree(Gfx3d->Gmc, Bo);
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    ExFreePoolWithTag(Work, PS4_GS_PROBE_TAG);
    return Status;
}

/* ------------------------------------- geometry and stream output behind patches -- */

/* Offsets of the parts after the ES-GS and GS-VS rings. The patches, the target and the
 * other programs stay in the allocation of the tessellation probe. */
typedef struct _PS4_TESS_GS_PROBE_LAYOUT
{
    ULONG EsGsBytes, RingBytes;
    ULONG Code, Data, Slots, Bytes;
} PS4_TESS_GS_PROBE_LAYOUT;

static BOOLEAN
Ps4TessGsProbeLayout(PS4_TESS_GS_PROBE_LAYOUT *Layout)
{
    ULONG GsVsBytes, i;

    if (!Ps4WddmGeometryGsRingSizes(3UL, PS4_TESS_GS_PROBE_ES_ITEM_DWORDS, PS4_TESS_GS_PROBE_VERTEX_DWORDS,
                                    PS4_TESS_GS_PROBE_MAX_VERTICES, &Layout->EsGsBytes, &GsVsBytes,
                                    &Layout->RingBytes))
        return FALSE;
    for (i = 0; i < RTL_NUMBER_OF(Ps4TessGsProbeShaders); ++i)
        if (Ps4TessGsProbeShaders[i].Bytes > PS4_GS_PROBE_CODE_BYTES)
            return FALSE;
    Layout->Code = (Layout->RingBytes + 4095UL) & ~4095UL;
    Layout->Data = Layout->Code + RTL_NUMBER_OF(Ps4TessGsProbeShaders) * PS4_GS_PROBE_CODE_BYTES;
    Layout->Slots = (Layout->Data + PS4_TESS_GS_PROBE_DATA_DWORDS * sizeof(ULONG) + 4095UL) & ~4095UL;
    Layout->Bytes = Layout->Slots + RTL_NUMBER_OF(Ps4TessGsProbeCases) * PS4_GS_PROBE_SLOT_BYTES;
    return TRUE;
}

/* TessMc and Mc are the allocations of the two probes. */
static BOOLEAN
Ps4TessGsProbeRecord(const PS4_TESS_GS_PROBE_CASE *Case, const PS4_TESS_PROBE_LAYOUT *TessLayout, ULONGLONG TessMc,
                     const PS4_TESS_GS_PROBE_LAYOUT *Layout, ULONGLONG Mc, PS4_GS_PROBE_WORK *Work)
{
    PS4_WDDM_3D_CMD *Cmd = &Work->Cmd;
    PS4_WDDM_3D_ADDRS *Addrs = &Work->Addrs;
    PS4_3D_POINT_GS_DRAW *Geometry = &Cmd->PointGs;
    const ULONGLONG CodeMc = Mc + Layout->Code, DataMc = Mc + Layout->Data;
    ULONG i;

    if (!Ps4TessProbeRecord(&Ps4TessProbeCases[Case->TessCase], TessLayout, TessMc, Work))
        return FALSE;
    /* The patch moves behind the geometry and stream-output parts of the record. */
    RtlMoveMemory(&Cmd->TessGs.Tess, &Cmd->Tess, sizeof(Cmd->Tess));
    RtlZeroMemory(&Cmd->TessGs.GsSo, sizeof(Cmd->TessGs.GsSo));
    Cmd->Version = Case->StreamOutput ? PS4_WDDM_3D_CMD_VERSION_TESS_SO : PS4_WDDM_3D_CMD_VERSION_TESS_GS;
    Addrs->TessDsCode = Ps4TessProbeBind(&Cmd->TessGs.Tess.Ds, &Ps4TessGsProbeShaders[Case->Ds],
                                         CodeMc + Case->Ds * PS4_GS_PROBE_CODE_BYTES);
    if (Case->Geometry)
    {
        C_ASSERT(FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry) == FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs));
        Addrs->GsCode = Ps4TessProbeBind(&Geometry->Gs, &Ps4TessGsProbeShaders[Case->Gs],
                                         CodeMc + Case->Gs * PS4_GS_PROBE_CODE_BYTES);
        Addrs->GsCopyVsCode = Ps4TessProbeBind(&Geometry->GsCopyVs, &Ps4TessGsProbeShaders[Case->CopyVs],
                                               CodeMc + Case->CopyVs * PS4_GS_PROBE_CODE_BYTES);
        Geometry->RingAddress = Addrs->PointGsRing = Mc;
        Geometry->RingBytes = Layout->RingBytes;
        Geometry->EsItemDwords = PS4_TESS_GS_PROBE_ES_ITEM_DWORDS;
        Geometry->GsVertexDwords = PS4_TESS_GS_PROBE_VERTEX_DWORDS;
        Geometry->MaxVertices = PS4_TESS_GS_PROBE_MAX_VERTICES;
        Geometry->OutputPrimitive = 2UL;
        Geometry->InputVertices = 3UL;
        Geometry->Instances = 1UL;
        Addrs->ProbeGeometryGs = TRUE;
    }
    if (!Case->StreamOutput)
        return Ps4WddmValidTessDraw(Cmd) && Ps4WddmValidPointGsDraw(Cmd);
    Cmd->GsSo.GeometryPresent = Case->Geometry ? 1UL : 0UL;
    for (i = 0; i < PS4_3D_SO_SLOTS; i += 3UL)
    {
        PS4_3D_SO_TARGET *Target = &Cmd->GsSo.Targets[i];

        Target->BufferAddress = Addrs->SoBuffers[i] = DataMc + (i ? PS4_TESS_GS_PROBE_REGION0 * sizeof(ULONG) : 0UL);
        Target->CursorAddress = Addrs->SoCursors[i] = DataMc + (PS4_TESS_GS_PROBE_CURSORS + i) * sizeof(ULONG);
        Target->BufferBytes = (i ? PS4_TESS_GS_PROBE_REGION3 : PS4_TESS_GS_PROBE_REGION0) * sizeof(ULONG);
        Target->StrideBytes = (i ? 1UL : 4UL) * sizeof(ULONG);
        Target->OffsetBytes = (i ? PS4_TESS_GS_PROBE_START3 : PS4_TESS_GS_PROBE_START0) * sizeof(ULONG);
        Target->Enabled = 1UL;
    }
    return Ps4WddmValidTessDraw(Cmd) && Ps4WddmValidSoDraw(Cmd);
}

/* Which stages ran: a ring without a write points at the stage in front of it. */
static VOID
Ps4TessGsProbeLogRing(ULONG Case, const CHAR *Name, const volatile ULONG *Ring)
{
    ULONG i, First = MAXULONG, Written = 0UL;

    for (i = 0; i < PS4_TESS_GS_PROBE_RING_HEAD; ++i)
        if (Ring[i] != PS4_TESS_PROBE_OFFCHIP_FILL && Written++ == 0UL)
            First = i;
    if (First == MAXULONG)
    {
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu %s ring has no write\n", Case, Name);
        return;
    }
    First &= ~3UL;
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu %s ring written=%lu dword=%lu %08lx %08lx %08lx %08lx\n",
              Case, Name, Written, First, Ring[First], Ring[First + 1UL], Ring[First + 2UL], Ring[First + 3UL]);
}

/* Compares the target and the stream-output data of a completed case. */
static BOOLEAN
Ps4TessGsProbeCheck(ULONG Index, const volatile ULONG *Target, const volatile ULONG *Data)
{
    const PS4_TESS_GS_PROBE_CASE *Case = &Ps4TessGsProbeCases[Index];
    ULONG FirstBad, Expected, Written, Errors, DataErrors = 0UL, i;

    Errors = Ps4TessProbeCheckTarget(&Ps4TessProbeCases[Case->TessCase], Target, &FirstBad, &Expected, &Written);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu (%s) pixels=%lu errors=%lu\n",
              Index, Case->Name, Written, Errors);
    if (Errors)
        Ps4GpuLog(Ps4GpuLogProbe,
                  "ps4gpu: tessellation GS case=%lu first=%lu x=%lu y=%lu.%lu expected=%08lx actual=%08lx %08lx %08lx %08lx\n",
                  Index, FirstBad, FirstBad / 4UL % PS4_TESS_PROBE_PITCH, FirstBad / 4UL / PS4_TESS_PROBE_PITCH,
                  FirstBad % 4UL, Expected, Target[FirstBad & ~3UL], Target[(FirstBad & ~3UL) + 1UL],
                  Target[(FirstBad & ~3UL) + 2UL], Target[(FirstBad & ~3UL) + 3UL]);
    if (!Case->StreamOutput)
        return Errors == 0UL;
    for (i = 0; i < PS4_TESS_GS_PROBE_DATA_DWORDS; ++i)
    {
        const ULONG Actual = Data[i];

        if (Actual != Ps4TessGsProbeExpected(Case, i) && ++DataErrors <= 4UL)
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu data dword=%lu expected=%08lx actual=%08lx\n",
                      Index, i, Ps4TessGsProbeExpected(Case, i), Actual);
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu cursors=%lu/%lu %lu/%lu data errors=%lu\n", Index,
              Data[PS4_TESS_GS_PROBE_CURSORS], Ps4TessGsProbeExpected(Case, PS4_TESS_GS_PROBE_CURSORS),
              Data[PS4_TESS_GS_PROBE_CURSORS + 3UL], Ps4TessGsProbeExpected(Case, PS4_TESS_GS_PROBE_CURSORS + 3UL),
              DataErrors);
    return Errors == 0UL && DataErrors == 0UL;
}

/* A geometry shader and stream output behind the first pipelines of the tessellation probe.
 * That one and the geometry probe have to pass first, so that a failure can only come from
 * the DS as ES or as stream-output VS. */
NTSTATUS
Ps4Gfx3dProbeTessGeometry(PPS4_GFX3D_STATE Gfx3d)
{
    const ULONGLONG Limit = 1ULL << 40;
    PS4_TESS_PROBE_LAYOUT TessLayout;
    PS4_TESS_GS_PROBE_LAYOUT Layout;
    PS4_GS_PROBE_WORK *Work;
    PPS4_GPU_ALLOC Bo, TessBo;
    PULONG Target, Factors, Offchip, EsGs, GsVs, Data;
    ULONGLONG Mc;
    PUCHAR Cpu;
    ULONG i, k;
    BOOLEAN Unsubmitted = FALSE, Passed = TRUE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Gfx3d->Gmc || !Gfx3d->Gfx)
        return STATUS_DEVICE_NOT_READY;
    Gfx3d->TessGsProbePassed = FALSE;
    /* Those probes check the device and the shader engine count. */
    if (!Gfx3d->TessProbePassed || !Gfx3d->GeometryGsProbePassed)
        return STATUS_NOT_SUPPORTED;
    Ps4TessProbeLayout(&TessLayout);
    if (!Ps4TessGsProbeLayout(&Layout))
        return STATUS_INVALID_PARAMETER;
    Work = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Work), PS4_GS_PROBE_TAG);
    if (!Work)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Bo = &Gfx3d->TessGsProbeBo;
    TessBo = &Gfx3d->TessProbeBo;
    if (Gfx3d->AdvancedProbePending || Bo->Size || !TessBo->CpuVa || TessBo->Size < TessLayout.Bytes)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Status = Ps4Gmc7VramAlloc(Gfx3d->Gmc, Layout.Bytes, 65536UL, TRUE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;
    Unsubmitted = TRUE;
    Cpu = Bo->CpuVa;
    Mc = Bo->GpuMcAddr;
    if (!Cpu || !Mc || (Mc & 4095ULL) || Bo->Size < Layout.Bytes || Bo->Size > Limit || Mc > Limit - Bo->Size)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Done;
    }

    RtlZeroMemory(Cpu + Layout.Code, Layout.Data - Layout.Code);
    for (i = 0; i < RTL_NUMBER_OF(Ps4TessGsProbeShaders); ++i)
        RtlCopyMemory(Cpu + Layout.Code + i * PS4_GS_PROBE_CODE_BYTES, Ps4TessGsProbeShaders[i].Code,
                      Ps4TessGsProbeShaders[i].Bytes);
    EsGs = (PULONG)Cpu;
    GsVs = (PULONG)(Cpu + Layout.EsGsBytes);
    Data = (PULONG)(Cpu + Layout.Data);
    Offchip = (PULONG)TessBo->CpuVa;
    Factors = (PULONG)((PUCHAR)TessBo->CpuVa + PS4_GFX7_TESS_OFFCHIP_BYTES);
    Target = (PULONG)((PUCHAR)TessBo->CpuVa + TessLayout.Target);

    for (i = 0; i < RTL_NUMBER_OF(Ps4TessGsProbeCases); ++i)
    {
        const PS4_TESS_GS_PROBE_CASE *Case = &Ps4TessGsProbeCases[i];
        const ULONG Slot = Layout.Slots + i * PS4_GS_PROBE_SLOT_BYTES;

        /* The draws of a closed path stay closed, so its case can not be missed. */
        if (Case->StreamOutput &&
            (!Gfx3d->CompiledVsSoProbePassed || !Gfx3d->MultiSlotSoProbePassed ||
             (Case->Geometry && !Gfx3d->GsSoProbePassed)))
        {
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu (%s) skipped: no stream output without patches\n",
                      i, Case->Name);
            continue;
        }
        for (k = 0; k < PS4_TESS_PROBE_TARGET_BYTES / sizeof(ULONG); ++k)
            Target[k] = PS4_TESS_PROBE_GUARD;
        for (k = 0; k < PS4_GFX7_TESS_FACTOR_DWORDS; ++k)
            Factors[k] = PS4_TESS_PROBE_GUARD;
        for (k = 0; k < PS4_GFX7_TESS_OFFCHIP_BLOCKS * PS4_TESS_PROBE_OFFCHIP_HEAD; ++k)
            Offchip[k / PS4_TESS_PROBE_OFFCHIP_HEAD * (PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES / sizeof(ULONG)) +
                    k % PS4_TESS_PROBE_OFFCHIP_HEAD] = PS4_TESS_PROBE_OFFCHIP_FILL;
        for (k = 0; k < PS4_TESS_GS_PROBE_RING_HEAD; ++k)
            EsGs[k] = GsVs[k] = PS4_TESS_PROBE_OFFCHIP_FILL;
        for (k = 0; k < PS4_TESS_GS_PROBE_DATA_DWORDS; ++k)
            Data[k] = PS4_TESS_PROBE_GUARD;
        Status = STATUS_INVALID_PARAMETER;
        if (Ps4TessGsProbeRecord(Case, &TessLayout, TessBo->GpuMcAddr, &Layout, Mc, Work))
            Status = Ps4GsProbeRunLocked(Gfx3d, Work, Cpu + Slot, Mc + Slot, &Unsubmitted);
        if (Status == STATUS_SUCCESS && Ps4TessGsProbeCheck(i, Target, Data))
            continue;
        if (Status != STATUS_SUCCESS)
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS case=%lu (%s) did not run, status=0x%08lx\n",
                      i, Case->Name, (ULONG)Status);
        if (Status == STATUS_SUCCESS || Gfx3d->AdvancedProbePending)
        {
            Ps4TessProbeLogFactors(i, Factors);
            Ps4TessProbeLogOffchip(i, Offchip);
            if (Case->Geometry)
            {
                Ps4TessGsProbeLogRing(i, "ES-GS", EsGs);
                Ps4TessGsProbeLogRing(i, "GS-VS", GsVs);
            }
        }
        if (Status != STATUS_SUCCESS)
            goto Done;
        Passed = FALSE; /* The later cases help to find the cause. */
    }
    Status = Passed ? STATUS_SUCCESS : STATUS_DATA_ERROR;
    Gfx3d->TessGsProbePassed = Passed;

Done:
    /* Once submitted, the ring registers may keep referencing the allocation. */
    if (Unsubmitted)
        Ps4Gmc7VramFree(Gfx3d->Gmc, Bo);
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    ExFreePoolWithTag(Work, PS4_GS_PROBE_TAG);
    return Status;
}

/* Offsets of the parts after the rings in the stream-output probe allocation:
 * the ES and PS of the geometry probe, then Ps4GsSoProbeShaders. */
typedef struct _PS4_GS_SO_PROBE_LAYOUT
{
    ULONG RingBytes, Code, Data, Target, Slots, Bytes;
} PS4_GS_SO_PROBE_LAYOUT;

static BOOLEAN
Ps4GsSoProbeLayout(PS4_GS_SO_PROBE_LAYOUT *Layout)
{
    ULONG EsBytes, GsBytes;

    if (!Ps4WddmGeometryGsRingSizes(1UL, PS4_GS_PROBE_ES_ITEM_DWORDS, PS4_GS_SO_PROBE_VERTEX_DWORDS,
                                    PS4_GS_SO_PROBE_MAX_VERTICES, &EsBytes, &GsBytes, &Layout->RingBytes))
        return FALSE;
    C_ASSERT(PS4_GS_SO_PROBE_STATS * sizeof(ULONG) + sizeof(PS4_3D_SO_STATS_RESULT) <= 4096UL);
    C_ASSERT((PS4_GS_SO_PROBE_STATS & 1UL) == 0UL);
    C_ASSERT(sizeof(Ps4GsSoProbeGsCode) <= PS4_GS_PROBE_CODE_BYTES &&
             sizeof(Ps4GsSoProbeCopyVs0Code) <= PS4_GS_PROBE_CODE_BYTES &&
             sizeof(Ps4GsSoProbeCopyVs1Code) <= PS4_GS_PROBE_CODE_BYTES &&
             sizeof(Ps4GsSoProbeVsCode) <= PS4_GS_PROBE_CODE_BYTES);
    Layout->Code = (Layout->RingBytes + 4095UL) & ~4095UL;
    Layout->Data = Layout->Code + (2UL + RTL_NUMBER_OF(Ps4GsSoProbeShaders)) * PS4_GS_PROBE_CODE_BYTES;
    Layout->Target = Layout->Data + 4096UL;
    Layout->Slots = Layout->Target + PS4_GS_PROBE_TARGET_BYTES;
    Layout->Bytes = Layout->Slots + RTL_NUMBER_OF(Ps4GsSoProbeCases) * PS4_GS_PROBE_SLOT_BYTES;
    return TRUE;
}

/* Fills the record and addresses that a translated WDDM draw would carry. */
static BOOLEAN
Ps4GsSoProbeRecord(const PS4_GS_SO_PROBE_CASE *Case, const PS4_GS_SO_PROBE_LAYOUT *Layout,
                   ULONGLONG Mc, BOOLEAN Statistics, PS4_GS_PROBE_WORK *Work)
{
    PS4_WDDM_3D_CMD *Cmd = &Work->Cmd;
    PS4_WDDM_3D_ADDRS *Addrs = &Work->Addrs;
    PS4_3D_POINT_GS_DRAW *Geometry = Case->Buffers ? &Cmd->GsSo.Geometry : &Cmd->PointGs;
    const ULONGLONG CodeMc = Mc + Layout->Code, DataMc = Mc + Layout->Data;
    const ULONG CopyVs = Case->Vertex ? 3UL : Case->RasterizedStream == 1UL ? 2UL : 1UL;
    ULONG i;

    RtlZeroMemory(Work, sizeof(*Work));
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Size = sizeof(*Cmd);
    Cmd->Version = Case->Buffers ? PS4_WDDM_3D_CMD_VERSION_GS_SO : PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS;
    Cmd->Op = PS4_3D_OP_DRAW;
    Cmd->Topology = PS4_3D_TOPO_POINTLIST;
    Cmd->VertexOrIndexCount = PS4_GS_SO_PROBE_POINTS;
    Cmd->InstanceCount = 1UL;
    Cmd->CullMode = PS4_3D_CULL_NONE;
    Cmd->ViewportMaxDepth = 1.0f;

    if (Case->Vertex)
    {
        Cmd->Vs.CodeAddress = Addrs->VsCode = CodeMc + (2UL + CopyVs) * PS4_GS_PROBE_CODE_BYTES;
        Cmd->Vs.CodeSizeBytes = Ps4GsSoProbeShaders[CopyVs].Bytes;
        Cmd->Vs.PgmRsrc1 = Ps4GsSoProbeShaders[CopyVs].Rsrc1;
        Cmd->Vs.PgmRsrc2 = Ps4GsSoProbeShaders[CopyVs].Rsrc2;
    }
    else
    {
        Cmd->Vs.CodeAddress = Addrs->VsCode = CodeMc;
        Cmd->Vs.CodeSizeBytes = Ps4GsProbeShaders[PS4_GS_PROBE_ES].Bytes;
        Cmd->Vs.PgmRsrc1 = Ps4GsProbeShaders[PS4_GS_PROBE_ES].Rsrc1;
        Cmd->Vs.PgmRsrc2 = Ps4GsProbeShaders[PS4_GS_PROBE_ES].Rsrc2;
    }
    Cmd->Vs.ParamCount = 2UL;
    if (Case->RasterizedStream != PS4_GS_SO_PROBE_NO_RASTER)
    {
        Cmd->RtvFormat = PS4_3D_FMT_R32G32B32A32_FLOAT;
        Cmd->RtvWidth = PS4_GS_PROBE_WIDTH;
        Cmd->RtvHeight = PS4_GS_PROBE_HEIGHT;
        Cmd->RtvPitchBytes = PS4_GS_PROBE_PITCH_BYTES;
        Cmd->ViewportWidth = (float)PS4_GS_PROBE_WIDTH;
        Cmd->ViewportHeight = (float)PS4_GS_PROBE_HEIGHT;
        Cmd->ColorWriteMask = 0xFUL;
        Cmd->RtvAddress = Addrs->Rtv = Mc + Layout->Target;
        Cmd->Ps.CodeAddress = Addrs->PsCode = CodeMc + PS4_GS_PROBE_CODE_BYTES;
        Cmd->Ps.CodeSizeBytes = Ps4GsProbeShaders[PS4_GS_PROBE_PS].Bytes;
        Cmd->Ps.PgmRsrc1 = Ps4GsProbeShaders[PS4_GS_PROBE_PS].Rsrc1;
        Cmd->Ps.PgmRsrc2 = Ps4GsProbeShaders[PS4_GS_PROBE_PS].Rsrc2;
        Cmd->Ps.ParamCount = 2UL;
        Cmd->Ps.PsInputEna = PS4_GS_PROBE_PS_INPUT_ENA;
        Cmd->Ps.PsInputCntl[1] = 1UL;
    }

    if (!Case->Vertex)
    {
        Geometry->Gs.CodeAddress = Addrs->GsCode = CodeMc + 2UL * PS4_GS_PROBE_CODE_BYTES;
        Geometry->Gs.CodeSizeBytes = Ps4GsSoProbeShaders[0].Bytes;
        Geometry->Gs.PgmRsrc1 = Ps4GsSoProbeShaders[0].Rsrc1;
        Geometry->Gs.PgmRsrc2 = Ps4GsSoProbeShaders[0].Rsrc2;
        Geometry->GsCopyVs.CodeAddress = Addrs->GsCopyVsCode =
            CodeMc + (2UL + CopyVs) * PS4_GS_PROBE_CODE_BYTES;
        Geometry->GsCopyVs.CodeSizeBytes = Ps4GsSoProbeShaders[CopyVs].Bytes;
        Geometry->GsCopyVs.PgmRsrc1 = Ps4GsSoProbeShaders[CopyVs].Rsrc1;
        Geometry->GsCopyVs.PgmRsrc2 = Ps4GsSoProbeShaders[CopyVs].Rsrc2;
        Geometry->RingAddress = Addrs->PointGsRing = Mc;
        Geometry->RingBytes = Layout->RingBytes;
        Geometry->EsItemDwords = PS4_GS_PROBE_ES_ITEM_DWORDS;
        Geometry->GsVertexDwords = PS4_GS_SO_PROBE_VERTEX_DWORDS;
        Geometry->MaxVertices = PS4_GS_SO_PROBE_MAX_VERTICES;
        Geometry->InputVertices = Geometry->Instances = 1UL;
        Addrs->ProbeGeometryGs = TRUE;
    }
    if (!Case->Buffers)
        return Ps4WddmValidPointGsDraw(Cmd);

    Cmd->GsSo.GeometryPresent = Case->Vertex ? 0UL : 1UL;
    Cmd->GsSo.RasterizedStream = Case->RasterizedStream;
    for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
    {
        PS4_3D_SO_TARGET *Target = &Cmd->GsSo.Targets[i];

        if (!((Case->Buffers >> i) & 1U))
            continue;
        Target->BufferAddress = Addrs->SoBuffers[i] =
            DataMc + i * PS4_GS_SO_PROBE_REGION_DWORDS * sizeof(ULONG);
        Target->CursorAddress = Addrs->SoCursors[i] =
            DataMc + (PS4_GS_SO_PROBE_CURSORS + i) * sizeof(ULONG);
        Target->BufferBytes = Case->SizeDwords[i] * sizeof(ULONG);
        Target->StrideBytes = Ps4GsSoProbeStride[i] * sizeof(ULONG);
        Target->OffsetBytes = Case->Append ? PS4_3D_SO_APPEND : Case->StartDwords[i] * sizeof(ULONG);
        Target->Enabled = 1UL;
        Cmd->GsSo.Streams[i] = Ps4GsSoProbeStream[i];
    }
    if (Case->Indirect)
    {
        /* The counts come from the argument buffer only. */
        Cmd->VertexOrIndexCount = Cmd->InstanceCount = 0UL;
        Cmd->DrawFlags = PS4_3D_DRAW_INDIRECT;
        Cmd->IndirectBufferByteSize = 4UL * sizeof(ULONG);
        Cmd->IndirectBufferAddress = Addrs->Indirect = DataMc + PS4_GS_SO_PROBE_ARGS * sizeof(ULONG);
    }
    if (Statistics)
    {
        Cmd->DrawFlags |= PS4_3D_DRAW_SO_STATS;
        Cmd->DstAddress = Addrs->Dst = DataMc + PS4_GS_SO_PROBE_STATS * sizeof(ULONG);
        Addrs->ProbeSoStats = TRUE;
    }
    return Ps4WddmValidSoDraw(Cmd);
}

NTSTATUS
Ps4Gfx3dProbeGeometryStreamOutput(PPS4_GFX3D_STATE Gfx3d, BOOLEAN Statistics)
{
    PS4_GS_SO_PROBE_LAYOUT Layout;
    PS4_GS_PROBE_WORK *Work;
    PPS4_GPU_ALLOC Bo;
    ULONG i, k, Buffer;
    ULONGLONG Mc;
    PUCHAR Cpu;
    volatile ULONG *Data, *Pixels;
    BOOLEAN Unsubmitted = FALSE, StatisticsMatch = TRUE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d || !Gfx3d->Initialized || !Gfx3d->Gmc || !Gfx3d->Gfx)
        return STATUS_DEVICE_NOT_READY;
    Gfx3d->GsSoProbePassed = Gfx3d->SoStatsProbePassed = FALSE;
    /* The geometry probe checks the device and the shader engine count. */
    if (!Gfx3d->GeometryGsProbePassed || !Gfx3d->CompiledVsSoProbePassed || !Gfx3d->MultiSlotSoProbePassed)
        return STATUS_NOT_SUPPORTED;
    if (!Ps4GsSoProbeLayout(&Layout))
        return STATUS_INVALID_PARAMETER;
    Work = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Work), PS4_GS_PROBE_TAG);
    if (!Work)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Bo = &Gfx3d->GsSoProbeBo;
    if (Gfx3d->AdvancedProbePending || Bo->Size)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    Status = Ps4Gmc7VramAlloc(Gfx3d->Gmc, Layout.Bytes, 4096UL, TRUE, Bo);
    if (!NT_SUCCESS(Status))
        goto Done;
    Unsubmitted = TRUE;
    Cpu = Bo->CpuVa;
    Mc = Bo->GpuMcAddr;
    if (!Cpu || !Mc || (Mc & 4095ULL) || Bo->Size < Layout.Bytes ||
        Bo->Size > (1ULL << 40) || Mc > (1ULL << 40) - Bo->Size)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Done;
    }
    RtlCopyMemory(Cpu + Layout.Code, Ps4GsProbeShaders[PS4_GS_PROBE_ES].Code,
                  Ps4GsProbeShaders[PS4_GS_PROBE_ES].Bytes);
    RtlCopyMemory(Cpu + Layout.Code + PS4_GS_PROBE_CODE_BYTES, Ps4GsProbeShaders[PS4_GS_PROBE_PS].Code,
                  Ps4GsProbeShaders[PS4_GS_PROBE_PS].Bytes);
    for (i = 0; i < RTL_NUMBER_OF(Ps4GsSoProbeShaders); ++i)
        RtlCopyMemory(Cpu + Layout.Code + (2UL + i) * PS4_GS_PROBE_CODE_BYTES,
                      Ps4GsSoProbeShaders[i].Code, Ps4GsSoProbeShaders[i].Bytes);
    Data = (volatile ULONG *)(Cpu + Layout.Data);
    Pixels = (volatile ULONG *)(Cpu + Layout.Target);

    for (i = 0; i < RTL_NUMBER_OF(Ps4GsSoProbeCases); ++i)
    {
        const PS4_GS_SO_PROBE_CASE *Case = &Ps4GsSoProbeCases[i];
        const ULONG Slot = Layout.Slots + i * PS4_GS_PROBE_SLOT_BYTES;
        ULONG PixelErrors = 0UL, Errors = 0UL;

        for (k = 0; k < PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++k)
            Pixels[k] = PS4_GS_PROBE_GUARD;
        for (k = 0; !Case->Append && k < PS4_GS_SO_PROBE_DWORDS; ++k)
            Data[k] = PS4_GS_SO_PROBE_GUARD;
        Data[PS4_GS_SO_PROBE_ARGS] = PS4_GS_SO_PROBE_POINTS;
        Data[PS4_GS_SO_PROBE_ARGS + 1UL] = 1UL;
        Data[PS4_GS_SO_PROBE_ARGS + 2UL] = Data[PS4_GS_SO_PROBE_ARGS + 3UL] = 0UL;
        for (k = 0; k < sizeof(PS4_3D_SO_STATS_RESULT) / sizeof(ULONG); ++k)
            Data[PS4_GS_SO_PROBE_STATS + k] = 0UL; /* The GPU sets the valid bits. */
        if (!Ps4GsSoProbeRecord(Case, &Layout, Mc, Statistics, Work))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }
        Status = Ps4GsProbeRunLocked(Gfx3d, Work, Cpu + Slot, Mc + Slot, &Unsubmitted);
        if (Status != STATUS_SUCCESS)
            goto Done;
        for (Buffer = 0; Buffer < 4UL; ++Buffer)
        {
            const ULONG Cursor = Data[PS4_GS_SO_PROBE_CURSORS + Buffer];

            if (Cursor != Ps4GsSoProbeCursor(Case, Buffer))
                ++Errors;
            for (k = 0; k < PS4_GS_SO_PROBE_REGION_DWORDS; ++k)
                if (Data[Buffer * PS4_GS_SO_PROBE_REGION_DWORDS + k] != Ps4GsSoProbeExpected(Case, Buffer, k))
                    ++Errors;
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GS SO probe case=%lu buffer=%lu cursor=%lu expected=%lu errors=%lu\n",
                      i, Buffer, Cursor, Ps4GsSoProbeCursor(Case, Buffer), Errors);
        }
        for (k = 0; Statistics && Case->Buffers && k < 4UL; ++k)
        {
            ULONGLONG Written = 0ULL, Needed = 0ULL, ExpectedWritten, ExpectedNeeded;
            const int Sampled = Ps4WddmSoStatsCounts(
                (const PS4_3D_SO_STATS_RESULT *)(Cpu + Layout.Data + PS4_GS_SO_PROBE_STATS * sizeof(ULONG)),
                k, &Written, &Needed);

            if (!Ps4GsSoProbeStatistics(i, k, &ExpectedWritten, &ExpectedNeeded))
                continue;
            if (!Sampled || Written != ExpectedWritten || Needed != ExpectedNeeded)
                StatisticsMatch = FALSE;
            Ps4GpuLog(Ps4GpuLogProbe,
                      "ps4gpu: GS SO probe case=%lu stream=%lu sampled=%d written=%I64u/%I64u needed=%I64u/%I64u\n",
                      i, k, Sampled, Written, ExpectedWritten, Needed, ExpectedNeeded);
        }
        for (k = 0; k < PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++k)
            if (Pixels[k] != Ps4GsSoProbePixel(Case, k / 4UL % PS4_GS_PROBE_WIDTH,
                                               k / 4UL / PS4_GS_PROBE_WIDTH, k % 4UL))
                ++PixelErrors;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GS SO probe case=%lu raster=%lu pixel errors=%lu\n",
                  i, Case->RasterizedStream, PixelErrors);
        if (Errors || PixelErrors)
        {
            Status = STATUS_DATA_ERROR;
            goto Done;
        }
    }
    Gfx3d->GsSoProbePassed = TRUE;
    Gfx3d->SoStatsProbePassed = Statistics && StatisticsMatch;

Done:
    /* Once submitted, the ring registers may keep referencing the allocation. */
    if (Unsubmitted)
        Ps4Gmc7VramFree(Gfx3d->Gmc, Bo);
    InterlockedExchange(&Gfx3d->WddmNeedsClearState, 1);
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    ExFreePoolWithTag(Work, PS4_GS_PROBE_TAG);
    return Status;
}

static NTSTATUS
Ps4Gfx3dCaptureTimestamp(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _Out_ PULONGLONG Tick,
    _Out_ PLARGE_INTEGER Before,
    _Out_ PLARGE_INTEGER After)
{
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG Slot, IbDwords;
    ULONGLONG SlotMc, IbMc, Fence;
    PUCHAR SlotCpu;
    volatile ULONGLONG *Result;
    NTSTATUS Status;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;

    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    Result = (volatile ULONGLONG *)(SlotCpu + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
    *Result = ~0ULL;
    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_TIMESTAMP;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Size = sizeof(Cmd);
    Addrs.Dst = SlotMc + PS4_WDDM_3D_SLOT_SCRATCH_OFF;
    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, FALSE, SlotCpu, SlotMc,
                                   PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
    if (!NT_SUCCESS(Status))
        goto Done;

    *Before = KeQueryPerformanceCounter(NULL);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* A timed-out write must keep its IB and result slot quarantined by the fence. */
    Gfx3d->SlotFence[Slot] = Fence;
    Gfx3d->SlotIsCompute[Slot] = FALSE;
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    *After = KeQueryPerformanceCounter(NULL);
    if (!NT_SUCCESS(Status))
        goto Done;

    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    *Tick = *Result;
    if (*Tick == ~0ULL || After->QuadPart < Before->QuadPart)
        Status = STATUS_DATA_ERROR;

Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

static BOOLEAN
Ps4Gfx3dTimestampHzRange(
    _In_ ULONGLONG TickDelta,
    _In_ ULONGLONG MinQpcDelta,
    _In_ ULONGLONG MaxQpcDelta,
    _In_ ULONGLONG QpcHz,
    _Out_ PULONGLONG LowHz,
    _Out_ PULONGLONG HighHz)
{
    ULONGLONG HighNumerator;

    if (TickDelta == 0ULL || MinQpcDelta <= 1ULL ||
        MaxQpcDelta < MinQpcDelta || MaxQpcDelta == ~0ULL ||
        QpcHz == 0ULL || TickDelta >= ~0ULL / QpcHz)
        return FALSE;

    /* Bracket quantization in both integer clocks and round outwards. */
    *LowHz = (TickDelta - 1ULL) * QpcHz / (MaxQpcDelta + 1ULL);
    HighNumerator = (TickDelta + 1ULL) * QpcHz;
    *HighHz = HighNumerator / (MinQpcDelta - 1ULL) +
              (HighNumerator % (MinQpcDelta - 1ULL) != 0ULL);
    return TRUE;
}

NTSTATUS
Ps4Gfx3dProbeTimestamp(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG ExpectedHz)
{
    static const LONG DelayMs[] = {0, 100, 300};
    LARGE_INTEGER Before, After, Freq, Delay;
    LONGLONG PreviousBefore = 0, PreviousAfter = 0;
    ULONGLONG Tick, Previous = 0ULL;
    ULONGLONG LowHz = 0ULL, HighHz = ~0ULL;
    ULONG i;
    NTSTATUS Status;

    PAGED_CODE();
    Gfx3d->ExperimentalTimestampHz = 0UL;
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;

    (VOID)KeQueryPerformanceCounter(&Freq);
    if (Freq.QuadPart <= 0)
        return STATUS_DATA_ERROR;
    for (i = 0; i < RTL_NUMBER_OF(DelayMs); ++i)
    {
        if (DelayMs[i] != 0)
        {
            Delay.QuadPart = -(LONGLONG)DelayMs[i] * 10000;
            Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        Status = Ps4Gfx3dCaptureTimestamp(Gfx3d, &Tick, &Before, &After);
        if (!NT_SUCCESS(Status))
            return Status;

        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: GFX7 timestamp sample %lu gpu=%I64u qpc-before=%I64u qpc-after=%I64u qpc-hz=%I64u\n",
                  i, Tick, (ULONGLONG)Before.QuadPart, (ULONGLONG)After.QuadPart,
                  (ULONGLONG)Freq.QuadPart);
        if (Before.QuadPart < 0)
            return STATUS_DATA_ERROR;
        if (i != 0UL)
        {
            ULONGLONG SampleLow, SampleHigh;

            if (Tick <= Previous || Before.QuadPart <= PreviousAfter ||
                !Ps4Gfx3dTimestampHzRange(Tick - Previous,
                    (ULONGLONG)Before.QuadPart - (ULONGLONG)PreviousAfter,
                    (ULONGLONG)After.QuadPart - (ULONGLONG)PreviousBefore,
                    (ULONGLONG)Freq.QuadPart, &SampleLow, &SampleHigh))
                return STATUS_DATA_ERROR;

            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: GFX7 timestamp pair %lu hz-low=%I64u hz-high=%I64u\n",
                      i - 1UL, SampleLow, SampleHigh);
            LowHz = max(LowHz, SampleLow);
            HighHz = min(HighHz, SampleHigh);
        }
        Previous = Tick;
        PreviousBefore = Before.QuadPart;
        PreviousAfter = After.QuadPart;
    }
    if (LowHz == 0ULL || LowHz > HighHz)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX7 timestamp calibration inconsistent hz-low=%I64u hz-high=%I64u\n",
                  LowHz, HighHz);
        return STATUS_DATA_ERROR;
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 timestamp calibration hz-low=%I64u hz-high=%I64u\n", LowHz, HighHz);
    if (ExpectedHz != 0UL)
    {
        if (ExpectedHz < LowHz || ExpectedHz > HighHz)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: configured timestamp frequency %lu Hz disagrees with calibration\n", ExpectedHz);
            return STATUS_DATA_ERROR;
        }
        Gfx3d->ExperimentalTimestampHz = ExpectedHz;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gfx3dProbeConditionalExecution(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    PS4_IB_BUILDER Ib;
    ULONG Slot, Pass;
    PUCHAR SlotCpu;
    ULONGLONG SlotMc, Fence;
    volatile ULONG *Result;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;

    C_ASSERT(PS4_WDDM_3D_SLOT_SCRATCH_OFF + 5UL * sizeof(ULONG) <= PS4_WDDM_3D_SLOT_IB_OFF);
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;

    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    Result = (volatile ULONG *)(SlotCpu + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
    for (Pass = 0; Pass < 2UL; ++Pass)
    {
        Result[0] = Pass;
        Result[1] = 1UL - Pass;
        Result[2] = Result[3] = Result[4] = 0UL;
        Ps4IbInit(&Ib, (PULONG)(SlotCpu + PS4_WDDM_3D_SLOT_IB_OFF),
                  (PS4_GFX3D_IB_SLOT_BYTES - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
        Ps4Gfx3dBuildConditionalProbeIb(&Ib, SlotMc + PS4_WDDM_3D_SLOT_SCRATCH_OFF, Pass != 0UL);
        if (Ib.Overflow)
        {
            Status = STATUS_BUFFER_TOO_SMALL;
            goto Done;
        }

        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, SlotMc + PS4_WDDM_3D_SLOT_IB_OFF,
                                Ib.Pos, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            goto Done;

        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            goto Done;

        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 cond_exec gpu_write=%lu flags=%08lx/%08lx skipped=%lu executed=%lu tail=%lu\n",
                  Pass, Result[0], Result[1], Result[2], Result[3], Result[4]);
        if (Result[0] != 0UL || Result[1] != 1UL || Result[2] != 0UL ||
            Result[3] != 11UL || Result[4] != 12UL)
        {
            Status = STATUS_DATA_ERROR;
            goto Done;
        }
    }

Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

static VOID
Ps4IbOcclusionProbeTail(
    _Inout_ PPS4_IB_BUILDER Ib,
    _In_ ULONGLONG Conditions,
    _In_ ULONGLONG Executed)
{
    /* DISPATCH already waits for CS and flushes its writes on the ME. */
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_PFP_SYNC_ME, 0UL));
    Ps4IbWrite(Ib, 0UL);
    Ps4IbConditionalDword(Ib, Conditions, Executed, 1UL);
    Ps4IbConditionalDword(Ib, Conditions + sizeof(ULONG), Executed + sizeof(ULONG), 1UL);
}

static NTSTATUS
Ps4Gfx3dSubmitOcclusionProbeDrawLocked(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG CountersMc,
    _In_ ULONGLONG PredicateMc,
    _In_ ULONGLONG DrawAutoCounterMc,
    _In_ ULONG DrawAutoOffset,
    _In_ ULONG DrawAutoStride,
    _In_ BOOLEAN EmptyScissor,
    _Out_ PULONGLONG Fence)
{
    enum { RtvPitch = 256, RtvSize = RtvPitch * 8, RtvOffset = PS4_GFX3D_IB_SLOT_BYTES - RtvSize };
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG Slot, IbDwords;
    PUCHAR SlotCpu;
    ULONGLONG SlotMc, IbMc;
    NTSTATUS Status;

    C_ASSERT(RtvOffset >= PS4_WDDM_3D_SLOT_MIN_BYTES && (RtvOffset & 255UL) == 0);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        return Status;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    if (PredicateMc != 0ULL)
        Cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    Cmd.Size = sizeof(Cmd);
    Cmd.DrawFlags = PS4_3D_DRAW_OCCLUSION | (EmptyScissor ? PS4_3D_DRAW_SCISSOR_ENABLE : 0UL);
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = 8UL;
    Cmd.RtvPitchBytes = RtvPitch;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 0xFUL;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
    Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_OCCLUSION_PROBE_OFFSET;
    Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
    Addrs.Rtv = SlotMc + RtvOffset;
    Addrs.Dst = CountersMc;
    Addrs.Predicate = PredicateMc;
    Addrs.ProbeDrawAutoCounter = DrawAutoCounterMc;
    Addrs.ProbeDrawAutoOffset = DrawAutoOffset;
    Addrs.ProbeDrawAutoStride = DrawAutoStride;

    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                   RtvOffset, &IbMc, &IbDwords);
    if (!NT_SUCCESS(Status))
        return Status;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, Fence);
    if (NT_SUCCESS(Status))
    {
        Gfx3d->SlotFence[Slot] = *Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
    }
    return Status;
}

static NTSTATUS
Ps4Gfx3dSubmitOcclusionProbeDrawsLocked(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG ResultSlot,
    _In_ ULONGLONG CountersMc,
    _In_ ULONGLONG PredicatesMc,
    _In_ ULONG Count,
    _In_ ULONG VisibleMask)
{
    ULONG i;

    for (i = 0; i < Count; ++i)
    {
        ULONGLONG Fence;
        NTSTATUS Status = Ps4Gfx3dSubmitOcclusionProbeDrawLocked(
            Gfx3d, CountersMc + i * sizeof(PS4_3D_OCCLUSION_RESULT),
            PredicatesMc ? PredicatesMc + i * sizeof(ULONG) : 0ULL,
            0ULL, 0UL, 0UL, (VisibleMask & (1UL << i)) == 0, &Fence);
        if (!NT_SUCCESS(Status))
            return Status;

        /* Keep the result slot pinned even if a subsequent submission fails. */
        Gfx3d->SlotFence[ResultSlot] = Fence;
        Gfx3d->SlotIsCompute[ResultSlot] = FALSE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gfx3dProbeVsStreamOutput(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN Compiled)
{
    enum { RtvPitch = 256, RtvOffset = PS4_GFX3D_IB_SLOT_BYTES - 8 * RtvPitch };
    static const ULONG Markers[] = {0x10UL, 0x11UL, 0x12UL, 0x20UL, 0x21UL};
    const ULONG Guard = 0xA5A5A5A5UL;
    const ULONG Words = Compiled ? PS4_VS_SO_DXBC_BUFFER_DWORDS : PS4_GFX7_SO_PROBE_WORDS;
    const ULONG Stride = Compiled ? PS4_VS_SO_DXBC_STRIDE_DWORDS : 1UL;
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG Slot, i, Pass, IbDwords;
    ULONGLONG SlotMc, IbMc, Fence;
    PUCHAR SlotCpu;
    volatile ULONG *Data;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    C_ASSERT(PS4_WDDM_3D_SLOT_SCRATCH_OFF + (PS4_VS_SO_DXBC_BUFFER_DWORDS + 2) * sizeof(ULONG) <=
             PS4_WDDM_3D_SLOT_IB_OFF);
    C_ASSERT(PS4_VS_SO_DXBC_BUFFER_DWORDS >= PS4_GFX7_SO_PROBE_START + 5 * PS4_VS_SO_DXBC_STRIDE_DWORDS);
    C_ASSERT(RtvOffset >= PS4_WDDM_3D_SLOT_MIN_BYTES && (RtvOffset & 255UL) == 0);

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    Data = (volatile ULONG *)(SlotCpu + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
    for (i = 0; i < Words + 2UL; ++i)
        Data[i] = Guard;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Size = sizeof(Cmd);
    Cmd.Topology = PS4_3D_TOPO_POINTLIST;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = 8UL;
    Cmd.RtvPitchBytes = RtvPitch;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsSoProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_SO_PROBE;
    Cmd.Vs.PgmRsrc2 = PS4_GFX7_SO_PROBE_RSRC2;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsOcclusionProbe);
    Cmd.Ps.PgmRsrc1 = PS4_GCN_RSRC1_PS_OCCLUSION_PROBE;
    Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_SO_PROBE_OFFSET;
    Addrs.PsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_PS_OCCLUSION_PROBE_OFFSET;
    Addrs.Rtv = SlotMc + RtvOffset;
    if (Compiled)
    {
        Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsSoDxbcProbe);
        Cmd.Vs.PgmRsrc1 = PS4_VS_SO_DXBC_RSRC1;
        Cmd.Vs.PgmRsrc2 = PS4_VS_SO_DXBC_RSRC2;
        Cmd.Vs.ParamCount = PS4_VS_SO_DXBC_PARAM_COUNT;
        Addrs.VsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_SO_DXBC_PROBE_OFFSET;
        Addrs.ProbeVsSoCompiled = TRUE;
    }

    for (Pass = 1UL; Pass <= 2UL; ++Pass)
    {
        ULONG Count = Pass == 1UL ? 3UL : RTL_NUMBER_OF(Markers);
        ULONG Cursor;
        Cmd.VertexOrIndexCount = Pass == 1UL ? 3UL : 2UL;
        Cmd.StartVertexOrIndex = Pass << 4;
        Addrs.ProbeVsSoPass = Pass;
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                       RtvOffset, &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            goto Done;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            goto Done;
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            goto Done;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        Cursor = Data[Words + Pass - 1UL];
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: %s pass=%lu cursor=%lu expected=%lu\n", Compiled ? "compiled VS SO" : "VS SO", Pass, Cursor,
                  (PS4_GFX7_SO_PROBE_START + Count * Stride) * (ULONG)sizeof(ULONG));
        if (Cursor != (PS4_GFX7_SO_PROBE_START + Count * Stride) * sizeof(ULONG) ||
            Data[Words + 2UL - Pass] !=
                (Pass == 1UL ? Guard : (PS4_GFX7_SO_PROBE_START + 3UL * Stride) * sizeof(ULONG)))
            Status = STATUS_DATA_ERROR;
        for (i = 0; i < Words; ++i)
        {
            ULONG Expected = Guard;
            if (i >= PS4_GFX7_SO_PROBE_START)
            {
                ULONG Offset = i - PS4_GFX7_SO_PROBE_START;
                ULONG Vertex = Offset / Stride, Component = Offset % Stride;
                if (Vertex < Count)
                {
                    if (!Compiled)
                        Expected = Markers[Vertex];
                    else if (Component == 0UL || Component == 2UL)
                        Expected = (Component == 0UL ? 0x10UL : 0x80UL) + (Vertex < 3UL ? Vertex : Vertex - 3UL);
                }
            }
            if (Data[i] != Expected)
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VS SO pass=%lu word=%lu got=%08lx expected=%08lx\n",
                          Pass, i, Data[i], Expected);
                Status = STATUS_DATA_ERROR;
            }
        }
        if (!NT_SUCCESS(Status))
            goto Done;
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

/* Fills the record and addresses that a translated WDDM draw would carry. */
static BOOLEAN
Ps4SoSlotsProbeRecord(const PS4_SO_SLOTS_PROBE_CASE *Case, ULONGLONG VsMc, ULONGLONG DataMc,
                      PS4_GS_PROBE_WORK *Work)
{
    PS4_WDDM_3D_CMD *Cmd = &Work->Cmd;
    PS4_WDDM_3D_ADDRS *Addrs = &Work->Addrs;
    ULONG i;

    RtlZeroMemory(Work, sizeof(*Work));
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Size = sizeof(*Cmd);
    Cmd->Version = Case->Indexed ? PS4_WDDM_3D_CMD_VERSION_GS_SO : PS4_WDDM_3D_CMD_VERSION_SO_SLOTS;
    Cmd->Op = PS4_3D_OP_DRAW;
    Cmd->Topology = Case->Topology;
    Cmd->VertexOrIndexCount = Case->Count;
    Cmd->InstanceCount = Case->Instances;
    Cmd->CullMode = PS4_3D_CULL_NONE;
    Cmd->ViewportMaxDepth = 1.0f;
    Cmd->Vs.CodeAddress = Addrs->VsCode = VsMc;
    Cmd->Vs.CodeSizeBytes = sizeof(Ps4SoSlotsProbeVsCode);
    Cmd->Vs.PgmRsrc1 = PS4_SO_SLOTS_PROBE_RSRC1;
    Cmd->Vs.PgmRsrc2 = PS4_SO_SLOTS_PROBE_RSRC2;
    Cmd->Vs.ParamCount = PS4_SO_SLOTS_PROBE_PARAM_COUNT;
    if (Case->Indexed)
    {
        Cmd->DrawFlags = PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_VS_INSTANCED;
        Cmd->IndexBufferAddress = Addrs->Ib = DataMc + PS4_SO_SLOTS_PROBE_INDICES * sizeof(ULONG);
        Cmd->IndexBufferByteSize = Case->Count * sizeof(USHORT);
        Cmd->GsSo.RasterizedStream = MAXULONG;
    }
    for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
    {
        PS4_3D_SO_TARGET *Target = Case->Indexed ? &Cmd->GsSo.Targets[i] : &Cmd->SoSlots[i];

        Target->BufferAddress = Addrs->SoBuffers[i] =
            DataMc + i * PS4_SO_SLOTS_PROBE_REGION_DWORDS * sizeof(ULONG);
        Target->CursorAddress = Addrs->SoCursors[i] =
            DataMc + (PS4_SO_SLOTS_PROBE_CURSORS + i) * sizeof(ULONG);
        Target->BufferBytes = Case->SizeDwords[i] * sizeof(ULONG);
        Target->StrideBytes = Ps4SoSlotsProbeStride[i] * sizeof(ULONG);
        Target->OffsetBytes = Case->Append ? PS4_3D_SO_APPEND : Case->StartDwords[i] * sizeof(ULONG);
        Target->Enabled = 1UL;
    }
    return Ps4WddmValidSoDraw(Cmd);
}

NTSTATUS
Ps4Gfx3dProbeStreamOutputSlots(PPS4_GFX3D_STATE Gfx3d)
{
    enum { DataOffset = PS4_GFX3D_IB_SLOT_BYTES - 2048 };
    PS4_GS_PROBE_WORK *Work;
    ULONG Slot, i, k, IbDwords;
    ULONGLONG SlotMc, IbMc, Fence;
    PUCHAR SlotCpu;
    volatile ULONG *Data;
    NTSTATUS Status;

    PAGED_CODE();
    C_ASSERT(PS4_SO_SLOTS_PROBE_DWORDS * sizeof(ULONG) <= 2048);
    C_ASSERT(DataOffset >= PS4_WDDM_3D_SLOT_IB_OFF + PS4_WDDM_3D_SLOT_MIN_BYTES);
    Gfx3d->MultiSlotSoProbePassed = FALSE;
    if (!Gfx3d->Initialized || !Gfx3d->CompiledVsSoProbePassed)
        return STATUS_DEVICE_NOT_READY;
    Work = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Work), PS4_GS_PROBE_TAG);
    if (!Work)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    Data = (volatile ULONG *)(SlotCpu + DataOffset);
    for (i = 0; i < RTL_NUMBER_OF(Ps4SoSlotsProbeCases); ++i)
    {
        const PS4_SO_SLOTS_PROBE_CASE *Case = &Ps4SoSlotsProbeCases[i];
        ULONG Errors = 0UL, Buffer;

        if (!Case->Append)
            for (k = 0; k < PS4_SO_SLOTS_PROBE_INDICES; ++k)
                Data[k] = PS4_SO_SLOTS_PROBE_GUARD;
        for (k = 0; k < RTL_NUMBER_OF(Ps4SoSlotsProbeIndices); ++k)
            ((volatile USHORT *)&Data[PS4_SO_SLOTS_PROBE_INDICES])[k] = Ps4SoSlotsProbeIndices[k];
        if (!Ps4SoSlotsProbeRecord(Case, Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_VS_SO_SLOTS_PROBE_OFFSET,
                                   SlotMc + DataOffset, Work))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Work->Cmd, &Work->Addrs, TRUE, SlotCpu, SlotMc,
                                       DataOffset, &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            goto Done;
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            goto Done;
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (Status != STATUS_SUCCESS)
        {
            if (NT_SUCCESS(Status))
                Status = STATUS_IO_TIMEOUT;
            goto Done;
        }
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        for (Buffer = 0; Buffer < 4UL; ++Buffer)
        {
            const ULONG Cursor = Data[PS4_SO_SLOTS_PROBE_CURSORS + Buffer];

            if (Cursor != Ps4SoSlotsProbeCursor(Case, Buffer))
                ++Errors;
            for (k = 0; k < PS4_SO_SLOTS_PROBE_REGION_DWORDS; ++k)
                if (Data[Buffer * PS4_SO_SLOTS_PROBE_REGION_DWORDS + k] !=
                    Ps4SoSlotsProbeExpected(Case, Buffer, k))
                    ++Errors;
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: SO slots probe case=%lu buffer=%lu cursor=%lu expected=%lu errors=%lu\n",
                      i, Buffer, Cursor, Ps4SoSlotsProbeCursor(Case, Buffer), Errors);
        }
        if (Errors)
        {
            Status = STATUS_DATA_ERROR;
            goto Done;
        }
    }
    Gfx3d->MultiSlotSoProbePassed = TRUE;
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    ExFreePoolWithTag(Work, PS4_GS_PROBE_TAG);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeStreamOutputCounters(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    PS4_IB_BUILDER Ib;
    ULONG Slot, i;
    ULONGLONG SlotMc, Fence;
    PUCHAR SlotCpu;
    volatile ULONG *Data;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    C_ASSERT(PS4_WDDM_3D_SLOT_SCRATCH_OFF +
             4UL * PS4_GFX7_SO_COUNTER_PROBE_DWORDS * sizeof(ULONG) <= PS4_WDDM_3D_SLOT_IB_OFF);

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    Data = (volatile ULONG *)(SlotCpu + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
    Ps4IbInit(&Ib, (PULONG)(SlotCpu + PS4_WDDM_3D_SLOT_IB_OFF),
              (PS4_GFX3D_IB_SLOT_BYTES - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    for (i = 0; i < 4UL; ++i)
    {
        ULONG Base = i * PS4_GFX7_SO_COUNTER_PROBE_DWORDS;
        Data[Base] = 4UL * (i + 8UL);
        Data[Base + 1UL] = Data[Base + 2UL] = Data[Base + 3UL] = MAXULONG;
        if (!Ps4Gfx7EmitStreamOutputCounterProbe(&Ib, i, SlotMc + PS4_WDDM_3D_SLOT_SCRATCH_OFF +
            Base * sizeof(ULONG), 4UL * i))
        {
            Status = Ib.Overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
            goto Done;
        }
    }
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, SlotMc + PS4_WDDM_3D_SLOT_IB_OFF, Ib.Pos, 0UL, &Fence);
    if (!NT_SUCCESS(Status))
        goto Done;
    Gfx3d->SlotFence[Slot] = Fence;
    Gfx3d->SlotIsCompute[Slot] = FALSE;
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    for (i = 0; i < 4UL; ++i)
    {
        ULONG Base = i * PS4_GFX7_SO_COUNTER_PROBE_DWORDS;
        ULONG Immediate = Data[Base + 1UL], Restored = Data[Base + 2UL], Resumed = Data[Base + 3UL];
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: stream output counter slot=%lu immediate=%lu restored=%lu resumed=%lu\n",
                  i, Immediate, Restored, Resumed);
        if (Immediate != 4UL * i * sizeof(ULONG) ||
            Restored != 4UL * (i + 8UL) || Resumed != Immediate || Data[Base] != 4UL * (i + 8UL))
            Status = STATUS_DATA_ERROR;
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeDrawAuto(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    /* A triangle needs three whole vertices between the offset and the filled
     * size. Partial vertices and an offset past the filled size draw nothing;
     * the wide strides keep a wrapped subtraction or a wrong unit bounded. */
    static const struct { ULONG Filled, Offset, Stride; BOOLEAN Visible; } Cases[] =
    {
        {MAXULONG, 0, 0, TRUE}, /* Control: DRAW_INDEX_AUTO with three vertices. */
        {0, 0, 16, FALSE},
        {44, 0, 16, FALSE},
        {48, 0, 16, TRUE},
        {48, 16, 16, FALSE},
        {64, 16, 16, TRUE},
        {1524, 0, PS4_3D_DRAW_AUTO_MAX_STRIDE, TRUE},
        {508, 1016, PS4_3D_DRAW_AUTO_MAX_STRIDE, FALSE},
    };
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    C_ASSERT(PS4_GFX3D_RING_SLOTS >= 2);
    C_ASSERT(PS4_WDDM_3D_SLOT_SCRATCH_OFF + sizeof(PS4_3D_OCCLUSION_RESULT) + sizeof(ULONG) <=
             PS4_GFX3D_IB_SLOT_BYTES);

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    for (i = 0; i < RTL_NUMBER_OF(Cases); ++i)
    {
        ULONG Slot;
        ULONG Filled = Cases[i].Filled;
        BOOLEAN Auto = Filled != MAXULONG;
        ULONGLONG DataMc, Fence, Samples = ~0ULL;
        ULONGLONG Expected = Cases[i].Visible ? 64ULL : 0ULL;
        PS4_3D_OCCLUSION_RESULT *Data;

        Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
        if (!NT_SUCCESS(Status))
            break;
        Data = (PS4_3D_OCCLUSION_RESULT *)((PUCHAR)Gfx3d->IbBo.CpuVa +
            (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES + PS4_WDDM_3D_SLOT_SCRATCH_OFF);
        DataMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES + PS4_WDDM_3D_SLOT_SCRATCH_OFF;
        RtlZeroMemory(Data, sizeof(*Data));
        *(PULONG)(Data + 1) = Filled;
        KeMemoryBarrier();
        Status = Ps4Gfx3dSubmitOcclusionProbeDrawLocked(Gfx3d, DataMc, 0ULL,
            Auto ? DataMc + sizeof(*Data) : 0ULL, Cases[i].Offset, Cases[i].Stride, FALSE, &Fence);
        if (!NT_SUCCESS(Status))
            break;
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            break;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        if (!Ps4Gfx7ReadZpassCount(Data, &Samples) || Samples != Expected)
            Status = STATUS_DATA_ERROR;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: DrawAuto probe auto=%u filled=%lu offset=%lu stride=%lu samples=%I64u expected=%I64u status=0x%08lx\n",
                  (UINT)Auto, Filled, Cases[i].Offset, Cases[i].Stride, Samples, Expected, (ULONG)Status);
        if (!NT_SUCCESS(Status))
            break;
    }
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeSeparateVsSrvs(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    enum
    {
        Width = 8, Height = 8, Pitch = 256,
        TextureOffset = Pitch * Height, TextureBytes = 256, ProbePsSrvs = 8,
        VsTexture = ProbePsSrvs, ZeroTexture = VsTexture + 1,
        VsOffset = TextureOffset + (ZeroTexture + 1) * TextureBytes,
        PsOffset = VsOffset + PS4_GCN_SHADER_ALIGN_BYTES
    };
    const PS4_3D_SRV_BINDING Binding = {0, PS4_3D_FMT_R8G8B8A8_UNORM,
        1, 1, TextureBytes, TextureBytes, 0, 1, 1};
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG Slot, DataSlot, Pass, i;
    PUCHAR SlotCpu, DataCpu;
    ULONGLONG SlotMc, DataMc, TextureMc;
    NTSTATUS Status;

    C_ASSERT(PS4_GFX3D_RING_SLOTS >= 2);
    C_ASSERT(sizeof(Ps4GcnVsSeparateSrvProbe) <= PS4_GCN_SHADER_ALIGN_BYTES);
    C_ASSERT(PsOffset + sizeof(Ps4GcnPsSeparateSrvProbe) <= PS4_GFX3D_IB_SLOT_BYTES);
    C_ASSERT((VsOffset & (PS4_GCN_SHADER_ALIGN_BYTES - 1)) == 0);
    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &DataSlot);
    if (!NT_SUCCESS(Status))
        goto Done;
    ASSERT(Slot != DataSlot);
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    DataCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)DataSlot * PS4_GFX3D_IB_SLOT_BYTES;
    DataMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)DataSlot * PS4_GFX3D_IB_SLOT_BYTES;
    TextureMc = DataMc + TextureOffset;

    RtlZeroMemory(DataCpu, PS4_GFX3D_IB_SLOT_BYTES);
    RtlCopyMemory(DataCpu + VsOffset, Ps4GcnVsSeparateSrvProbe, sizeof(Ps4GcnVsSeparateSrvProbe));
    RtlCopyMemory(DataCpu + PsOffset, Ps4GcnPsSeparateSrvProbe, sizeof(Ps4GcnPsSeparateSrvProbe));
    for (i = 0; i < ZeroTexture; ++i)
        *(PULONG)(DataCpu + TextureOffset + i * TextureBytes) = 0xFF0000FFUL;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS;
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Width;
    Cmd.RtvHeight = Height;
    Cmd.RtvPitchBytes = Pitch;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 0xFUL;
    Cmd.Vs.PgmRsrc1 = Cmd.Ps.PgmRsrc1 = PS4_SRV_PROBE_RSRC1;
    Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 1UL;
    Cmd.Ps.PsInputEna = PS4_3D_PS_IN_PERSP_CENTER;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsSeparateSrvProbe);
    Cmd.Ps.CodeSizeBytes = sizeof(Ps4GcnPsSeparateSrvProbe);
    Cmd.VsSrvs[PS4_SRV_PROBE_VS_SLOT] = Binding;
    for (i = 0; i < ProbePsSrvs; ++i)
        Cmd.PsSrvs[i] = Binding;
    Addrs.ProbeSeparateVsSrvs = TRUE;
    Addrs.VsCode = DataMc + VsOffset;
    Addrs.PsCode = DataMc + PsOffset;
    Addrs.Rtv = DataMc;

    /* Replace one source at a time, without changing any texels in flight. */
    for (Pass = 0; Pass <= ZeroTexture; ++Pass)
    {
        const ULONG Expected = Pass == 0 ? 0xFF00FFFFUL : Pass == ZeroTexture ? 0xFF000000UL : 0xFF00FF00UL;
        ULONG IbDwords, X, Y;
        ULONGLONG IbMc, Fence;

        RtlZeroMemory(DataCpu, TextureOffset);
        for (i = 0; i < ProbePsSrvs; ++i)
            Addrs.PsSrvs[i] = TextureMc + (Pass == i + 1 ? ZeroTexture : i) * TextureBytes;
        Addrs.VsSrvs[PS4_SRV_PROBE_VS_SLOT] = TextureMc + (Pass == ZeroTexture ? ZeroTexture : VsTexture) * TextureBytes;
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc, PS4_GFX3D_IB_SLOT_BYTES,
                                       &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            break;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            break;
        Gfx3d->SlotFence[Slot] = Gfx3d->SlotFence[DataSlot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = Gfx3d->SlotIsCompute[DataSlot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            break;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        for (Y = 0; Y < Height; ++Y)
        {
            const volatile ULONG *Row = (const volatile ULONG *)(DataCpu + Y * Pitch);
            for (X = 0; X < Width; ++X)
            {
                ULONG Pixel = Row[X];

                if (Pixel != Expected)
                {
                    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: separate VS SRV probe pass=%lu pixel=(%lu,%lu) got=%08lx expected=%08lx\n",
                              Pass, X, Y, Pixel, Expected);
                    Status = STATUS_DATA_ERROR;
                    goto Done;
                }
            }
        }
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeExtendedBindings(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    static const ULONG Ps[] =
    {
        0xBEFC0310UL, 0x7E040280UL, 0x7E060280UL, 0x7E080280UL,
        0x7E0A0280UL, 0xC0900180UL, 0xBF8C007FUL, 0xC2182108UL,
        0xBF8C007FUL, 0x7E0C0230UL, 0xC0900180UL, 0xBF8C007FUL,
        0xC2182109UL, 0xBF8C007FUL, 0x7E0E0230UL, 0xC0900180UL,
        0xBF8C007FUL, 0xC218210AUL, 0xBF8C007FUL, 0x7E100230UL,
        0xC0900180UL, 0xBF8C007FUL, 0xC218210BUL, 0xBF8C007FUL,
        0x7E120230UL, 0x7E040306UL, 0x7E060307UL, 0x7E080308UL,
        0x7E0A0309UL, 0xF800180FUL, 0x05040302UL, 0xBF810000UL
    };
    enum
    {
        Width = 8, Height = 8, Pitch = 256,
        VsOffset = 0x800, PsOffset = 0x900, CbOffset = 0xA00
    };
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONGLONG Fence, IbMc, SlotMc, DataMc;
    PULONG Pixels, Cb;
    PUCHAR SlotCpu, DataCpu;
    ULONG Slot, DataSlot, IbDwords, i;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &DataSlot);
    if (!NT_SUCCESS(Status))
        goto Done;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    DataCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)DataSlot * PS4_GFX3D_IB_SLOT_BYTES;
    DataMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)DataSlot * PS4_GFX3D_IB_SLOT_BYTES;
    RtlZeroMemory(DataCpu, PS4_GFX3D_IB_SLOT_BYTES);
    RtlCopyMemory(DataCpu + VsOffset, Ps4GcnVsOcclusionProbe, sizeof(Ps4GcnVsOcclusionProbe));
    RtlCopyMemory(DataCpu + PsOffset, Ps, sizeof(Ps));
    Cb = (PULONG)(DataCpu + CbOffset);
    for (i = 0; i < 16UL; ++i)
        Cb[i] = 0x3F800000UL;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Width;
    Cmd.RtvHeight = Height;
    Cmd.RtvPitchBytes = Pitch;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 0xFUL;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps);
    Cmd.Ps.PgmRsrc1 = 0x002C01D1UL;
    Cmd.Ps.PgmRsrc2 = 0x20UL;
    Cmd.PsCbs[4].ByteSize = 64UL;
    Addrs.VsCode = DataMc + VsOffset;
    Addrs.PsCode = DataMc + PsOffset;
    Addrs.Rtv = DataMc;
    Addrs.PsCbs[4] = DataMc + CbOffset;
    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                     PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: extended CB4 build status=0x%08lx dwords=%lu\n",
              (ULONG)Status, IbDwords);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: extended CB4 submit status=0x%08lx fence=%I64u\n",
              (ULONG)Status, Fence);
    if (!NT_SUCCESS(Status))
        goto Done;
    Gfx3d->SlotFence[Slot] = Gfx3d->SlotFence[DataSlot] = Fence;
    Gfx3d->SlotIsCompute[Slot] = Gfx3d->SlotIsCompute[DataSlot] = FALSE;
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: extended CB4 fence status=0x%08lx\n", (ULONG)Status);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    Pixels = (PULONG)DataCpu;
    for (i = 0; i < Pitch / sizeof(ULONG) * Height; ++i)
    {
        ULONG X = i % (Pitch / sizeof(ULONG));
        ULONG Y = i / (Pitch / sizeof(ULONG));
        if (X < Width && Y < Height && Pixels[i] != 0xFFFFFFFFUL)
        {
            Ps4GpuLog(Ps4GpuLogProbe,
                      "ps4gpu: extended CB4 probe pixel=%lu got=%08lx expected=ffffffff\n",
                      i, (ULONG)Pixels[i]);
            Status = STATUS_DATA_ERROR;
            break;
        }
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeVolumeSampling(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    static const ULONG Ps[] =
    {
        0xBEB4047EUL, 0xBEFE0A7EUL, 0xBEFC0310UL, 0xBE980406UL,
        0xBE9A0408UL, 0xBE9C040AUL, 0xBE9E040CUL, 0xC0940150UL,
        0xBF8C007FUL, 0x7E040280UL, 0x7E060280UL, 0x7E080280UL,
        0x7E0A0280UL, 0x7E1C02F0UL, 0x7E1E02F0UL, 0x7E2002F0UL,
        0xF0800F00UL, 0x0146060EUL, 0xBF8C0F70UL, 0x7E040306UL,
        0x7E060307UL, 0x7E080308UL, 0x7E0A0309UL, 0x87FE347EUL,
        0xF800180FUL, 0x05040302UL, 0xBF810000UL
    };
    enum { Width = 8, Height = 8, Pitch = 256, VsOffset = 0x800, PsOffset = 0x900, TextureOffset = 0xA00 };
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONGLONG Fence, IbMc, SlotMc, DataMc;
    PULONG Pixels, Texture;
    PUCHAR SlotCpu, DataCpu;
    ULONG Slot, DataSlot, IbDwords, i;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &DataSlot);
    if (!NT_SUCCESS(Status))
        goto Done;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    DataCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)DataSlot * PS4_GFX3D_IB_SLOT_BYTES;
    DataMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)DataSlot * PS4_GFX3D_IB_SLOT_BYTES;
    RtlZeroMemory(DataCpu, PS4_GFX3D_IB_SLOT_BYTES);
    RtlCopyMemory(DataCpu + VsOffset, Ps4GcnVsOcclusionProbe, sizeof(Ps4GcnVsOcclusionProbe));
    RtlCopyMemory(DataCpu + PsOffset, Ps, sizeof(Ps));
    Texture = (PULONG)(DataCpu + TextureOffset);
    *Texture = 0xFFFFFFFFUL;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.VertexOrIndexCount = 3UL;
    Cmd.InstanceCount = 1UL;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Width;
    Cmd.RtvHeight = Height;
    Cmd.RtvPitchBytes = Pitch;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ColorWriteMask = 0xFUL;
    Cmd.Vs.CodeSizeBytes = sizeof(Ps4GcnVsOcclusionProbe);
    Cmd.Vs.PgmRsrc1 = PS4_GCN_RSRC1_VS_OCCLUSION_PROBE;
    Cmd.Ps.CodeSizeBytes = sizeof(Ps);
    Cmd.Ps.PgmRsrc1 = 0x002C01C4UL;
    Cmd.Ps.PgmRsrc2 = 0x20UL;
    Cmd.PsSrvs[0].Format = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.PsSrvs[0].Width = 1UL;
    Cmd.PsSrvs[0].Height = 1UL;
    Cmd.PsSrvs[0].PitchBytes = 4UL;
    Cmd.PsSrvs[0].ByteSize = 4UL;
    Cmd.PsSrvs[0].Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
    Cmd.PsSrvs[0].DepthOrArray = 1UL;
    Cmd.PsSrvs[0].MipLevels = 1UL;
    Cmd.PsSamplers[0].AddressU = Cmd.PsSamplers[0].AddressV = Cmd.PsSamplers[0].AddressW =
        PS4_3D_ADDR_CLAMP;
    Cmd.PsSamplers[0].MaxLod = 1.0f;
    Addrs.VsCode = DataMc + VsOffset;
    Addrs.PsCode = DataMc + PsOffset;
    Addrs.Rtv = DataMc;
    Addrs.PsSrvs[0] = DataMc + TextureOffset;
    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, TRUE, SlotCpu, SlotMc,
                                     PS4_GFX3D_IB_SLOT_BYTES, &IbMc, &IbDwords);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
    if (!NT_SUCCESS(Status))
        goto Done;
    Gfx3d->SlotFence[Slot] = Gfx3d->SlotFence[DataSlot] = Fence;
    Gfx3d->SlotIsCompute[Slot] = Gfx3d->SlotIsCompute[DataSlot] = FALSE;
    Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    KeMemoryBarrier();
    Pixels = (PULONG)DataCpu;
    for (i = 0; i < Width * Height; ++i)
    {
        ULONG X = i % Width, Y = i / Width;
        if (Pixels[Y * (Pitch / sizeof(ULONG)) + X] != 0xFFFFFFFFUL)
        {
            Status = STATUS_DATA_ERROR;
            break;
        }
    }
Done:
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbeOcclusionReduction(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    typedef struct _PS4_OCCLUSION_PROBE_DATA
    {
        PS4_3D_OCCLUSION_RESULT Counters[2];
        ULONG Reduction;
        ULONG Conditions[2];
        ULONG Executed[2];
        ULONG DrawConditions[2];
    } PS4_OCCLUSION_PROBE_DATA;
    enum { Synthetic, Draw, EmptyQuery, PredicatedDraw, SeedVisible, SeedInvalid };
    enum { Single, ThenOccluded, ThenVisible, ThenInvalid, ThenDraw };
    static const struct
    {
        ULONGLONG Before, After;
        ULONG Rb;
        BOOLEAN InvalidTail;
        ULONG Expected;
        ULONG Input;
        ULONG Sequence;
        ULONG VisibleMask;
    } Cases[] =
    {
        {0, 0, 0, FALSE, MAXULONG, Synthetic, Single, 0},
        {PS4_3D_OCCLUSION_VALID | 7ULL, PS4_3D_OCCLUSION_VALID | 7ULL, 0, FALSE, 0, Synthetic, Single, 0},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID | (1ULL << 32), 15, FALSE, 1, Synthetic, Single, 0},
        {~0ULL, PS4_3D_OCCLUSION_VALID, 15, FALSE, 1, Synthetic, Single, 0},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID | 1ULL, 0, TRUE, MAXULONG, Synthetic, Single, 0},
        {0, 0, 0, FALSE, 0, EmptyQuery, Single, 0},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID, 0, FALSE, 1, Synthetic, ThenVisible, 0},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID | 1ULL, 15, FALSE, 1, Synthetic, ThenOccluded, 0},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID | 1ULL, 15, FALSE, MAXULONG, Synthetic, ThenInvalid, 0},
        {0, 0, 0, FALSE, 0, Draw, Single, 0},
        {0, 0, 0, FALSE, 1, Draw, Single, 1},
        {0, 0, 0, FALSE, 0, Draw, ThenDraw, 0},
        {0, 0, 0, FALSE, 1, Draw, ThenDraw, 1},
        {0, 0, 0, FALSE, 1, Draw, ThenDraw, 2},
        {0, 0, 0, FALSE, 0, PredicatedDraw, Single, 0},
        {0, 0, 0, FALSE, 1, PredicatedDraw, Single, 1},
        {0, 0, 0, FALSE, 0, PredicatedDraw, ThenDraw, 0},
        {0, 0, 0, FALSE, 1, PredicatedDraw, ThenDraw, 2},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID, 0, FALSE, 1, SeedVisible, Single, 0},
        {PS4_3D_OCCLUSION_VALID, PS4_3D_OCCLUSION_VALID | 1ULL, 0, FALSE, MAXULONG, SeedInvalid, Single, 0},
    };
    enum { ProbeDataOffset = PS4_GFX3D_IB_SLOT_BYTES - 1024UL };
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    /* The consumer reserves one slot before the two draw slots. */
    C_ASSERT(PS4_GFX3D_RING_SLOTS >= 1 + RTL_NUMBER_OF(((PS4_OCCLUSION_PROBE_DATA *)0)->Counters));
    C_ASSERT(PS4_3D_OCCLUSION_MAX_RBS == 16);
    C_ASSERT(PS4_3D_OCCLUSION_VALID == (1ULL << 63));
    C_ASSERT(sizeof(PS4_3D_OCCLUSION_RESULT) == 256);
    C_ASSERT((PS4_3D_CS_TBL_UAV_OFFSET + 8UL * sizeof(ULONG)) / sizeof(ULONG) == 0x88);
    C_ASSERT(FIELD_OFFSET(PS4_OCCLUSION_PROBE_DATA, Executed) -
             FIELD_OFFSET(PS4_OCCLUSION_PROBE_DATA, Reduction) == sizeof(PS4_3D_OCCLUSION_PREDICATE));
    C_ASSERT(ProbeDataOffset >= PS4_WDDM_3D_SLOT_MIN_BYTES);
    C_ASSERT(ProbeDataOffset + sizeof(PS4_OCCLUSION_PROBE_DATA) <= PS4_GFX3D_IB_SLOT_BYTES);

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_REDUCE_OCCLUSION;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd.Size = sizeof(Cmd);

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    for (i = 0; i < RTL_NUMBER_OF(Cases); ++i)
    {
        PS4_IB_BUILDER Ib;
        PS4_OCCLUSION_PROBE_DATA *Data;
        volatile PS4_OCCLUSION_PROBE_DATA *Result;
        ULONG Slot, IbDwords, Reduction, Visible, Occluded, ExecutedVisible, ExecutedOccluded;
        ULONG Count = Cases[i].Input == EmptyQuery ? 0UL : (Cases[i].Sequence == Single ? 1UL : 2UL);
        ULONG ExpectVisible = (Cases[i].Expected == 1UL) ? 1UL : 0UL;
        ULONG ExpectOccluded = (Cases[i].Expected == 0UL) ? 1UL : 0UL;
        PUCHAR SlotCpu;
        ULONGLONG SlotMc, IbMc, DataMc, Fence;

        Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
        if (!NT_SUCCESS(Status))
            break;
        SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        Data = (PS4_OCCLUSION_PROBE_DATA *)(SlotCpu + ProbeDataOffset);
        DataMc = SlotMc + ProbeDataOffset;
        RtlZeroMemory(Data, sizeof(*Data));
        Data->Counters[0].Counters[Cases[i].Rb][0] = Cases[i].Before;
        Data->Counters[0].Counters[Cases[i].Rb][1] = Cases[i].After;
        if (Cases[i].InvalidTail)
            Data->Counters[0].Counters[PS4_3D_OCCLUSION_MAX_RBS - 1][0] = PS4_3D_OCCLUSION_VALID;
        if (Cases[i].Input == Synthetic && Count == 2)
        {
            Data->Counters[1].Counters[0][0] = PS4_3D_OCCLUSION_VALID;
            if (Cases[i].Sequence != ThenInvalid)
                Data->Counters[1].Counters[0][1] = PS4_3D_OCCLUSION_VALID |
                                                  (Cases[i].Sequence == ThenVisible ? 1ULL : 0ULL);
        }
        Data->Reduction = Cases[i].Input == SeedVisible ? 1UL :
                          Cases[i].Input == SeedInvalid ? MAXULONG : 0xccccccccUL;
        Data->Conditions[0] = 1UL - ExpectVisible;
        Data->Conditions[1] = 1UL - ExpectOccluded;
        if (Cases[i].Input == PredicatedDraw)
        {
            for (ULONG DrawIndex = 0; DrawIndex < Count; ++DrawIndex)
                Data->DrawConditions[DrawIndex] = (Cases[i].VisibleMask >> DrawIndex) & 1UL;
        }
        Cmd.CopyWidth = Count;
        Cmd.CopyHeight = Cases[i].Input == SeedVisible || Cases[i].Input == SeedInvalid ?
                         PS4_3D_OCCLUSION_REDUCE_ACCUMULATE : 0UL;
        Addrs.Src = Count ? DataMc : 0ULL;
        Addrs.Dst = DataMc + FIELD_OFFSET(PS4_OCCLUSION_PROBE_DATA, Reduction);
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, FALSE, SlotCpu, SlotMc,
                                       ProbeDataOffset, &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            break;

        Ps4IbInit(&Ib, (PULONG)(SlotCpu + (SIZE_T)(IbMc - SlotMc)),
                  (ULONG)((DataMc - IbMc) / sizeof(ULONG)));
        Ib.Pos = IbDwords;
        Ps4IbOcclusionProbeTail(&Ib, DataMc + FIELD_OFFSET(PS4_OCCLUSION_PROBE_DATA, Conditions),
                                DataMc + FIELD_OFFSET(PS4_OCCLUSION_PROBE_DATA, Executed));
        if (Ib.Overflow)
        {
            Status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        if (Cases[i].Input == Draw || Cases[i].Input == PredicatedDraw)
        {
            BOOLEAN Predicated = Cases[i].Input == PredicatedDraw;
            Status = Ps4Gfx3dSubmitOcclusionProbeDrawsLocked(Gfx3d, Slot, DataMc,
                Predicated ? DataMc + FIELD_OFFSET(PS4_OCCLUSION_PROBE_DATA, DrawConditions) : 0ULL,
                Count, Predicated ? MAXULONG : Cases[i].VisibleMask);
            if (!NT_SUCCESS(Status))
                break;
        }
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, Ib.Pos, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            break;
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            break;

        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        Result = Data;
        Reduction = Result->Reduction;
        Visible = Result->Conditions[0];
        Occluded = Result->Conditions[1];
        ExecutedVisible = Result->Executed[0];
        ExecutedOccluded = Result->Executed[1];
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 occlusion reduction sample=%lu input=%lu records=%lu draw-mask=%lu status=%08lx expected=%08lx conditions=%lu/%lu executed=%lu/%lu\n",
                  i, Cases[i].Input, Count, Cases[i].VisibleMask, Reduction, Cases[i].Expected, Visible, Occluded,
                  ExecutedVisible, ExecutedOccluded);
        if (Reduction != Cases[i].Expected || Visible != ExpectVisible || Occluded != ExpectOccluded ||
            ExecutedVisible != ExpectVisible || ExecutedOccluded != ExpectOccluded)
        {
            Status = STATUS_DATA_ERROR;
            break;
        }
    }
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbePredicatedResource(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG Op)
{
    enum { Dim = 8, Pitch = 64, Pixels = Dim * Pitch,
           TargetOffset = PS4_GFX3D_IB_SLOT_BYTES - Pixels * sizeof(ULONG),
           FlagOffset = TargetOffset - sizeof(ULONG),
           SourcePitch = 12, SourceRows = 2,
           SourceOffset = FlagOffset - SourcePitch * SourceRows * sizeof(ULONG) };
    const ULONG Guard = 0xFF123456UL;
    const ULONG Green = 0xFF00FF00UL;
    const BOOLEAN Linear = Op == PS4_3D_OP_COPY_LINEAR, Rect = Op == PS4_3D_OP_COPY_2D;
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG Condition;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    C_ASSERT(SourceOffset >= PS4_WDDM_3D_SLOT_MIN_BYTES && (TargetOffset & 255UL) == 0);

    if (!Linear && !Rect && Op != PS4_3D_OP_CLEAR_RTV)
        return STATUS_INVALID_PARAMETER;
    Cmd.Op = Op;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    if (Linear)
        Cmd.CopyWidth = Dim * sizeof(ULONG);
    else if (Rect)
    {
        Cmd.CopyWidth = Cmd.SrcWidth = Cmd.DstWidth = Dim;
        Cmd.CopyHeight = Cmd.SrcHeight = SourceRows;
        Cmd.DstHeight = Dim;
        Cmd.CopyBpp = sizeof(ULONG);
        Cmd.SrcPitchBytes = SourcePitch * sizeof(ULONG);
        Cmd.DstPitchBytes = Pitch * sizeof(ULONG);
    }
    else
    {
        Cmd.RtvFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
        Cmd.RtvWidth = Cmd.RtvHeight = Dim;
        Cmd.RtvPitchBytes = Pitch * sizeof(ULONG);
        Cmd.ClearColor[1] = Cmd.ClearColor[3] = 1.0f;
    }

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    for (Condition = 0; Condition <= 1; ++Condition)
    {
        ULONG Slot, IbDwords, FirstBad, Bad, i;
        PUCHAR SlotCpu;
        PULONG Target;
        ULONGLONG SlotMc, IbMc, Fence;

        Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
        if (!NT_SUCCESS(Status))
            break;
        SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        Target = (PULONG)(SlotCpu + TargetOffset);
        for (i = 0; i < Pixels; ++i)
            Target[i] = Guard;
        *(PULONG)(SlotCpu + FlagOffset) = Condition;
        if (Linear || Rect)
        {
            PULONG Source = (PULONG)(SlotCpu + SourceOffset);
            for (i = 0; i < SourcePitch * SourceRows; ++i)
                Source[i] = i % SourcePitch < Dim ? Green : Guard;
            Addrs.Src = SlotMc + SourceOffset;
            Addrs.Dst = SlotMc + TargetOffset;
        }
        else
            Addrs.Rtv = SlotMc + TargetOffset;
        Addrs.Predicate = SlotMc + FlagOffset;
        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, FALSE, SlotCpu, SlotMc,
                                       SourceOffset, &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            break;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            break;
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            break;
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        Bad = Ps4Gfx7CheckResolvePixels(Target, Pitch, Dim, Dim, Linear ? 1UL : Rect ? SourceRows : Dim,
                                       Condition ? Green : Guard, Guard, &FirstBad);
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 predicated %s condition=%lu mismatches=%lu first_bad=%lu\n",
                  Linear ? "linear copy" : Rect ? "rect copy" : "clear", Condition, Bad, FirstBad);
        if (Bad)
        {
            Status = STATUS_DATA_ERROR;
            break;
        }
    }
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dProbePipelineStats(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN Predicated)
{
    static const struct
    {
        ULONG Groups[3];
        BOOLEAN Indirect;
        LONG Condition;
        ULONGLONG Expected;
    } Cases[] =
    {
        {{0, 1, 1}, FALSE, -1, 0},
        {{2, 1, 1}, FALSE, -1, 120},
        {{2, 1, 3}, TRUE, -1, 360},
        {{2, 0, 3}, TRUE, -1, 0},
        {{2, 1, 1}, FALSE, 0, 0},
        {{2, 1, 1}, FALSE, 1, 120},
        {{2, 1, 3}, TRUE, 0, 0},
        {{2, 1, 3}, TRUE, 1, 360},
    };
    enum { ProbeDataOffset = PS4_GFX3D_IB_SLOT_BYTES - 256UL };
    PS4_WDDM_3D_CMD Cmd = {0};
    PS4_WDDM_3D_ADDRS Addrs = {0};
    ULONG Slot, IbDwords, i;
    ULONGLONG SlotMc, IbMc, Fence;
    PUCHAR SlotCpu;
    PS4_3D_PIPELINE_RESULT *Result;
    ULONG *IndirectArgs;
    ULONGLONG Before, After;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!Gfx3d->Initialized)
        return STATUS_DEVICE_NOT_READY;
    C_ASSERT(ProbeDataOffset >= PS4_WDDM_3D_SLOT_MIN_BYTES);
    C_ASSERT((ProbeDataOffset & 7UL) == 0UL);
    C_ASSERT((sizeof(PS4_3D_PIPELINE_RESULT) & 7UL) == 0UL);
    C_ASSERT(ProbeDataOffset + sizeof(PS4_3D_PIPELINE_RESULT) + sizeof(Cases[0].Groups) + sizeof(ULONG) <=
             PS4_GFX3D_IB_SLOT_BYTES);

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Op = PS4_3D_OP_DISPATCH;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS;
    if (Predicated)
        Cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    Cmd.Size = sizeof(Cmd);
    Cmd.ThreadGroupSize[0] = 3;
    Cmd.ThreadGroupSize[1] = 4;
    Cmd.ThreadGroupSize[2] = 5;
    Cmd.Cs.CodeSizeBytes = sizeof(Ps4GcnCsStatsProbe);
    Cmd.Cs.PgmRsrc1 = PS4_GCN_RSRC1_CS_MAD;
    Addrs.CsCode = Gfx3d->ShaderBo.GpuMcAddr + PS4_GCN_CS_STATS_PROBE_OFFSET;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    for (i = 0; i < RTL_NUMBER_OF(Cases); ++i)
    {
        if ((Cases[i].Condition >= 0) != Predicated)
            continue;
        Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
        if (!NT_SUCCESS(Status))
            break;
        SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)Slot * PS4_GFX3D_IB_SLOT_BYTES;
        /* The compute descriptor table uses the regular scratch area. */
        Result = (PS4_3D_PIPELINE_RESULT *)(SlotCpu + ProbeDataOffset);
        IndirectArgs = (ULONG *)(Result + 1);
        RtlFillMemory(Result, sizeof(*Result), 0xFF);
        Addrs.Src = SlotMc + ProbeDataOffset;
        Addrs.Indirect = 0ULL;
        if (Predicated)
        {
            IndirectArgs[3] = (ULONG)Cases[i].Condition;
            Addrs.Predicate = Addrs.Src + sizeof(*Result) + sizeof(Cases[i].Groups);
        }
        Cmd.DispatchFlags = 0UL;
        if (Cases[i].Indirect)
        {
            RtlZeroMemory(Cmd.DispatchGroups, sizeof(Cmd.DispatchGroups));
            RtlCopyMemory(IndirectArgs, Cases[i].Groups, sizeof(Cases[i].Groups));
            Addrs.Indirect = Addrs.Src + sizeof(*Result);
            Cmd.DispatchFlags = PS4_3D_DISPATCH_INDIRECT;
        }
        else
        {
            RtlCopyMemory(Cmd.DispatchGroups, Cases[i].Groups, sizeof(Cmd.DispatchGroups));
        }

        Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d, &Cmd, &Addrs, FALSE, SlotCpu, SlotMc,
                                       ProbeDataOffset, &IbMc, &IbDwords);
        if (!NT_SUCCESS(Status))
            break;
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        Status = Ps4Gfx7SubmitIb(Gfx3d->Gfx, FALSE, IbMc, IbDwords, 0UL, &Fence);
        if (!NT_SUCCESS(Status))
            break;
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            break;

        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        KeMemoryBarrier();
        Before = ((volatile PS4_3D_PIPELINE_RESULT *)Result)->Before.CsInvocations;
        After = ((volatile PS4_3D_PIPELINE_RESULT *)Result)->After.CsInvocations;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 pipeline stats condition=%ld indirect=%u groups=%lux%lux%lu CS before=%I64u after=%I64u expected=%I64u\n",
                  Cases[i].Condition, (UINT)Cases[i].Indirect, Cases[i].Groups[0], Cases[i].Groups[1],
                  Cases[i].Groups[2], Before, After, Cases[i].Expected);
        if (Before == ~0ULL || After == ~0ULL || After - Before != Cases[i].Expected)
        {
            Status = STATUS_DATA_ERROR;
            break;
        }
    }
    KeReleaseMutex(&Gfx3d->Lock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gfx3dExecWddmCmd(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _In_ BOOLEAN WaitIdle,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs)
{
    ULONG Slot;
    SIZE_T SlotOff;
    PVOID SlotCpu;
    ULONGLONG SlotMc;
    ULONGLONG IbMcAddr = 0ULL;
    ULONG IbDwords = 0UL;
    ULONGLONG Fence = 0ULL;
    LARGE_INTEGER Start, End, Freq;
    NTSTATUS Status;

    if (OutFence != NULL)
        *OutFence = 0ULL;
    if (OutDurationUs != NULL)
        *OutDurationUs = 0UL;

    if (Gfx3d == NULL || !Gfx3d->Initialized || Cmd == NULL || Addrs == NULL)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Gfx3d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gfx3dAcquireSlotLocked(Gfx3d, &Slot);
    if (!NT_SUCCESS(Status))
    {
        KeReleaseMutex(&Gfx3d->Lock, FALSE);
        return Status;
    }
    SlotOff = (SIZE_T)Slot * PS4_GFX3D_IB_SLOT_BYTES;
    SlotCpu = (PUCHAR)Gfx3d->IbBo.CpuVa + SlotOff;
    SlotMc = Gfx3d->IbBo.GpuMcAddr + (ULONGLONG)SlotOff;

    Status = Ps4Gfx3dBuildWddmCmdIb(Gfx3d,
                                    Cmd,
                                    Addrs,
                                    FALSE,
                                    SlotCpu,
                                    SlotMc,
                                    PS4_GFX3D_IB_SLOT_BYTES,
                                    &IbMcAddr,
                                    &IbDwords);
    if (!NT_SUCCESS(Status))
    {
        KeReleaseMutex(&Gfx3d->Lock, FALSE);
        return Status;
    }

    if (IbDwords == 0UL)
    {
        KeReleaseMutex(&Gfx3d->Lock, FALSE);
        if (WaitIdle)
        {
            Ps4WaitRingIdleBeforeReuse(Gfx3d->Gfx, FALSE);
            KeMemoryBarrier();
            Ps4Gmc7FlushHdp(Gfx3d->Gmc);
        }
        return STATUS_SUCCESS;
    }

    KeMemoryBarrier();
    Start = KeQueryPerformanceCounter(&Freq);

    Status = Ps4Gfx7SubmitIbWithWait(Gfx3d->Gfx,
                                     FALSE,
                                     IbMcAddr,
                                     IbDwords,
                                     0UL,
                                     WaitMemGpuAddr,
                                     WaitMemRef,
                                     &Fence);
    if (NT_SUCCESS(Status))
    {
        Gfx3d->SlotFence[Slot] = Fence;
        Gfx3d->SlotIsCompute[Slot] = FALSE;
        /* Programmable path modifies full GFX7 context state; force canned path to re-emit base state */
        InterlockedExchange(&Gfx3d->BaseStateInitialized, 0);
    }

    KeReleaseMutex(&Gfx3d->Lock, FALSE);

    if (NT_SUCCESS(Status) && WaitIdle)
    {
        Status = Ps4Gfx7WaitFence(Gfx3d->Gfx, FALSE, Fence, PS4_GFX3D_FENCE_TIMEOUT_MS);
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Gfx3d->Gmc);
    }

    End = KeQueryPerformanceCounter(NULL);

    if (NT_SUCCESS(Status))
    {
        if (Cmd->Op == PS4_3D_OP_DRAW)
            InterlockedIncrement64(&Gfx3d->DrawCount);
        else if (Cmd->Op == PS4_3D_OP_CLEAR_RTV || Cmd->Op == PS4_3D_OP_CLEAR_DSV)
            InterlockedIncrement64(&Gfx3d->ClearCount);
    }

    if (OutFence != NULL)
        *OutFence = Fence;
    if (OutDurationUs != NULL)
        *OutDurationUs = Ps4ElapsedUs(Start, End, Freq);

    return Status;
}
