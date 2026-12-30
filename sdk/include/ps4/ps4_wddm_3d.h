/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM 3D Shared Contract
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Frozen binary ABI between ps4d3d11.dll (native D3D11 WDDM UMD),
 *              its DXBC->GCN 1.1 shader compiler, and ps4gpu.sys (PS4 GFX7 KMD).
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#ifndef FIELD_OFFSET
#define FIELD_OFFSET(type, member) ((ULONG)__builtin_offsetof(type, member))
#endif

#include <ps4/ps4gfx7_msaa.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Command Stream Identification
 *
 * WDDM command buffers submitted via pfnRenderCb contain either:
 *   - SOFTGPU_CMD_MAGIC      ('SGMD' = 0x444D4753): legacy 2D sDMA0 commands
 *   - PS4_WDDM_3D_CMD_MAGIC  ('P43D' = 0x44333450): programmable GFX7 3D /
 *                                                   general copy commands
 *
 * All resource address fields in PS4_WDDM_3D_CMD are 8-byte aligned ULONGLONG
 * slots patched by SoftGpuDdiPatch with the allocation's slab physical address
 * (plus AllocationOffset), then translated by Ps4WddmDmaSubmitCommand into PS4
 * GPU MC addresses inside the mapped WDDM GART slab.
 * ============================================================================ */

#define PS4_WDDM_3D_CMD_MAGIC       0x44333450UL /* 'P43D' */
#define PS4_WDDM_3D_CMD_VERSION     3UL
#define PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS 4UL
#define PS4_WDDM_3D_CMD_VERSION_MRT 5UL
#define PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS 6UL
#define PS4_WDDM_3D_CMD_VERSION_VS_SRVS 7UL /* Plain single-RTV DRAW only. */
#define PS4_WDDM_3D_CMD_VERSION_SO 8UL /* Direct, non-indexed, SO-only point list. */
/* 10 and 23 were pixel UAVs in the record, now a section of ps4_wddm_3d_ext.h. Do not use them again. */
#define PS4_WDDM_3D_CMD_VERSION_POINT_GS 11UL
/* 12 was a fixed triangle patch. Do not use it again. */
#define PS4_WDDM_3D_CMD_VERSION_SO_SLOTS 13UL /* Up to four direct SO buffers, stream zero. */
#define PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS 14UL /* Point, line or triangle GS inputs. */
#define PS4_WDDM_3D_CMD_VERSION_GS_SO 15UL /* Four-stream GS/SO; VS pass-through is allowed. */
#define PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO 16UL /* GPU count from a qualified SO cursor. */
#define PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT 17UL /* v14 geometry stages with v5 color targets. */
#define PS4_WDDM_3D_CMD_VERSION_TESS 18UL /* Hull and domain shader, any D3D11 patch. */
#define PS4_WDDM_3D_CMD_VERSION_TESS_GS 19UL /* v18 patches with v14 geometry stages. */
#define PS4_WDDM_3D_CMD_VERSION_TESS_SO 20UL /* v18 patches with v15 stream output. */
#define PS4_WDDM_3D_CMD_VERSION_TESS_MRT 21UL /* v18 patches with v5 color targets. */
#define PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT 22UL /* v18 patches with the v17 geometry stages and targets. */
#define PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO 24UL /* v18 patches with the v16 vertex count. */

/* DRAW extension bits. Old readers reject unsupported rasterizer state. */
#define PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES (1UL << 31)
#define PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL (1UL << 30)
#define PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL (1UL << 29)
#define PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES (1UL << 28)
#define PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID (1UL << 27)
#define PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER (1UL << 26)
#define PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP (1UL << 25)
#define PS4_WDDM_3D_CMD_VERSION_BC_1D (1UL << 24) /* DRAW and DISPATCH */
#define PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS (1UL << 23)
#define PS4_WDDM_3D_CMD_VERSION_ADJACENCY (1UL << 22)
#define PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS (1UL << 21) /* DRAW and DISPATCH */
#define PS4_WDDM_3D_CMD_VERSION_PREDICATE (1UL << 20)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR (1UL << 19)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_SRV (1UL << 18)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH (1UL << 17)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_PER_SAMPLE (1UL << 16)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_ALPHA_COVERAGE (1UL << 15)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_MASK_EXPORT (1UL << 14)
#define PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER (1UL << 13)
#define PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS (1UL << 12)
#define PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS (1UL << 11)
#define PS4_WDDM_3D_CMD_MSAA_DRAW_FLAGS (PS4_WDDM_3D_CMD_VERSION_MSAA_PER_SAMPLE | \
    PS4_WDDM_3D_CMD_VERSION_MSAA_ALPHA_COVERAGE | PS4_WDDM_3D_CMD_VERSION_MSAA_MASK_EXPORT | \
    PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER)
#define PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) \
    (((Cmd)->Op == PS4_3D_OP_DRAW || (Cmd)->Op == PS4_3D_OP_CLEAR_RTV) && \
     ((Cmd)->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR) != 0)
#define PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) \
    (((Cmd)->Op == PS4_3D_OP_DRAW || (Cmd)->Op == PS4_3D_OP_CLEAR_DSV) && \
     ((Cmd)->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH) != 0)
#define PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) \
    ((Cmd)->Op == PS4_3D_OP_CLEAR_RTV || (Cmd)->Op == PS4_3D_OP_CLEAR_DSV || \
     (Cmd)->Op == PS4_3D_OP_CLEAR_UAV || (Cmd)->Op == PS4_3D_OP_BLT_CONVERT || \
     (Cmd)->Op == PS4_3D_OP_BLT_VOLUME_SLICE || (Cmd)->Op == PS4_3D_OP_COPY_LINEAR || \
     (Cmd)->Op == PS4_3D_OP_COPY_2D || (Cmd)->Op == PS4_3D_OP_COPY_MSAA_RGBA8 || \
     (Cmd)->Op == PS4_3D_OP_RESOLVE_RGBA8)
#define PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) \
    ((Cmd)->Op == PS4_3D_OP_DRAW ? \
     (Cmd)->Version & ~(PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES | PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL | \
                        PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL | PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES | \
                        PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID | PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER | \
                        PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP | PS4_WDDM_3D_CMD_VERSION_BC_1D | \
                        PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS | PS4_WDDM_3D_CMD_VERSION_ADJACENCY | \
                        PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS | PS4_WDDM_3D_CMD_VERSION_PREDICATE | \
                        PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV | \
                        PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH | PS4_WDDM_3D_CMD_MSAA_DRAW_FLAGS | \
                        PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS | \
                        PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS) : \
     ((Cmd)->Op == PS4_3D_OP_DISPATCH ? \
      (Cmd)->Version & ~(PS4_WDDM_3D_CMD_VERSION_BC_1D | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS | \
                         PS4_WDDM_3D_CMD_VERSION_PREDICATE | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV | \
                         PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS) : \
      (PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) ? \
       (Cmd)->Version & ~(PS4_WDDM_3D_CMD_VERSION_PREDICATE | \
                          (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) ? PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR : 0UL) | \
                          (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) ? PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH : 0UL)) : \
       (Cmd)->Version)))

#define PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd) \
    (((Cmd)->Op == PS4_3D_OP_DRAW || (Cmd)->Op == PS4_3D_OP_DISPATCH) && \
     ((Cmd)->Version & PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS) != 0)
#define PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) \
    (((Cmd)->Op == PS4_3D_OP_DRAW || (Cmd)->Op == PS4_3D_OP_DISPATCH || \
      PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd)) && \
     ((Cmd)->Version & PS4_WDDM_3D_CMD_VERSION_PREDICATE) != 0)
#define PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd) \
    (PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) ? FIELD_OFFSET(PS4_WDDM_3D_CMD, ResourcePredicateAddress) : \
                                                  FIELD_OFFSET(PS4_WDDM_3D_CMD, PredicateAddress))
#define PS4_WDDM_3D_CMD_HAS_MRT(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_MRT || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_MRT || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT) && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
#define PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd) \
    (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS && (Cmd)->Op == PS4_3D_OP_DISPATCH)
#define PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd) \
    (((Cmd)->Version & ~(PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS | \
                         PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS)) == PS4_WDDM_3D_CMD_VERSION_VS_SRVS && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
#define PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GS_SO || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_SO) && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
/* What no record with stream output takes. Versions 15 and 20 take the state of every other draw;
 * versions 8 and 13 are plain point lists without rasterization. */
#define PS4_WDDM_3D_CMD_SO_EXCLUDED_FLAGS \
    (PS4_WDDM_3D_CMD_VERSION_PREDICATE | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV | \
     PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH | PS4_WDDM_3D_CMD_MSAA_DRAW_FLAGS)
#define PS4_WDDM_3D_CMD_POINT_SO_VERSION(Cmd) \
    ((Cmd)->Version & ~(PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS | PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS))
#define PS4_WDDM_3D_CMD_HAS_SO(Cmd) \
    ((PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && ((Cmd)->Version & PS4_WDDM_3D_CMD_SO_EXCLUDED_FLAGS) == 0) || \
     ((Cmd)->Op == PS4_3D_OP_DRAW && \
      (PS4_WDDM_3D_CMD_POINT_SO_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO || \
       PS4_WDDM_3D_CMD_POINT_SO_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)))
#define PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO) && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
#define PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd) \
    ((Cmd)->Op == PS4_3D_OP_COPY_2D && (Cmd)->CopyFormat != PS4_3D_FMT_UNKNOWN && \
     (Cmd)->CopyFormat == (Cmd)->RtvFormat && (Cmd)->CopyBpp != 0UL)
#define PS4_WDDM_3D_CMD_COPY_2D_RAW_DMA(Cmd) \
    (PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd) && (Cmd)->CopyHeight != 0UL && \
     (Cmd)->CopyHeight <= 128UL)
#define PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_POINT_GS || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT) && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
#define PS4_WDDM_3D_CMD_HAS_TESS(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_SO || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_MRT || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO) && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
#define PS4_WDDM_3D_CMD_TESS_TAKES_VOLUME_MIPS(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS || \
      PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_MRT) && \
     (Cmd)->Op == PS4_3D_OP_DRAW)
#define PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) \
    ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS && \
      ((Cmd)->Op == PS4_3D_OP_DRAW || (Cmd)->Op == PS4_3D_OP_DISPATCH)) || \
     (PS4_WDDM_3D_CMD_HAS_MRT(Cmd) && (Ps4WddmMrt(Cmd)->Flags & PS4_3D_MRT_VOLUME_MIPS) != 0) || \
     (PS4_WDDM_3D_CMD_TESS_TAKES_VOLUME_MIPS(Cmd) && \
      (Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_VOLUME_MIPS) != 0) || \
     (PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd) && ((Cmd)->CsCounters.Flags & PS4_3D_CS_COUNTER_VOLUME_MIPS) != 0))
#define PS4_WDDM_3D_CMD_VALID_VERSION(Cmd) \
    ((!((Cmd)->Version & PS4_WDDM_3D_CMD_MSAA_DRAW_FLAGS) || \
      ((Cmd)->Op == PS4_3D_OP_DRAW && \
       (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) || PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd)))) && \
     (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION || \
     PS4_WDDM_3D_CMD_HAS_MRT(Cmd) || PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd) || \
     PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) || PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd) || PS4_WDDM_3D_CMD_HAS_SO(Cmd) || \
     PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) || PS4_WDDM_3D_CMD_HAS_TESS(Cmd) || \
     PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd)))

#define PS4_3D_MAX_RTVS             8UL
#define PS4_3D_MAX_VBS              4UL
#define PS4_3D_MAX_WDDM_VBS         32UL
#define PS4_3D_EXTENDED_VBS         (PS4_3D_MAX_WDDM_VBS - PS4_3D_MAX_VBS)
#define PS4_3D_MAX_VS_CBS           14UL
#define PS4_3D_MAX_PS_CBS           14UL
#define PS4_3D_MAX_PS_SRVS          16UL
#define PS4_3D_MAX_VS_SRVS          16UL
#define PS4_3D_MAX_PS_SAMPLERS      16UL
#define PS4_3D_MAX_CS_UAVS          8UL
#define PS4_3D_SO_SLOTS             4UL
#define PS4_3D_PS_UAV_DIM_OFFSET    0x500UL /* Relative to PS s[0:1]; 8 x 16 B like the SRV dimensions. */
#define PS4_3D_PS_UAV_COUNTER_OFFSET 0x580UL /* The same; buffers of the hidden counters. */
#define PS4_3D_PS_UAV_TBL_OFFSET    0x600UL /* The same; 8 x 32 B. */
#define PS4_3D_MAX_INTERP_PARAMS    16UL
#define PS4_3D_MAX_WIDE_INTERP_PARAMS (2UL * PS4_3D_MAX_INTERP_PARAMS)
#define PS4_GFX7_POINT_GS_SHADER_ENGINES 2UL
/* D3D11 limit on maxvertexcount times output components. */
#define PS4_3D_GS_MAX_OUTPUT_DWORDS 1024UL
#define PS4_3D_GS_MAX_RING_DWORDS   4095UL /* All streams of one invocation. */

/* A GS record packs the vertex size of each output stream into one byte. */
static __inline ULONG
Ps4WddmGsStreamDwords(ULONG GsVertexDwords, ULONG Stream)
{
    return (GsVertexDwords >> (8UL * Stream)) & 0xFFUL;
}

static __inline ULONG
Ps4WddmGsRingDwords(ULONG GsVertexDwords)
{
    return Ps4WddmGsStreamDwords(GsVertexDwords, 0UL) + Ps4WddmGsStreamDwords(GsVertexDwords, 1UL) +
           Ps4WddmGsStreamDwords(GsVertexDwords, 2UL) + Ps4WddmGsStreamDwords(GsVertexDwords, 3UL);
}

static __inline int
Ps4WddmGeometryGsRingSizes(ULONG InputVertices, ULONG EsItemDwords,
                           ULONG GsVertexDwords, ULONG MaxVertices,
                           ULONG *EsGsBytes, ULONG *GsVsBytes, ULONG *TotalBytes)
{
    ULONG RingScale = PS4_GFX7_POINT_GS_SHADER_ENGINES * 32UL * 2UL * 64UL * sizeof(ULONG);
    ULONG GsItemDwords, Stream;

    if (InputVertices < 1UL || InputVertices > 6UL ||
        InputVertices == 5UL ||
        !EsItemDwords || EsItemDwords > 128UL || !GsVertexDwords ||
        !MaxVertices || MaxVertices > PS4_3D_GS_MAX_OUTPUT_DWORDS ||
        EsItemDwords > 0xFFFFFFFFUL / InputVertices)
        return 0;
    for (Stream = 0UL; Stream < 4UL; ++Stream)
        if (Ps4WddmGsStreamDwords(GsVertexDwords, Stream) > 128UL ||
            Ps4WddmGsStreamDwords(GsVertexDwords, Stream) * MaxVertices > PS4_3D_GS_MAX_OUTPUT_DWORDS)
            return 0;
    GsItemDwords = Ps4WddmGsRingDwords(GsVertexDwords) * MaxVertices;
    if (GsItemDwords > PS4_3D_GS_MAX_RING_DWORDS)
        return 0;
    EsItemDwords *= InputVertices;
    if (EsItemDwords > 0xFFFFFFFFUL / RingScale ||
        GsItemDwords > 0xFFFFFFFFUL / RingScale)
        return 0;
    *EsGsBytes = EsItemDwords * RingScale;
    *GsVsBytes = GsItemDwords * RingScale;
    if (*EsGsBytes > 0xFFFFFFFFUL - *GsVsBytes)
        return 0;
    *TotalBytes = *EsGsBytes + *GsVsBytes;
    return 1;
}

static __inline int
Ps4WddmPointGsRingSizes(ULONG EsItemDwords, ULONG GsVertexDwords, ULONG MaxVertices,
                        ULONG *EsGsBytes, ULONG *GsVsBytes, ULONG *TotalBytes)
{
    return Ps4WddmGeometryGsRingSizes(1UL, EsItemDwords, GsVertexDwords, MaxVertices,
                                      EsGsBytes, GsVsBytes, TotalBytes);
}

/* ============================================================================
 * Command Opcodes
 * ============================================================================ */

#define PS4_3D_OP_CLEAR_RTV         1UL
#define PS4_3D_OP_CLEAR_DSV         2UL
#define PS4_3D_OP_DRAW              3UL
#define PS4_3D_OP_COPY_2D           4UL
#define PS4_3D_OP_COPY_LINEAR       5UL
#define PS4_3D_OP_BLT_CONVERT       6UL
#define PS4_3D_OP_DISPATCH          7UL
#define PS4_3D_OP_CLEAR_UAV         8UL
#define PS4_3D_OP_COPY_FROM_BO      9UL
#define PS4_3D_OP_BO_CLEAR_RTV      10UL
#define PS4_3D_OP_BO_CLEAR_DSV      11UL
#define PS4_3D_OP_BO_PROG_DRAW      12UL
#define PS4_3D_OP_BO_COPY_2D        13UL
#define PS4_3D_OP_BLT_VOLUME_SLICE  14UL
#define PS4_3D_OP_TIMESTAMP         15UL /* Writes a raw GPU tick to aligned DstAddress. */
#define PS4_3D_OP_REDUCE_OCCLUSION  16UL /* CopyWidth records from SrcAddress to one predicate at DstAddress. */
#define PS4_3D_OP_RESOLVE_RGBA8     17UL /* CopyBpp is the source sample count; Dst is linear 1x. */
#define PS4_3D_OP_COPY_MSAA_RGBA8   18UL /* Full MSAA copy; supports depth formats with MSAA_DEPTH_COPY. */
#define PS4_3D_TIMESTAMP_BYTES      8UL

/* Packed (BoHandle, ByteOffset) encoding carried in PS4_WDDM_3D_CMD address
 * fields for PS4_3D_OP_BO_* commands submitted via D3DKMTRender.
 * SoftGpuPlatformRender validates every BO handle/offset and replaces all
 * address fields in the kernel DMA copy with real PS4 GPU MC addresses. */
#define PS4_3D_PACK_BO_ADDR(BoHandle, ByteOffset) \
    ((((ULONGLONG)(ULONG)(BoHandle)) << 32) | ((ULONGLONG)(ULONG)(ByteOffset)))
#define PS4_3D_UNPACK_BO_HANDLE(Packed) ((ULONG)((Packed) >> 32))
#define PS4_3D_UNPACK_BO_OFFSET(Packed) ((ULONG)((Packed) & 0xFFFFFFFFULL))

/* ============================================================================
 * Pixel / Depth / Index Format Codes
 * ============================================================================ */

typedef enum _PS4_3D_FORMAT
{
    PS4_3D_FMT_UNKNOWN          = 0,
    PS4_3D_FMT_B8G8R8A8_UNORM   = 1,
    PS4_3D_FMT_B8G8R8X8_UNORM   = 2,
    PS4_3D_FMT_R8G8B8A8_UNORM   = 3,
    PS4_3D_FMT_B8G8R8A8_SRGB    = 4,
    PS4_3D_FMT_R8G8B8A8_SRGB    = 5,
    PS4_3D_FMT_R8_UNORM         = 6,
    PS4_3D_FMT_A8_UNORM         = 7,
    PS4_3D_FMT_R8G8_UNORM       = 8,
    PS4_3D_FMT_R16G16_UNORM     = 9,
    PS4_3D_FMT_R16G16_FLOAT     = 10,
    PS4_3D_FMT_R16G16B16A16_FLOAT = 11,
    PS4_3D_FMT_R32_FLOAT        = 12,
    PS4_3D_FMT_R32G32_FLOAT     = 13,
    PS4_3D_FMT_R32G32B32A32_FLOAT = 14,
    PS4_3D_FMT_R16G16B16A16_UNORM = 15,
    PS4_3D_FMT_R10G10B10A2_UNORM  = 16,
    PS4_3D_FMT_D32_FLOAT        = 17,
    PS4_3D_FMT_D24_UNORM_S8_UINT = 18,
    PS4_3D_FMT_D16_UNORM        = 19,
    PS4_3D_FMT_R32_UINT         = 20,
    PS4_3D_FMT_R16_UNORM        = 21,
    PS4_3D_FMT_R16_FLOAT        = 22,
    PS4_3D_FMT_BC1_UNORM        = 23,
    PS4_3D_FMT_BC1_SRGB         = 24,
    PS4_3D_FMT_BC2_UNORM        = 25,
    PS4_3D_FMT_BC2_SRGB         = 26,
    PS4_3D_FMT_BC3_UNORM        = 27,
    PS4_3D_FMT_BC3_SRGB         = 28,
    PS4_3D_FMT_BC4_UNORM        = 29,
    PS4_3D_FMT_BC4_SNORM        = 30,
    PS4_3D_FMT_BC5_UNORM        = 31,
    PS4_3D_FMT_BC5_SNORM        = 32,
    PS4_3D_FMT_BC6H_UF16        = 33,
    PS4_3D_FMT_BC6H_SF16        = 34,
    PS4_3D_FMT_BC7_UNORM        = 35,
    PS4_3D_FMT_BC7_SRGB         = 36,
    PS4_3D_FMT_R8_SNORM         = 37,
    PS4_3D_FMT_R8G8_SNORM       = 38,
    PS4_3D_FMT_R8G8B8A8_SNORM   = 39,
    PS4_3D_FMT_R16_SNORM        = 40,
    PS4_3D_FMT_R16G16_SNORM     = 41,
    PS4_3D_FMT_R16G16B16A16_SNORM = 42,
    PS4_3D_FMT_R11G11B10_FLOAT  = 43,
    PS4_3D_FMT_B5G6R5_UNORM     = 44,
    PS4_3D_FMT_B5G5R5A1_UNORM   = 45,
    PS4_3D_FMT_R9G9B9E5_SHAREDEXP = 46,
    PS4_3D_FMT_R32_SINT         = 47,
    PS4_3D_FMT_R32G32_UINT      = 48,
    PS4_3D_FMT_R32G32_SINT      = 49,
    PS4_3D_FMT_R32G32B32A32_UINT = 50,
    PS4_3D_FMT_R32G32B32A32_SINT = 51,
    PS4_3D_FMT_R16_UINT         = 52,
    PS4_3D_FMT_R16_SINT         = 53,
    PS4_3D_FMT_R16G16_UINT      = 54,
    PS4_3D_FMT_R16G16_SINT      = 55,
    PS4_3D_FMT_R16G16B16A16_UINT = 56,
    PS4_3D_FMT_R16G16B16A16_SINT = 57,
    PS4_3D_FMT_R8_UINT          = 58,
    PS4_3D_FMT_R8_SINT          = 59,
    PS4_3D_FMT_R8G8_UINT        = 60,
    PS4_3D_FMT_R8G8_SINT        = 61,
    PS4_3D_FMT_R8G8B8A8_UINT    = 62,
    PS4_3D_FMT_R8G8B8A8_SINT    = 63,
    PS4_3D_FMT_R10G10B10A2_UINT = 64,
    PS4_3D_FMT_B8G8R8X8_SRGB    = 65, /* SRV only */
    PS4_3D_FMT_R32G32B32_FLOAT  = 66, /* SRV only; images need GfxTextureFormats */
    PS4_3D_FMT_R32G32B32_UINT   = 67,
    PS4_3D_FMT_R32G32B32_SINT   = 68,
    PS4_3D_FMT_D32_FLOAT_S8X24_UINT = 69, /* DSV only */
    PS4_3D_FMT_S8_UINT_IN_Y    = 70, /* Single-sample stencil plane SRV */
    PS4_3D_FMT_MSAA_D32S8_Z    = 71, /* MSAA SRV; allocation base, Z plane */
    PS4_3D_FMT_MSAA_D32S8_S    = 72, /* MSAA SRV; allocation base, S8 plane */
    PS4_3D_FMT_B4G4R4A4_UNORM  = 73,
    PS4_3D_FMT_B4G4R4A4_SRGB   = 74,
    PS4_3D_FMT_R8G8_B8G8_UNORM = 75, /* SRV only; 4 bytes hold 2 texels */
    PS4_3D_FMT_G8R8_G8B8_UNORM = 76
} PS4_3D_FORMAT;

static inline int
Ps4WddmDsvHasStencil(ULONG Format)
{
    return Format == PS4_3D_FMT_D24_UNORM_S8_UINT ||
           Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT;
}

/* The first byte of the stencil plane behind ZBytes of depth; 0 if it would overlap them. */
static inline ULONGLONG
Ps4WddmDsvStencilStart(ULONGLONG ZBytes, ULONG DsvStencilOffset)
{
    const ULONGLONG Start = (ZBytes + 255ULL) & ~255ULL;

    if (DsvStencilOffset == 0UL)
        return Start;
    return ((ULONGLONG)DsvStencilOffset << 8) < Start ? 0ULL : (ULONGLONG)DsvStencilOffset << 8;
}

static inline int
Ps4WddmIsBlockCompressedFormat(ULONG Format)
{
    return Format >= PS4_3D_FMT_BC1_UNORM && Format <= PS4_3D_FMT_BC7_SRGB;
}

static inline int
Ps4WddmIsNativeMip2dColorFormat(PS4_3D_FORMAT Format)
{
    return Format == PS4_3D_FMT_R8G8B8A8_UNORM ||
           Format == PS4_3D_FMT_B8G8R8A8_UNORM ||
           Format == PS4_3D_FMT_R8G8B8A8_SRGB ||
           Format == PS4_3D_FMT_B8G8R8A8_SRGB ||
           Format == PS4_3D_FMT_B8G8R8X8_UNORM ||
           Format == PS4_3D_FMT_B8G8R8X8_SRGB;
}

static inline int
Ps4WddmFormatIsSrgb(ULONG Format)
{
    return Format == PS4_3D_FMT_B8G8R8A8_SRGB ||
           Format == PS4_3D_FMT_R8G8B8A8_SRGB ||
           Format == PS4_3D_FMT_B8G8R8X8_SRGB ||
           Format == PS4_3D_FMT_BC1_SRGB ||
           Format == PS4_3D_FMT_BC2_SRGB ||
           Format == PS4_3D_FMT_BC3_SRGB ||
           Format == PS4_3D_FMT_BC7_SRGB ||
           Format == PS4_3D_FMT_B4G4R4A4_SRGB;
}

/* Blending needs FP16_ABGR exports for floats of up to 16 bits and normalized channels of up to
 * 10, as in ac_choose_spi_color_formats of Mesa. With 32_ABGR the sums are wrong. The normalized
 * 16-bit and all 32-bit channels are blended from 32_ABGR. The D3D driver blends
 * B8G8R8X8_UNORM as B8G8R8A8_UNORM. */
static inline int
Ps4WddmNeedsPackedBlendExport(PS4_3D_FORMAT Format)
{
    switch (Format)
    {
        case PS4_3D_FMT_B8G8R8A8_UNORM:
        case PS4_3D_FMT_R8G8B8A8_UNORM:
        case PS4_3D_FMT_B8G8R8A8_SRGB:
        case PS4_3D_FMT_R8G8B8A8_SRGB:
        case PS4_3D_FMT_R8G8B8A8_SNORM:
        case PS4_3D_FMT_R8G8_UNORM:
        case PS4_3D_FMT_R8G8_SNORM:
        case PS4_3D_FMT_R8_UNORM:
        case PS4_3D_FMT_R8_SNORM:
        case PS4_3D_FMT_A8_UNORM:
        case PS4_3D_FMT_R10G10B10A2_UNORM:
        case PS4_3D_FMT_B5G6R5_UNORM:
        case PS4_3D_FMT_B5G5R5A1_UNORM:
        case PS4_3D_FMT_B4G4R4A4_UNORM:
        case PS4_3D_FMT_B4G4R4A4_SRGB:
        case PS4_3D_FMT_R11G11B10_FLOAT:
        case PS4_3D_FMT_R16_FLOAT:
        case PS4_3D_FMT_R16G16_FLOAT:
        case PS4_3D_FMT_R16G16B16A16_FLOAT:
            return 1;
        default:
            return 0;
    }
}

/* ============================================================================
 * Primitive Topology (private P43D encoding)
 * ============================================================================ */

#define PS4_3D_TOPO_POINTLIST       1UL
#define PS4_3D_TOPO_LINELIST        2UL
#define PS4_3D_TOPO_LINESTRIP       3UL
#define PS4_3D_TOPO_TRILIST         4UL
#define PS4_3D_TOPO_TRISTRIP        5UL
#define PS4_3D_TOPO_LINELIST_ADJ    6UL
#define PS4_3D_TOPO_LINESTRIP_ADJ   7UL
#define PS4_3D_TOPO_TRILIST_ADJ     8UL
#define PS4_3D_TOPO_TRISTRIP_ADJ    9UL
#define PS4_3D_TOPO_PATCHLIST       11UL /* Version 18: the record has the control points. */

#define PS4_3D_TOPO_IS_ADJACENCY(t) ((t) >= PS4_3D_TOPO_LINELIST_ADJ && (t) <= PS4_3D_TOPO_TRISTRIP_ADJ)
#define PS4_3D_TOPO_IS_TRIANGLE(t)  ((t) == PS4_3D_TOPO_TRILIST || (t) == PS4_3D_TOPO_TRISTRIP || \
                                    (t) == PS4_3D_TOPO_TRILIST_ADJ || (t) == PS4_3D_TOPO_TRISTRIP_ADJ)

static __inline int
Ps4WddmGeometryGsTopologyValid(ULONG InputVertices, ULONG Topology)
{
    return (InputVertices == 1UL && Topology == PS4_3D_TOPO_POINTLIST) ||
           (InputVertices == 2UL &&
            (Topology == PS4_3D_TOPO_LINELIST || Topology == PS4_3D_TOPO_LINESTRIP)) ||
           (InputVertices == 3UL &&
            (Topology == PS4_3D_TOPO_TRILIST || Topology == PS4_3D_TOPO_TRISTRIP)) ||
           (InputVertices == 4UL &&
            (Topology == PS4_3D_TOPO_LINELIST_ADJ ||
             Topology == PS4_3D_TOPO_LINESTRIP_ADJ)) ||
           (InputVertices == 6UL &&
            (Topology == PS4_3D_TOPO_TRILIST_ADJ ||
             Topology == PS4_3D_TOPO_TRISTRIP_ADJ));
}

static __inline ULONG
Ps4WddmGeometryGsVersion(ULONG InputVertices)
{
    return InputVertices == 1UL ? PS4_WDDM_3D_CMD_VERSION_POINT_GS :
           ((InputVertices >= 2UL && InputVertices <= 4UL) ||
            InputVertices == 6UL) ?
               PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS : 0UL;
}

static __inline ULONG
Ps4WddmVsDistanceMasksForTopology(ULONG Mask, ULONG Topology)
{
    const ULONG Clip = Mask & 0xFFUL;
    const ULONG Cull = (Mask >> 8) & 0xFFUL;

    if (Topology != PS4_3D_TOPO_POINTLIST)
        return Mask;
    /* GFX7 point rasterization consumes user distances as cull planes only.
     * Do not leave the same physical slot enabled in both clip and cull paths. */
    return ((Cull | Clip) << 8) & 0xFF00UL;
}

/* ============================================================================
 * Blend / Depth / Stencil / Rasterizer / Sampler Encodings
 * ============================================================================ */

/* Blend factors (D3D11_BLEND numeric values) */
#define PS4_3D_BLEND_ZERO               1UL
#define PS4_3D_BLEND_ONE                2UL
#define PS4_3D_BLEND_SRC_COLOR          3UL
#define PS4_3D_BLEND_INV_SRC_COLOR      4UL
#define PS4_3D_BLEND_SRC_ALPHA          5UL
#define PS4_3D_BLEND_INV_SRC_ALPHA      6UL
#define PS4_3D_BLEND_DEST_ALPHA         7UL
#define PS4_3D_BLEND_INV_DEST_ALPHA     8UL
#define PS4_3D_BLEND_DEST_COLOR         9UL
#define PS4_3D_BLEND_INV_DEST_COLOR     10UL
#define PS4_3D_BLEND_SRC_ALPHA_SAT      11UL
#define PS4_3D_BLEND_BLEND_FACTOR       14UL
#define PS4_3D_BLEND_INV_BLEND_FACTOR   15UL
#define PS4_3D_BLEND_SRC1_COLOR         16UL
#define PS4_3D_BLEND_INV_SRC1_COLOR     17UL
#define PS4_3D_BLEND_SRC1_ALPHA         18UL
#define PS4_3D_BLEND_INV_SRC1_ALPHA     19UL
/* Extra factors used by OpenGL; D3D11 has no distinct constant-alpha enum. */
#define PS4_3D_BLEND_CONSTANT_ALPHA     20UL
#define PS4_3D_BLEND_INV_CONSTANT_ALPHA 21UL

static inline int
Ps4WddmIsSrc1BlendFactor(ULONG Factor)
{
    return Factor >= PS4_3D_BLEND_SRC1_COLOR && Factor <= PS4_3D_BLEND_INV_SRC1_ALPHA;
}

/* Blend ops (D3D11_BLEND_OP numeric values 1..5) */
#define PS4_3D_BLEND_OP_ADD             1UL
#define PS4_3D_BLEND_OP_SUBTRACT        2UL
#define PS4_3D_BLEND_OP_REV_SUBTRACT    3UL
#define PS4_3D_BLEND_OP_MIN             4UL
#define PS4_3D_BLEND_OP_MAX             5UL

/* Comparison functions (D3D11_COMPARISON_FUNC numeric values 1..8) */
#define PS4_3D_CMP_NEVER                1UL
#define PS4_3D_CMP_LESS                 2UL
#define PS4_3D_CMP_EQUAL                3UL
#define PS4_3D_CMP_LESS_EQUAL           4UL
#define PS4_3D_CMP_GREATER              5UL
#define PS4_3D_CMP_NOT_EQUAL            6UL
#define PS4_3D_CMP_GREATER_EQUAL        7UL
#define PS4_3D_CMP_ALWAYS               8UL

/* Stencil ops (D3D11_STENCIL_OP numeric values 1..8) */
#define PS4_3D_STENCIL_OP_KEEP          1UL
#define PS4_3D_STENCIL_OP_ZERO          2UL
#define PS4_3D_STENCIL_OP_REPLACE       3UL
#define PS4_3D_STENCIL_OP_INCR_SAT      4UL
#define PS4_3D_STENCIL_OP_DECR_SAT      5UL
#define PS4_3D_STENCIL_OP_INVERT        6UL
#define PS4_3D_STENCIL_OP_INCR          7UL
#define PS4_3D_STENCIL_OP_DECR          8UL

/* Cull modes (D3D11_CULL_MODE 1..3) */
#define PS4_3D_CULL_NONE                1UL
#define PS4_3D_CULL_FRONT               2UL
#define PS4_3D_CULL_BACK                3UL

/* Sampler addressing modes (D3D11_TEXTURE_ADDRESS_MODE 1..5) */
#define PS4_3D_ADDR_WRAP                1UL
#define PS4_3D_ADDR_MIRROR              2UL
#define PS4_3D_ADDR_CLAMP               3UL
#define PS4_3D_ADDR_BORDER              4UL
#define PS4_3D_ADDR_MIRROR_ONCE         5UL

/* Draw command flags */
#define PS4_3D_DRAW_INDEXED             (1UL << 0)
#define PS4_3D_DRAW_INDEX_32BIT         (1UL << 1)
#define PS4_3D_DRAW_SCISSOR_ENABLE      (1UL << 2)
#define PS4_3D_DRAW_FRONT_CCW           (1UL << 3)
#define PS4_3D_DRAW_WIREFRAME           (1UL << 4)
#define PS4_3D_DRAW_BLEND_ENABLE        (1UL << 5)
#define PS4_3D_DRAW_DEPTH_ENABLE        (1UL << 6)
#define PS4_3D_DRAW_DEPTH_WRITE         (1UL << 7)
#define PS4_3D_DRAW_STENCIL_ENABLE      (1UL << 8)
#define PS4_3D_DRAW_PS_KILL_ENABLE      (1UL << 9)
#define PS4_3D_DRAW_DEPTH_CLIP_DISABLE  (1UL << 10)
#define PS4_3D_DRAW_VS_INSTANCED        (1UL << 11)
#define PS4_3D_DRAW_PS_DEPTH_EXPORT     (1UL << 12)
#define PS4_3D_DRAW_INDIRECT            (1UL << 13)
#define PS4_3D_DRAW_Y_UP                (1UL << 14)
#define PS4_3D_DRAW_GL_CLIP_Z           (1UL << 15)
#define PS4_3D_DRAW_OCCLUSION           (1UL << 16) /* DstAddress is a query result */
#define PS4_3D_DRAW_DUAL_SOURCE_BLEND   (1UL << 17) /* PS exports both sources for RTV0 */
#define PS4_3D_DRAW_PROVOKING_LAST      (1UL << 18) /* default is first for existing D3D callers */
#define PS4_3D_DRAW_SO_STATS            (1UL << 19) /* v15: DstAddress is a PS4_3D_SO_STATS_RESULT */
#define PS4_3D_DRAW_HTILE               (1UL << 20) /* DRAW and CLEAR_DSV: see Ps4WddmHtileLayout */
#define PS4_3D_DRAW_HTILE_RESET         (1UL << 21) /* CLEAR_DSV with HTILE: forget all depth ranges first */

/* CIK EVENT_WRITE(ZPASS_DONE) stores one 64-bit counter per render backend,
 * at 16-byte intervals. Begin and end use addresses eight bytes apart. */
#define PS4_3D_OCCLUSION_MAX_RBS        16UL
#define PS4_3D_OCCLUSION_VALID          (1ULL << 63)

typedef struct _PS4_3D_OCCLUSION_RESULT
{
    ULONGLONG Counters[PS4_3D_OCCLUSION_MAX_RBS][2];
} PS4_3D_OCCLUSION_RESULT;

#define PS4_3D_OCCLUSION_REDUCE_MAX_RECORDS 16UL
#define PS4_3D_OCCLUSION_REDUCE_ACCUMULATE  1UL /* CopyHeight: fold an earlier result at DstAddress. */

typedef struct _PS4_3D_OCCLUSION_PREDICATE
{
    ULONG Result;        /* 0 = occluded, 1 = visible, MAXULONG = invalid. */
    ULONG WhenVisible;   /* GPU boolean 0 or 1. */
    ULONG WhenOccluded;  /* GPU boolean 0 or 1; both flags zero on invalid input. */
} PS4_3D_OCCLUSION_PREDICATE;

static __inline BOOLEAN
Ps4WddmOcclusionReduceSpans(ULONG Count, ULONGLONG *SourceBytes, ULONGLONG *TargetBytes)
{
    if (Count > PS4_3D_OCCLUSION_REDUCE_MAX_RECORDS)
        return FALSE;
    *SourceBytes = (ULONGLONG)Count * sizeof(PS4_3D_OCCLUSION_RESULT);
    *TargetBytes = sizeof(PS4_3D_OCCLUSION_PREDICATE);
    return TRUE;
}

static __inline BOOLEAN
Ps4WddmOcclusionReduceAddressesValid(ULONG Count, ULONGLONG Src, ULONGLONG Dst)
{
    ULONGLONG SrcBytes, DstBytes;
    if (!Ps4WddmOcclusionReduceSpans(Count, &SrcBytes, &DstBytes) ||
        !Dst || (Dst & 3ULL) || Dst > (1ULL << 48) - DstBytes)
        return FALSE;
    if (!Count)
        return Src == 0ULL;
    return Src && !(Src & 7ULL) && Src <= (1ULL << 48) - SrcBytes &&
           (Src + SrcBytes <= Dst || Dst + DstBytes <= Src);
}

/* GFX7 SAMPLE_PIPELINESTAT snapshot order. */
typedef struct _PS4_3D_PIPELINE_SNAPSHOT
{
    ULONGLONG PsInvocations;
    ULONGLONG ClipPrimitives;
    ULONGLONG ClipInvocations;
    ULONGLONG VsInvocations;
    ULONGLONG GsInvocations;
    ULONGLONG GsPrimitives;
    ULONGLONG IaPrimitives;
    ULONGLONG IaVertices;
    ULONGLONG HsInvocations;
    ULONGLONG DsInvocations;
    ULONGLONG CsInvocations;
} PS4_3D_PIPELINE_SNAPSHOT;

typedef struct _PS4_3D_PIPELINE_RESULT
{
    PS4_3D_PIPELINE_SNAPSHOT Before;
    PS4_3D_PIPELINE_SNAPSHOT After;
} PS4_3D_PIPELINE_RESULT;

/* Primitive counters that the VGT writes before and after a stream-output draw.
 * Streams without an enabled buffer keep the contents of the result. Mesa's
 * si_query.c and radv_query.c both read the needed count first; their comments
 * list the two fields in the opposite order. */
#define PS4_3D_SO_STATS_VALID           (1ULL << 63)

typedef struct _PS4_3D_SO_STATS_RESULT
{
    ULONGLONG Counters[2][4][2]; /* [before, after][stream][needed, written] */
} PS4_3D_SO_STATS_RESULT;

/* FALSE if the GPU did not write all four counters of a stream in a cleared result. */
static __inline int
Ps4WddmSoStatsCounts(const PS4_3D_SO_STATS_RESULT *Result, ULONG Stream,
                     ULONGLONG *Written, ULONGLONG *Needed)
{
    const ULONGLONG *Before = Result->Counters[0][Stream];
    const ULONGLONG *After = Result->Counters[1][Stream];

    if ((Before[0] & Before[1] & After[0] & After[1] & PS4_3D_SO_STATS_VALID) == 0ULL)
        return 0;
    *Needed = (After[0] - Before[0]) & (PS4_3D_SO_STATS_VALID - 1ULL);
    *Written = (After[1] - Before[1]) & (PS4_3D_SO_STATS_VALID - 1ULL);
    return 1;
}

/* Dispatch command flags */
#define PS4_3D_DISPATCH_INDIRECT        (1UL << 0)

/* Clear DSV flags */
#define PS4_3D_CLEAR_DEPTH              (1UL << 0)
#define PS4_3D_CLEAR_STENCIL            (1UL << 1)

/* Sampler flags */
#define PS4_3D_SAMP_FILTER_LINEAR_MIN   (1UL << 0)
#define PS4_3D_SAMP_FILTER_LINEAR_MAG   (1UL << 1)
#define PS4_3D_SAMP_FILTER_LINEAR_MIP   (1UL << 2)
#define PS4_3D_SAMP_COMPARISON          (1UL << 3)
#define PS4_3D_SAMP_ANISO_SHIFT         4U
#define PS4_3D_SAMP_ANISO_MASK          (0xFUL << PS4_3D_SAMP_ANISO_SHIFT) /* MaxAnisotropy minus one */

/* ============================================================================
 * Frozen GCN 1.1 (GFX7 / Sea Islands / Bonaire / Liverpool / Gladius) Shader ABI
 *
 * Both the UMD shader compiler (dll/directx/ps4d3d11/dxbc_gcn.c) and the KMD
 * PM4 emitter (drivers/directx/ps4gpu/ps4_gfx3d.c) MUST obey this exact layout.
 *
 * --- Vertex Shader (VS) ---
 *   PGM_RSRC2_VS.USER_SGPR = 16 (bits [5:1] = 16 => 0x00000020)
 *   VGPR inputs:
 *     v0 = VertexID (VGT_INDX_OFFSET = 0; VS adds BaseVertex/StartVertex from s10 for VB fetches)
 *     v3 = InstanceID (when PS4_3D_DRAW_VS_INSTANCED set, VGPR_COMP_CNT = 3)
 *   USER_DATA SGPRs (s[0..15]):
 *     s[0:1]   = 64-bit GPU MC pointer to VS Resource Descriptor Table (256B aligned):
 *                  +0x000: CB0..CB3  (4 x 16B = 64B V# descriptors)
 *                  +0x040: VB0..VB3  (4 x 16B = 64B raw byte V# descriptors)
 *                  +0x080: VS Meta   (4 x 4B: StartVertex, StartInstance, VbStride[0], VbStride[1])
 *                  +0x090: VS Meta2  (4 x 4B: VbStride[2], VbStride[3], 0, 0)
 *     s[2:5]   = Direct inline CB0 (b0) V# descriptor (16B)
 *     s[6:9]   = Direct inline VB0 V# descriptor (16B)
 *     s[10]    = BaseVertex / StartVertexLocation
 *     s[11]    = StartInstanceLocation
 *     s[12:15] = VbStride[0..3] in bytes
 *   Outputs:
 *     exp pos0 (4COMP) + exp param0..param(VsParamCount-1), DONE=1 on last export.
 *
 * --- Pixel Shader (PS) ---
 *   PGM_RSRC2_PS.USER_SGPR = 16 (bits [5:1] = 16 => 0x00000020)
 *   SPI system SGPR immediately after user SGPRs:
 *     s[16]    = SPI prim_mask -> PS executes `s_mov_b32 m0, s16` before v_interp!
 *   USER_DATA SGPRs (s[0..15]):
 *     s[0:1]   = 64-bit GPU MC pointer to PS Resource Descriptor Table (256B aligned):
 *                  +0x000: CB0..CB3      (4 x 16B =  64B V# descriptors)
 *                  +0x040: SRV0..SRV7    (8 x 32B = 256B T# 8-DWORD descriptors)
 *                  +0x140: SAMP0..SAMP3  (4 x 16B =  64B S# 4-DWORD descriptors)
 *                  +0x180: SRV_DIM[0..7] (8 x 16B = 128B: Width, Height, DepthOrArray, Mips)
 *     s[2:5]   = Direct inline CB0 (b0) V# descriptor (16B)
 *     s[6:13]  = Direct inline SRV0 (t0) T# descriptor (32B)
 *     s[14]    = RTV Width
 *     s[15]    = RTV Height
 *   VGPR inputs (exact CIK SPI_PS_INPUT_ENA hardware packing order):
 *     bit 1  (0x0002) PERSP_CENTER_ENA:   v0 = I, v1 = J (always enabled!)
 *     bit 5  (0x0020) LINEAR_CENTER_ENA:  optional linear barycentrics
 *     bit 8  (0x0100) POS_X_FLOAT_ENA:    SV_Position.x (pixel center x+0.5)
 *     bit 9  (0x0200) POS_Y_FLOAT_ENA:    SV_Position.y (pixel center y+0.5)
 *     bit 10 (0x0400) POS_Z_FLOAT_ENA:    SV_Position.z
 *     bit 11 (0x0800) POS_W_FLOAT_ENA:    1 / SV_Position.w
 *     bit 12 (0x1000) FRONT_FACE_ENA:     SV_IsFrontFace
 *   Outputs:
 *     exp mrt0, vR, vG, vB, vA done vm (SPI_SHADER_32_ABGR, CB_SHADER_MASK=0xF)
 * ============================================================================ */

#define PS4_3D_VS_USER_SGPRS            16UL
#define PS4_3D_PS_USER_SGPRS            16UL
#define PS4_3D_PS_PRIM_MASK_SGPR        16UL

/* Offsets inside VS Resource Descriptor Table (pointed to by VS s[0:1]) */
#define PS4_3D_VS_TBL_CB_OFFSET         0x000UL /* 4 x 16B = 0x40 */
#define PS4_3D_VS_TBL_VB_OFFSET         0x040UL /* 4 x 16B = 0x40 */
#define PS4_3D_VS_TBL_META_OFFSET       0x080UL /* 2 x 16B = 0x20 */
#define PS4_3D_VS_SO_DESC_OFFSET        0x0A0UL
#define PS4_3D_VS_TBL_CB_EXT_OFFSET     0x0B0UL /* CB4..CB13; 0xA0 remains reserved for SO probe. */
#define PS4_3D_VS_TBL_SAMP_OFFSET       0x150UL /* VS SAMP0..SAMP15 */
#define PS4_3D_VS_TBL_SIZE              0x250UL
#define PS4_3D_VS_SO_SLOTS_DESC_OFFSET  0x250UL /* v13/v15: 4 x 16B behind the table. */
#define PS4_3D_VS_TBL_VB_EXT_OFFSET     0x1700UL /* VB4..VB31 after the volume table */
#define PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET 0x18C0UL /* Stride4..Stride31 */

/* Offsets inside PS Resource Descriptor Table (pointed to by PS s[0:1]).
 * In the graphics draw slot this table follows the VS table at VS s[0:1] + PS4_3D_VS_TBL_SIZE. */
#define PS4_3D_PS_TBL_CB_OFFSET         0x000UL /* 4 x 16B = 0x40 */
#define PS4_3D_PS_TBL_SRV_OFFSET        0x040UL /* 8 x 32B = 0x100 */
#define PS4_3D_PS_TBL_SAMP_OFFSET       0x140UL /* 4 x 16B = 0x40 */
#define PS4_3D_PS_TBL_DIM_OFFSET        0x180UL /* 8 x 16B = 0x80 */
#define PS4_3D_PS_TBL_CB_EXT_OFFSET     0x200UL /* CB4..CB13 */
#define PS4_3D_PS_TBL_SAMP_EXT_OFFSET   0x2A0UL /* SAMP4..SAMP15 */
#define PS4_3D_PS_TBL_SRV_EXT_OFFSET    0x360UL /* SRV8..SRV15 */
#define PS4_3D_PS_TBL_DIM_EXT_OFFSET    0x460UL /* SRV_DIM8..SRV_DIM15 */
#define PS4_3D_PS_TBL_SIZE              0x4E0UL

/* --- Compute Shader (CS 5.0) ---
 *   COMPUTE_PGM_RSRC2.USER_SGPR = 16 (bits [5:1] = 16 => 0x00000020)
 *   COMPUTE_PGM_RSRC2.TGID_X/Y/Z_EN = bits 7..9 => s16=TGID.x, s17=TGID.y, s18=TGID.z
 *   COMPUTE_PGM_RSRC2.TIDIG_COMP_CNT = 2 (bits [12:11]) => v0=GTid.x, v1=GTid.y, v2=GTid.z
 *   USER_DATA SGPRs (s[0..15]):
 *     s[0:1]   = 64-bit GPU MC pointer to CS Resource Descriptor Table (1024B):
 *                  +0x000 (DW 0x00): CB0..CB3       (4 x 16B =  64B V#)
 *                  +0x040 (DW 0x10): SRV0..SRV7     (8 x 32B = 256B T#/V#)
 *                  +0x140 (DW 0x50): SAMP0..SAMP3   (4 x 16B =  64B S#)
 *                  +0x180 (DW 0x60): SRV_DIM[0..7]  (8 x 16B = 128B)
 *                  +0x200 (DW 0x80): UAV0..UAV7     (8 x 32B = 256B T#/V#)
 *                  +0x300 (DW 0xC0): UAV_DIM[0..7]  (8 x 16B = 128B: Width, Height, DepthOrArray, StrideOrMips)
 *     s[2:5]   = Direct inline CB0 V# (16B)
 *     s[6:9]   = Direct inline UAV0 V# (16B)
 *     s[10:12] = ThreadGroupSize[0..2] (numthreads X, Y, Z)
 *     s[13:15] = DispatchGroups[0..2]  (direct dispatch group counts; 0 for indirect)
 */
#define PS4_3D_CS_USER_SGPRS            16UL
#define PS4_3D_CS_TGID_X_SGPR           16UL
#define PS4_3D_CS_TGID_Y_SGPR           17UL
#define PS4_3D_CS_TGID_Z_SGPR           18UL

#define PS4_3D_CS_TBL_CB_OFFSET         0x000UL /* 4 x 16B = 0x40 */
#define PS4_3D_CS_TBL_SRV_OFFSET        0x040UL /* 8 x 32B = 0x100 */
#define PS4_3D_CS_TBL_SAMP_OFFSET       0x140UL /* 4 x 16B = 0x40 */
#define PS4_3D_CS_TBL_SRV_DIM_OFFSET    0x180UL /* 8 x 16B = 0x80 */
#define PS4_3D_CS_TBL_UAV_OFFSET        0x200UL /* 8 x 32B = 0x100 */
#define PS4_3D_CS_TBL_UAV_DIM_OFFSET    0x300UL /* 8 x 16B = 0x80 */
#define PS4_3D_CS_TBL_COUNTER_OFFSET    0x380UL /* 8 x 16B = 0x80 */
#define PS4_3D_CS_TBL_CB_EXT_OFFSET     0x400UL /* CB4..CB13 */
#define PS4_3D_CS_TBL_SAMP_EXT_OFFSET   0x4A0UL /* SAMP4..SAMP15 */
#define PS4_3D_CS_TBL_SRV_EXT_OFFSET    0x560UL /* SRV8..SRV15 */
#define PS4_3D_CS_TBL_DIM_EXT_OFFSET    0x660UL /* SRV_DIM8..SRV_DIM15 */
#define PS4_3D_CS_TBL_SIZE              0x6E0UL

/* Version 4 adds one single-level image descriptor per Texture3D view mip. */
#define PS4_3D_MAX_VOLUME_SRVS          8UL
#define PS4_3D_PS_TBL_VOLUME_OFFSET     0x800UL
#define PS4_3D_CS_TBL_VOLUME_OFFSET     0xB00UL
#define PS4_3D_VOLUME_MAX_MIPS         12UL /* 2048 down to 1 */
#define PS4_3D_VOLUME_MIP_SIZE          32UL
#define PS4_3D_VOLUME_SRV_SIZE          (PS4_3D_VOLUME_MAX_MIPS * PS4_3D_VOLUME_MIP_SIZE)
#define PS4_3D_VOLUME_TABLE_SIZE        (PS4_3D_MAX_VOLUME_SRVS * PS4_3D_VOLUME_SRV_SIZE)

/* SPI_PS_INPUT_ENA / SPI_PS_INPUT_ADDR bits */
#define PS4_3D_PS_IN_PERSP_CENTER       (1UL << 1)
#define PS4_3D_PS_IN_LINEAR_CENTER      (1UL << 5)
#define PS4_3D_PS_IN_POS_X              (1UL << 8)
#define PS4_3D_PS_IN_POS_Y              (1UL << 9)
#define PS4_3D_PS_IN_POS_Z              (1UL << 10)
#define PS4_3D_PS_IN_POS_W              (1UL << 11)
#define PS4_3D_PS_IN_FRONT_FACE         (1UL << 12)

/* SPI_PS_INPUT_CNTL_n flags */
#define PS4_3D_PS_CNTL_OFFSET_MASK      0x0000001FUL
#define PS4_3D_PS_CNTL_DEFAULT_VAL(v)   (((ULONG)(v) & 0x3UL) << 8)
#define PS4_3D_PS_CNTL_FLAT_SHADE       (1UL << 10)

#define PS4_3D_PS_EXPORT_FP16_ABGR       0x46503136UL

/* ============================================================================
 * Descriptor Sub-Structures (8-byte aligned for WDDM patch offsets)
 * ============================================================================ */

typedef struct _PS4_3D_BUFFER_BINDING
{
    ULONGLONG   Address;        /* Patched slab phys addr (0 = unbound) */
    ULONG       ByteSize;       /* Valid byte range */
    ULONG       Stride;         /* Stride in bytes (for VBs; 0 for CBs) */
} PS4_3D_BUFFER_BINDING;

typedef struct _PS4_3D_SRV_BINDING
{
    ULONGLONG   Address;        /* Patched slab phys addr (0 = unbound) */
    ULONG       Format;         /* PS4_3D_FORMAT */
    ULONG       Width;          /* Texels (resource mip 0 for native mip2D; elements for Buffer) */
    ULONG       Height;         /* Texels (resource mip 0 for native mip2D) */
    ULONG       PitchBytes;     /* Row pitch in bytes (stride for Buffer) */
    ULONG       ByteSize;       /* Total valid byte size across all slices */
    ULONG       Flags;          /* PS4_3D_SRV_FLAG_* */
    ULONG       DepthOrArray;   /* 3D depth or array slices (>=1; 6*NumCubes for Cube) */
    ULONG       MipLevels;      /* View mip count (>=1) for RESINFO */
} PS4_3D_SRV_BINDING;

/* Relative to VS s[0:1] and used only by version 7. */
#define PS4_3D_VS_SRV_TABLE_OFFSET  0xB00UL
#define PS4_3D_VS_SRV_DIM_OFFSET    (PS4_3D_MAX_VS_SRVS * 32UL)
#define PS4_3D_VS_SRV_TABLE_BYTES   (PS4_3D_VS_SRV_DIM_OFFSET + PS4_3D_MAX_VS_SRVS * 16UL)

#define PS4_3D_SRV_FLAG_BUFFER          (1UL << 0)
#define PS4_3D_SRV_FLAG_DEPTH_1D_TILED  (1UL << 1)
#define PS4_3D_SRV_FLAG_DIM_SHIFT       2UL
#define PS4_3D_SRV_FLAG_DIM_MASK        (0x7UL << PS4_3D_SRV_FLAG_DIM_SHIFT)
#define PS4_3D_SRV_FLAG_TYPED_BUFFER    (1UL << 5)
#define PS4_3D_SRV_FLAG_LUMINANCE       (1UL << 6)
#define PS4_3D_SRV_FLAG_NATIVE_MIP2D    (1UL << 7)
#define PS4_3D_SRV_MIP2D_FIRST_SHIFT    8UL
#define PS4_3D_SRV_MIP2D_FIRST_MASK     (0xFUL << PS4_3D_SRV_MIP2D_FIRST_SHIFT)
#define PS4_3D_SRV_FLAG_BC_1D          (1UL << 12)
#define PS4_3D_SRV_MIP2D_FIRST(f)       (((f) & PS4_3D_SRV_MIP2D_FIRST_MASK) >> PS4_3D_SRV_MIP2D_FIRST_SHIFT)

/* Texture shader metadata: view-relative unsigned 4.8 LOD or empty view.
 * Miniport copies it into the unused GFX7 image descriptor word 7. */
#define PS4_3D_SRV_MIP2D_MINLOD_SHIFT   13UL
#define PS4_3D_SRV_MIP2D_MINLOD_EMPTY   0x1000UL
#define PS4_3D_SRV_MIP2D_MINLOD_MASK    (0x1FFFUL << PS4_3D_SRV_MIP2D_MINLOD_SHIFT)
#define PS4_3D_SRV_MIP2D_MINLOD(f)      (((f) & PS4_3D_SRV_MIP2D_MINLOD_MASK) >> PS4_3D_SRV_MIP2D_MINLOD_SHIFT)
#define PS4_3D_SRV_MSAA_SHIFT          26UL
#define PS4_3D_SRV_MSAA_MASK           (3UL << PS4_3D_SRV_MSAA_SHIFT)
#define PS4_3D_SRV_MSAA_CENTER         (1UL << 28)
#define PS4_3D_PS_UAV_FLAG_STRUCTURED  (1UL << 29) /* Pixel UAV entries only */
#define PS4_3D_SRV_MSAA_ARRAY          (1UL << 30) /* Address = first reservation; ByteSize = whole view. */
#define PS4_3D_SRV_FLAG_PADDED_ROWS    (1UL << 29) /* Image: slices are a power of two rows apart. */
#define PS4_3D_SRV_MSAA_LOG(f)         (((f) & PS4_3D_SRV_MSAA_MASK) >> PS4_3D_SRV_MSAA_SHIFT)

/*
 * An image SRV over the native mip chain of Ps4Gfx7MipLayout, for every color or BC
 * format and dimension; view mips and slices need no layout of their own. Address,
 * Width and Height describe level 0 of the resource. PS4_3D_SRV_MIP2D_FIRST is the first
 * level of the view, and MipLevels, one or more, its level count. DepthOrArray counts the
 * slices of the view, or for a volume those of level 0. PitchBytes holds
 * PS4_3D_SRV_NATIVE_SLICES instead of a pitch, and ByteSize the end of the last level.
 * PS4_3D_SRV_FLAG_DEPTH_1D_TILED selects the layout of a depth or stencil plane.
 */
#define PS4_3D_SRV_FLAG_NATIVE_MIPS    (1UL << 31)
#define PS4_3D_SRV_NATIVE_SLICES(First, ResourceLayers) ((First) | ((ResourceLayers) << 16))
#define PS4_3D_SRV_NATIVE_FIRST_SLICE(PitchBytes)       ((PitchBytes) & 0xFFFFUL)
#define PS4_3D_SRV_NATIVE_LAYERS(PitchBytes)            ((PitchBytes) >> 16)

#define PS4_3D_SRV_DIM_2D               0UL
#define PS4_3D_SRV_DIM_1D               1UL
#define PS4_3D_SRV_DIM_1D_ARRAY         2UL
#define PS4_3D_SRV_DIM_2D_ARRAY         3UL
#define PS4_3D_SRV_DIM_3D               4UL
#define PS4_3D_SRV_DIM_CUBE             5UL

#define PS4_3D_SRV_FLAG_SET_DIM(d)      (((ULONG)(d) & 0x7UL) << PS4_3D_SRV_FLAG_DIM_SHIFT)
#define PS4_3D_SRV_FLAG_GET_DIM(f)      (((ULONG)(f) & PS4_3D_SRV_FLAG_DIM_MASK) >> PS4_3D_SRV_FLAG_DIM_SHIFT)

/* The flags of a pixel UAV slot that the shader declares as a texture and that has no view.
 * Its image descriptor needs a type, while that of a buffer without a view must be zero. */
#define PS4_3D_PS_UAV_NULL_IMAGE        PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_1D)

static __inline BOOLEAN
Ps4WddmResourceMinLodSingleMip(const PS4_3D_SRV_BINDING *Srv)
{
    ULONG Flags = Srv->Flags & ~PS4_3D_SRV_MIP2D_MINLOD_MASK;
    ULONG Dim = PS4_3D_SRV_FLAG_GET_DIM(Flags);
    BOOLEAN Is2dView = (Dim == PS4_3D_SRV_DIM_2D && Srv->DepthOrArray == 1UL) ||
                       (Dim == PS4_3D_SRV_DIM_2D_ARRAY && Srv->DepthOrArray != 0UL);

    if ((Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
        Flags &= ~(PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_MIP2D_FIRST_MASK);
    if (Srv->MipLevels != 1UL)
        return FALSE;
    if (Srv->Format == PS4_3D_FMT_R32_FLOAT || Srv->Format == PS4_3D_FMT_R16_UNORM)
    {
        if ((Flags & ~(PS4_3D_SRV_FLAG_DIM_MASK | PS4_3D_SRV_FLAG_DEPTH_1D_TILED)) != 0UL)
            return FALSE;
        return Is2dView;
    }
    if ((Flags & ~PS4_3D_SRV_FLAG_DIM_MASK) != 0UL)
        return FALSE;
    if (Ps4WddmIsBlockCompressedFormat(Srv->Format) && Dim == PS4_3D_SRV_DIM_CUBE)
        return (Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL;
    if (Ps4WddmIsBlockCompressedFormat(Srv->Format) ||
        (Srv->Format >= PS4_3D_FMT_R8_UNORM && Srv->Format <= PS4_3D_FMT_R10G10B10A2_UNORM) ||
        Srv->Format == PS4_3D_FMT_R16_FLOAT ||
        (Srv->Format >= PS4_3D_FMT_R8_SNORM && Srv->Format <= PS4_3D_FMT_R9G9B9E5_SHAREDEXP) ||
        Srv->Format == PS4_3D_FMT_R32_UINT ||
        (Srv->Format >= PS4_3D_FMT_R32_SINT && Srv->Format <= PS4_3D_FMT_R10G10B10A2_UINT))
        return Is2dView;
    if (!Ps4WddmIsNativeMip2dColorFormat((PS4_3D_FORMAT)Srv->Format))
        return FALSE;

    switch (Dim)
    {
        case PS4_3D_SRV_DIM_1D:       return Srv->Height == 1UL && Srv->DepthOrArray == 1UL;
        case PS4_3D_SRV_DIM_2D:       return Srv->DepthOrArray == 1UL;
        case PS4_3D_SRV_DIM_1D_ARRAY: return Srv->Height == 1UL && Srv->DepthOrArray != 0UL;
        case PS4_3D_SRV_DIM_2D_ARRAY: return Srv->DepthOrArray != 0UL;
        case PS4_3D_SRV_DIM_3D:       return Srv->DepthOrArray != 0UL && Srv->DepthOrArray <= 2048UL;
        case PS4_3D_SRV_DIM_CUBE:     return Srv->Width == Srv->Height &&
                                             Srv->DepthOrArray != 0UL &&
                                             Srv->DepthOrArray % 6UL == 0UL;
        default:                     return FALSE;
    }
}

static __inline BOOLEAN
Ps4WddmValidResourceMinLod(const PS4_3D_SRV_BINDING *Srv)
{
    ULONG MinLod = PS4_3D_SRV_MIP2D_MINLOD(Srv->Flags);
    ULONG Flags = Srv->Flags & ~PS4_3D_SRV_MIP2D_MINLOD_MASK;

    if (MinLod == 0UL)
        return TRUE;
    if (Srv->MipLevels == 1UL)
        return MinLod == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
               Ps4WddmResourceMinLodSingleMip(Srv);
    if (Srv->MipLevels < 2UL || Srv->MipLevels > 16UL ||
        (MinLod != PS4_3D_SRV_MIP2D_MINLOD_EMPTY && MinLod > ((Srv->MipLevels - 1UL) << 8)))
        return FALSE;
    Flags &= ~PS4_3D_SRV_MIP2D_FIRST_MASK;
    if ((Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
        return (Flags & ~(PS4_3D_SRV_FLAG_DIM_MASK | PS4_3D_SRV_FLAG_DEPTH_1D_TILED |
                          PS4_3D_SRV_FLAG_NATIVE_MIPS)) == 0UL;
    return Srv->DepthOrArray == 1UL && Ps4WddmIsNativeMip2dColorFormat((PS4_3D_FORMAT)Srv->Format) &&
           Flags == PS4_3D_SRV_FLAG_NATIVE_MIP2D;
}

/* Rows from one slice of an image to the next, for a surface of Rows rows. */
static __inline ULONG
Ps4WddmSliceRows(const PS4_3D_SRV_BINDING *Srv, ULONG Rows)
{
    ULONG Padded = 1UL;

    if ((Srv->Flags & (PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_PADDED_ROWS)) != PS4_3D_SRV_FLAG_PADDED_ROWS ||
        Rows > 16384UL)
        return Rows;
    while (Padded < Rows)
        Padded <<= 1;
    return Padded;
}

#define PS4_3D_SRV_IS_VOLUME(f)        (((f) & PS4_3D_SRV_FLAG_BUFFER) == 0 && \
                                       PS4_3D_SRV_FLAG_GET_DIM(f) == PS4_3D_SRV_DIM_3D)

typedef struct _PS4_3D_SAMPLER_DESC
{
    ULONG       Flags;          /* PS4_3D_SAMP_* */
    ULONG       AddressU;       /* PS4_3D_ADDR_* */
    ULONG       AddressV;       /* PS4_3D_ADDR_* */
    ULONG       AddressW;       /* PS4_3D_ADDR_* */
    float       BorderColor[4]; /* RGBA border color */
    float       MipLodBias;
    float       MinLod;
    float       MaxLod;
    ULONG       ComparisonFunc; /* PS4_3D_CMP_* (when PS4_3D_SAMP_COMPARISON set) */
} PS4_3D_SAMPLER_DESC;

#define PS4_3D_GS_BINDING_UNUSED    0xFFU

/* Fills the table slots of a GS, HS or DS from the VS and PS bindings of the same
 * draw. CBs count VsCbs then PsCbs, samplers VsSamplers then PsSamplers, SRVs PsSrvs. */
typedef struct _PS4_3D_GS_BINDING_MAP
{
    unsigned char Cbs[PS4_3D_MAX_PS_CBS];
    unsigned char Samplers[PS4_3D_MAX_PS_SAMPLERS];
    unsigned char Srvs[PS4_3D_MAX_PS_SRVS];
    unsigned char Reserved[2];
} PS4_3D_GS_BINDING_MAP;

typedef struct _PS4_3D_SHADER_BINDING
{
    ULONGLONG   CodeAddress;    /* Patched slab phys addr (256B aligned) */
    ULONG       CodeSizeBytes;  /* Byte length of GCN binary */
    ULONG       PgmRsrc1;       /* Precomputed SPI_SHADER_PGM_RSRC1 */
    ULONG       PgmRsrc2;       /* Precomputed SPI_SHADER_PGM_RSRC2 */
    ULONG       ParamCount;     /* VS exports or PS input params; WIDE_INTERP allows up to 32 */
    union
    {
        ULONG   PsInputEna;     /* PS: SPI_PS_INPUT_ENA / ADDR bitmask */
        ULONG   VsDistanceMasks; /* VS_DISTANCES: clip [7:0], cull [15:8] */
    };
    ULONG       Mrt0Export;     /* PS only: zero (32_ABGR) or PS4_3D_PS_EXPORT_FP16_ABGR */
    union
    {
        ULONG   PsInputCntl[PS4_3D_MAX_INTERP_PARAMS]; /* PS: SPI_PS_INPUT_CNTL_0..15 */
        ULONG   PsInputCntlUpper[PS4_3D_MAX_INTERP_PARAMS]; /* VS binding with WIDE_INTERP: 16..31 */
        ULONG   GsScissors[PS4_3D_MAX_INTERP_PARAMS]; /* GS and copy VS: see Ps4WddmGsScissor. */
        PS4_3D_GS_BINDING_MAP Bindings; /* HS and DS with PS4_3D_TESS_*_TABLE, otherwise zero. */
    };
} PS4_3D_SHADER_BINDING;

#define PS4_3D_GS_WRITES_LAYER      1U
#define PS4_3D_GS_WRITES_VIEWPORT   2U /* ExtraViewports and GsScissors are valid. */
#define PS4_3D_MAX_VIEWPORTS        16UL
#define PS4_3D_MAX_LAYERS           2048UL

typedef struct _PS4_3D_VIEWPORT
{
    float X;
    float Y;
    float Width;
    float Height;
    float MinDepth;
    float MaxDepth;
} PS4_3D_VIEWPORT;

typedef struct _PS4_3D_POINT_GS_DRAW
{
    PS4_3D_SHADER_BINDING Gs;
    PS4_3D_SHADER_BINDING GsCopyVs;
    ULONGLONG RingAddress;
    ULONG RingBytes;
    ULONG EsItemDwords;
    ULONG GsVertexDwords; /* One byte per output stream, stream 0 lowest. */
    ULONG MaxVertices;
    ULONG OutputPrimitive;
    ULONG InputVertices;
    ULONG Instances;
    ULONG OutputFlags : 16; /* PS4_3D_GS_WRITES_*: the copy shader exports the misc vector. */
    ULONG Layers : 16;      /* Slices of every bound target from its address; 0 means one. */
} PS4_3D_POINT_GS_DRAW;

#define PS4_3D_TESS_USES_PRIMITIVE_ID 1UL /* The HS, the DS or the GS reads SV_PrimitiveID. */
/* Not 2 and 4, which older records used with the binding maps in another place. */
#define PS4_3D_TESS_HS_TABLE          8UL /* The HS reads the table of Hs.Bindings. */
#define PS4_3D_TESS_DS_TABLE         16UL /* The DS reads the table of Ds.Bindings. */
#define PS4_3D_TESS_TABLES            (PS4_3D_TESS_HS_TABLE | PS4_3D_TESS_DS_TABLE)
/* A stage loads from the mips of a volume. Only without GS, stream output, UAVs and DrawAuto. */
#define PS4_3D_TESS_VOLUME_MIPS      32UL

/* A tessellation draw. Vs of the record is the application's vertex shader compiled as
 * LS, with RSRC2 without LDS_SIZE; its ParamCount and VsDistanceMasks describe the DS or
 * the copy VS. The programs use the user SGPRs of Ps4GcnCompileDxbcHs and Ps4GcnCompileDxbcDs.
 * With a geometry shader, the DS is that of Ps4GcnCompileDxbcDsEs, which writes the GS input
 * ring; with stream output and no geometry shader, that of Ps4GcnCompileDxbcDsSo. */
typedef struct _PS4_3D_TESS_DRAW
{
    PS4_3D_SHADER_BINDING Hs;
    PS4_3D_SHADER_BINDING Ds;
    ULONGLONG RingAddress;       /* 256-byte aligned, scratch memory of the draw. */
    ULONG RingBytes;             /* PS4_GFX7_TESS_RING_BYTES */
    ULONG Config;                /* Ps4WddmTessConfig */
    ULONG LdsBytesPerPatch;      /* Layout of the compiled stages, PS4_GCN_TESS_LAYOUT. */
    ULONG OffchipBytesPerPatch;
    ULONG Flags;                 /* PS4_3D_TESS_* */
    ULONG Reserved;
} PS4_3D_TESS_DRAW;

#define PS4_3D_TESS_CONFIG_DOMAIN_SHIFT       0UL
#define PS4_3D_TESS_CONFIG_PARTITION_SHIFT    4UL
#define PS4_3D_TESS_CONFIG_TOPOLOGY_SHIFT     8UL
#define PS4_3D_TESS_CONFIG_INPUT_CP_SHIFT    12UL
#define PS4_3D_TESS_CONFIG_OUTPUT_CP_SHIFT   18UL

static __inline ULONG
Ps4WddmTessConfig(ULONG Domain, ULONG Partition, ULONG Topology,
                  ULONG InputCp, ULONG OutputCp)
{
    return ((Domain & 0xFUL) << PS4_3D_TESS_CONFIG_DOMAIN_SHIFT) |
           ((Partition & 0xFUL) << PS4_3D_TESS_CONFIG_PARTITION_SHIFT) |
           ((Topology & 0xFUL) << PS4_3D_TESS_CONFIG_TOPOLOGY_SHIFT) |
           ((InputCp & 0x3FUL) << PS4_3D_TESS_CONFIG_INPUT_CP_SHIFT) |
           ((OutputCp & 0x3FUL) << PS4_3D_TESS_CONFIG_OUTPUT_CP_SHIFT);
}

static __inline ULONG
Ps4WddmTessConfigField(ULONG Config, ULONG Shift, ULONG Mask)
{
    return (Config >> Shift) & Mask;
}

/* The D3D11 domain (1 isoline, 2 tri, 3 quad), partitioning (1 integer, 2 pow2, 3 odd,
 * 4 even) and output topology (1 point, 2 line, 3 CW, 4 CCW) fit together. The fields of
 * VGT_TF_PARAM have the same order and count from zero. */
static __inline int
Ps4Gfx7TessConfigValid(ULONG Domain, ULONG Partitioning, ULONG Topology)
{
    if (Domain < 1UL || Domain > 3UL || Partitioning < 1UL || Partitioning > 4UL ||
        Topology < 1UL || Topology > 4UL)
        return 0;
    return Domain == 1UL ? Topology <= 2UL : Topology != 2UL;
}

#define PS4_GFX7_TESS_MAX_POINTS          32UL
/* One off-chip block (8K_DWORDS), and the LDS of one compute unit that a group can have. */
#define PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES 32768UL
#define PS4_GFX7_TESS_MAX_LDS_BYTES       32768UL
/* SPI_SHADER_PGM_RSRC2_LS.LDS_SIZE is [15:7]; only COMPUTE_PGM_RSRC2 has it in [23:15]. */
#define PS4_GFX7_RSRC2_LS_LDS_SIZE_SHIFT  7UL

/* Tessellation rings of two shader engines: 127 off-chip blocks of 8K DWORDs each,
 * then 48 KB of tess factors each. */
#define PS4_GFX7_TESS_OFFCHIP_BLOCKS     254UL
#define PS4_GFX7_TESS_OFFCHIP_BYTES     (PS4_GFX7_TESS_OFFCHIP_BLOCKS * 32768UL)
#define PS4_GFX7_TESS_FACTOR_DWORDS      0x6000UL
#define PS4_GFX7_TESS_RING_BYTES        (PS4_GFX7_TESS_OFFCHIP_BYTES + PS4_GFX7_TESS_FACTOR_DWORDS * 4UL)

#define PS4_3D_CS_COUNTER_VOLUME_MIPS    1UL
#define PS4_3D_CS_COUNTER_BYTES         4UL

typedef struct _PS4_3D_CS_COUNTER_BINDINGS
{
    ULONG       Flags;          /* PS4_3D_CS_COUNTER_* */
    ULONG       Mask;           /* Bound counters indexed by UAV slot */
    ULONGLONG   Addresses[PS4_3D_MAX_CS_UAVS]; /* Patched DWORD-aligned slab phys addrs */
} PS4_3D_CS_COUNTER_BINDINGS;

typedef struct _PS4_3D_BLEND_DESC
{
    ULONG       SrcBlend;
    ULONG       DestBlend;
    ULONG       BlendOp;
    ULONG       SrcBlendAlpha;
    ULONG       DestBlendAlpha;
    ULONG       BlendOpAlpha;
} PS4_3D_BLEND_DESC;

typedef struct _PS4_3D_STENCIL_FACE
{
    ULONG Func;        /* PS4_3D_CMP_* */
    ULONG FailOp;      /* PS4_3D_STENCIL_OP_* */
    ULONG DepthFailOp;
    ULONG PassOp;
} PS4_3D_STENCIL_FACE;

static inline int
Ps4WddmUsesSrc1(const PS4_3D_BLEND_DESC *Blend)
{
    return Ps4WddmIsSrc1BlendFactor(Blend->SrcBlend) ||
           Ps4WddmIsSrc1BlendFactor(Blend->DestBlend) ||
           Ps4WddmIsSrc1BlendFactor(Blend->SrcBlendAlpha) ||
           Ps4WddmIsSrc1BlendFactor(Blend->DestBlendAlpha);
}

typedef struct _PS4_3D_RTV_BINDING
{
    ULONGLONG   Address;        /* Patched slab phys addr (256B aligned) */
    ULONG       Format;         /* PS4_3D_FMT_UNKNOWN when unbound */
    ULONG       Width;
    ULONG       Height;
    ULONG       PitchBytes;
    ULONG       ColorWriteMask;
    ULONG       BlendEnable;
    PS4_3D_BLEND_DESC Blend;
} PS4_3D_RTV_BINDING;

#define PS4_3D_MRT_VOLUME_MIPS     1UL

/* A GS with this many user SGPRs reads a descriptor table through s[8:9]. */
#define PS4_3D_GS_TABLE_USER_SGPRS  10U
/* A copy VS with stream output reads the VS table through s[4:5]. */
#define PS4_3D_GS_COPY_VS_USER_SGPRS    4U
#define PS4_3D_GS_COPY_VS_SO_USER_SGPRS 6U
#define PS4_3D_VS_RSRC2_SO_BITS         0x1F00UL /* SO_BASE0..3_EN | SO_EN */
#define PS4_3D_GS_TBL_OFFSET        0xB00UL /* PS table layout; from the draw slot base. */

typedef struct _PS4_3D_MRT_DRAW
{
    ULONG       ExportMask;     /* Logical RTV indices for shader exports */
    ULONG       Fp16Mask;       /* Subset of ExportMask using FP16_ABGR */
    ULONG       Flags;         /* PS4_3D_MRT_* */
    ULONG       Reserved;
    PS4_3D_RTV_BINDING Rtvs[PS4_3D_MAX_RTVS - 1UL];
} PS4_3D_MRT_DRAW;

typedef struct _PS4_3D_SO_TARGET
{
    ULONGLONG BufferAddress;
    ULONGLONG CursorAddress;
    ULONG BufferBytes;
    ULONG StrideBytes;
    ULONG OffsetBytes;
    ULONG Enabled;
} PS4_3D_SO_TARGET;

typedef struct _PS4_3D_GS_SO_DRAW
{
    PS4_3D_POINT_GS_DRAW Geometry;
    PS4_3D_SO_TARGET Targets[PS4_3D_SO_SLOTS];
    ULONG Streams[PS4_3D_SO_SLOTS];
    ULONG RasterizedStream; /* UINT_MAX disables rasterization. */
    ULONG GeometryPresent;
    ULONG Reserved;
} PS4_3D_GS_SO_DRAW;

/* VGT_STRMOUT_DRAW_OPAQUE_VERTEX_STRIDE has 9 bits and strides are DWORD-aligned. */
#define PS4_3D_DRAW_AUTO_MAX_STRIDE 508UL

/* Vertices start at OffsetBytes, where vertex buffer 0 is bound, and end at the cursor. */
typedef struct _PS4_3D_DRAW_AUTO_DRAW
{
    ULONGLONG CursorAddress;
    ULONG OffsetBytes;
    ULONG StrideBytes;
    ULONG BufferBytes; /* Of the whole buffer, including the bytes before OffsetBytes. */
    ULONG Reserved;
} PS4_3D_DRAW_AUTO_DRAW;

/* ============================================================================
 * Main WDDM 3D Command Record (Fixed size, all address fields 8-byte aligned)
 *
 * Fits comfortably inside the runtime's 64 KiB command buffer (multiple draws per
 * pfnRenderCb submission!).
 * ============================================================================ */

/* The volume has the levels of Ps4Gfx7MipLayout: slices are a power of two rows apart. */
#define PS4_3D_BLT_VOLUME_NATIVE    (1UL << 31)

typedef struct _PS4_WDDM_3D_CMD
{
    /* Common header (16 bytes) */
    ULONG       Magic;          /* PS4_WDDM_3D_CMD_MAGIC */
    ULONG       Version;        /* PS4_WDDM_3D_CMD_VERSION */
    ULONG       Op;             /* PS4_3D_OP_* */
    ULONG       Size;           /* sizeof(PS4_WDDM_3D_CMD) */

    /* Render Target (RTV0) */
    ULONGLONG   RtvAddress;     /* Patched slab phys addr (0 = none) */
    ULONG       RtvFormat;      /* PS4_3D_FORMAT */
    ULONG       RtvWidth;
    ULONG       RtvHeight;
    ULONG       RtvPitchBytes;  /* Row pitch in bytes (must be multiple of 8*bpp) */

    /* Depth/Stencil Target (DSV) */
    ULONGLONG   DsvAddress;     /* Patched slab phys addr (0 = none) */
    ULONG       DsvFormat;      /* PS4_3D_FORMAT */
    ULONG       DsvWidth;
    ULONG       DsvHeight;
    ULONG       DsvPitchBytes;

    /* Clear / Copy / Blt parameters */
    union
    {
        float ClearColor[4];          /* RGBA float for CLEAR_RTV */
        PS4_3D_STENCIL_FACE BackStencil; /* DRAW with TWO_SIDED_STENCIL */
    };
    float       ClearDepth;     /* 0.0..1.0 for CLEAR_DSV */
    ULONG       ClearStencil;   /* 8-bit stencil for CLEAR_DSV */
    ULONG       ClearFlags;     /* PS4_3D_CLEAR_* */
    union
    {
        ULONG   CopyFormat;     /* PS4_3D_FORMAT for COPY_2D / BLT_CONVERT */
        /* DRAW and CLEAR_DSV without samples: from DsvAddress to the stencil plane in units
         * of 256 bytes, or 0 if the stencil follows the depth plane of DsvHeight rows. */
        ULONG   DsvStencilOffset;
    };

    union
    {
        ULONGLONG SrcAddress;  /* Patched slab phys addr for COPY_2D/COPY_LINEAR/BLT */
        ULONGLONG PipelineStatsAddress; /* Writable result for DRAW/DISPATCH with PIPELINE_STATS. */
    };
    ULONGLONG   DstAddress;     /* Patched slab phys addr for COPY/BLT or occlusion DRAW */
    union
    {
        struct
        {
            ULONG SrcPitchBytes;
            ULONG DstPitchBytes;
        };
        ULONGLONG PredicateAddress; /* Read one normalized DWORD: 0 = skip, 1 = execute. */
    };
    union
    {
        struct
        {
            ULONG SrcWidth;
            ULONG SrcHeight;
            ULONG DstWidth;
            ULONG DstHeight;
            LONG  SrcX;
            LONG  SrcY;
            LONG  SrcRight;     /* Exclusive right for BLT_CONVERT stretch */
            LONG  SrcBottom;    /* Exclusive bottom for BLT_CONVERT stretch */
            LONG  DstX;
            LONG  DstY;
            LONG  DstRight;     /* Exclusive right for BLT_CONVERT stretch */
            LONG  DstBottom;    /* Exclusive bottom for BLT_CONVERT stretch */
        };
        PS4_3D_GS_BINDING_MAP GsBindings; /* DRAW with PS4_3D_GS_TABLE_USER_SGPRS. */
    };
    union
    {
        ULONG   CopyWidth;      /* Pixels (COPY_2D) or Bytes (COPY_LINEAR) */
        ULONG   RtvSampleMask;  /* Raster mask for DRAW with either MSAA attachment flag. */
    };
    ULONG       CopyHeight;     /* Rows (COPY_2D) or 1 (COPY_LINEAR) */
    union
    {
        ULONG   CopyBpp;        /* Bytes per pixel for COPY_2D; samples for RESOLVE_RGBA8 */
        ULONG   RtvSampleCount; /* Raster sample count for DRAW or CLEAR with MSAA attachments. */
    };
    ULONG       BltLinearFilter;/* 1 = linear, 0 = point for BLT_CONVERT */

    /* Draw call parameters */
    ULONG       DrawFlags;      /* PS4_3D_DRAW_* */
    ULONG       Topology;       /* PS4_3D_TOPO_* */
    ULONG       VertexOrIndexCount;
    ULONG       InstanceCount;
    ULONG       StartVertexOrIndex;
    LONG        BaseVertexLocation;
    ULONG       StartInstanceLocation;
    ULONG       IndexBufferByteSize;
    union
    {
        ULONGLONG IndexBufferAddress; /* Patched slab phys addr (0 if non-indexed) */
        ULONGLONG ResourcePredicateAddress; /* Clear/blit: normalized DWORD at this address. */
    };

    /* Viewport & Scissor */
    float       ViewportX;
    float       ViewportY;
    float       ViewportWidth;
    float       ViewportHeight;
    float       ViewportMinDepth;
    float       ViewportMaxDepth;
    LONG        ScissorLeft;
    LONG        ScissorTop;
    LONG        ScissorRight;
    LONG        ScissorBottom;

    /* Rasterizer / Blend / Depth-Stencil State */
    ULONG       CullMode;       /* PS4_3D_CULL_* */
    ULONG       ColorWriteMask; /* bits [3:0] = RGBA */
    union
    {
        PS4_3D_BLEND_DESC Blend;
        struct
        {
            ULONG   SrcBlend;
            ULONG   DestBlend;
            ULONG   BlendOp;
            ULONG   SrcBlendAlpha;
            ULONG   DestBlendAlpha;
            ULONG   BlendOpAlpha;
        };
    };
    float       BlendFactor[4]; /* RGBA */
    ULONG       DepthFunc;      /* PS4_3D_CMP_* */
    ULONG       StencilRef;
    ULONG       StencilReadMask;
    ULONG       StencilWriteMask;
    union
    {
        PS4_3D_STENCIL_FACE FrontStencil;
        struct
        {
            ULONG StencilFunc;
            ULONG StencilFailOp;
            ULONG StencilDepthFailOp;
            ULONG StencilPassOp;
        };
    };

    /* Shaders & Resource Bindings */
    union
    {
        PS4_3D_SHADER_BINDING Vs;
        PS4_3D_CS_COUNTER_BINDINGS CsCounters; /* Version 6 DISPATCH only. */
    };
    PS4_3D_SHADER_BINDING   Ps;
    PS4_3D_BUFFER_BINDING   Vbs[PS4_3D_MAX_VBS];
    PS4_3D_BUFFER_BINDING   VsCbs[PS4_3D_MAX_VS_CBS];
    PS4_3D_BUFFER_BINDING   PsCbs[PS4_3D_MAX_PS_CBS];     /* Also CS CBs for OP_DISPATCH */
    PS4_3D_SRV_BINDING      PsSrvs[PS4_3D_MAX_PS_SRVS];   /* Also CS SRVs for OP_DISPATCH */
    PS4_3D_SAMPLER_DESC     PsSamplers[PS4_3D_MAX_PS_SAMPLERS]; /* Also CS samplers */
    PS4_3D_SAMPLER_DESC     VsSamplers[PS4_3D_MAX_PS_SAMPLERS];

    /* Compute Shader (OP_DISPATCH), UAV Clear (OP_CLEAR_UAV), & Indirect Buffer */
    ULONGLONG               IndirectBufferAddress;        /* Patched slab phys addr (0 if direct) */
    ULONG                   IndirectBufferByteSize;       /* Valid bytes from IndirectBufferAddress */
    ULONG                   DispatchFlags;                /* PS4_3D_DISPATCH_* */
    union
    {
        ULONG               DispatchGroups[3];            /* Direct dispatch X, Y, Z */
        struct
        {
            ULONG           SrcDepth;                    /* May include PS4_3D_BLT_VOLUME_NATIVE. */
            ULONG           DstDepth;
            ULONG           DstSlice;
        } BltVolume;
    };
    union
    {
        ULONG               ThreadGroupSize[3];          /* CS numthreads X, Y, Z */
        struct
        {
            LONG            Constant;
            float           Slope;
            float           Clamp;
        } DepthBias;                                     /* DRAW with DEPTH_BIAS */
    };
    ULONG                   ClearUavUint[4];              /* Raw uint32 (or float bits) clear value */
    ULONG                   ClearUavIsFloat;              /* 1 = float clear, 0 = uint clear */
    ULONG                   CsReserved;
    union
    {
        struct
        {
            PS4_3D_SHADER_BINDING Cs;                     /* CS shader (ParamCount = LDS bytes) */
            PS4_3D_SRV_BINDING CsUavs[PS4_3D_MAX_CS_UAVS]; /* Also CLEAR_UAV. */
        };
        PS4_3D_MRT_DRAW Mrt; /* Version 5/21 DRAW only; overlays unused compute bindings. */
        PS4_3D_SRV_BINDING VsSrvs[PS4_3D_MAX_VS_SRVS]; /* Version 7 DRAW only. */
        struct
        {
            ULONGLONG BufferAddress;
            ULONGLONG CursorAddress;
            ULONG BufferBytes;
            ULONG StrideBytes;
            ULONG OffsetBytes; /* PS4_3D_SO_APPEND: restore cursor (saved in bytes). */
        } So; /* Version 8 DRAW only. */
        PS4_3D_SO_TARGET SoSlots[4]; /* Version 13 DRAW only. */
        PS4_3D_GS_SO_DRAW GsSo; /* Version 15/20 DRAW only. */
        PS4_3D_DRAW_AUTO_DRAW DrawAuto; /* Version 16/24 DRAW only. */
        PS4_3D_POINT_GS_DRAW PointGs; /* Version 11/14/17/19/22 DRAW only. */
        struct
        {
            PS4_3D_POINT_GS_DRAW Geometry; /* Same place as PointGs. */
            PS4_3D_MRT_DRAW Mrt;
        } GsMrt; /* Version 17/22 DRAW only. */
        PS4_3D_TESS_DRAW Tess; /* Version 18 DRAW only. */
        struct
        {
            PS4_3D_GS_SO_DRAW GsSo; /* Same place as GsSo and PointGs; v19 has only the latter. */
            PS4_3D_TESS_DRAW Tess;
        } TessGs; /* Version 19/20 DRAW only. */
        struct
        {
            ULONGLONG Other[52]; /* Mrt or DrawAuto. */
            PS4_3D_TESS_DRAW Tess;
        } TessTail; /* Version 21/24 DRAW only. */
    };
    union
    {
        PS4_3D_BUFFER_BINDING ExtendedVbs[PS4_3D_EXTENDED_VBS]; /* EXTENDED_VBS bit, DRAW only. */
        PS4_3D_VIEWPORT ExtraViewports[PS4_3D_MAX_VIEWPORTS - 1UL]; /* 1..15, GS_WRITES_VIEWPORT. */
        PS4_3D_TESS_DRAW HighTess; /* Version 22 DRAW only, which has neither of the others. */
    };
} PS4_WDDM_3D_CMD, *PPS4_WDDM_3D_CMD;

/* Color targets 1..7 of a PS4_WDDM_3D_CMD_HAS_MRT record. */
static __inline const PS4_3D_MRT_DRAW *
Ps4WddmMrt(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) ? &Cmd->GsMrt.Mrt : &Cmd->Mrt;
}

static __inline PS4_3D_MRT_DRAW *
Ps4WddmMrtMutable(PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) ? &Cmd->GsMrt.Mrt : &Cmd->Mrt;
}

/* The patches of a PS4_WDDM_3D_CMD_HAS_TESS record: where its other parts leave room. */
static __inline ULONG
Ps4WddmTessOffset(const PS4_WDDM_3D_CMD *Cmd)
{
    switch (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd))
    {
        case PS4_WDDM_3D_CMD_VERSION_TESS:
            return FIELD_OFFSET(PS4_WDDM_3D_CMD, Tess);
        case PS4_WDDM_3D_CMD_VERSION_TESS_GS:
        case PS4_WDDM_3D_CMD_VERSION_TESS_SO:
            return FIELD_OFFSET(PS4_WDDM_3D_CMD, TessGs.Tess);
        case PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT:
            return FIELD_OFFSET(PS4_WDDM_3D_CMD, HighTess);
        default:
            return FIELD_OFFSET(PS4_WDDM_3D_CMD, TessTail.Tess);
    }
}

static __inline const PS4_3D_TESS_DRAW *
Ps4WddmTess(const PS4_WDDM_3D_CMD *Cmd)
{
    return (const PS4_3D_TESS_DRAW *)((const unsigned char *)Cmd + Ps4WddmTessOffset(Cmd));
}

static __inline PS4_3D_TESS_DRAW *
Ps4WddmTessMutable(PS4_WDDM_3D_CMD *Cmd)
{
    return (PS4_3D_TESS_DRAW *)((unsigned char *)Cmd + Ps4WddmTessOffset(Cmd));
}

/* TRUE when the domain shader is the hardware ES. */
static __inline int
Ps4WddmTessHasGs(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_TESS(Cmd) &&
           (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) ||
            (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent != 0UL));
}

/* A geometry shader or stream output behind the DS has its own probe. */
static __inline int
Ps4WddmTessQualified(const PS4_WDDM_3D_CMD *Cmd, int TessQualified, int TessGsQualified)
{
    return TessQualified &&
           ((!PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) && !PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd)) || TessGsQualified);
}

static __inline ULONG
Ps4WddmTessInputPoints(const PS4_WDDM_3D_CMD *Cmd)
{
    return Ps4WddmTessConfigField(Ps4WddmTess(Cmd)->Config, PS4_3D_TESS_CONFIG_INPUT_CP_SHIFT, 0x3FUL);
}

/* What the tessellator makes. Without a geometry shader, it reaches the rasterizer, which
 * needs its own state only for points and lines. */
static __inline ULONG
Ps4WddmTessRasterTopology(const PS4_WDDM_3D_CMD *Cmd)
{
    const ULONG Topology = Ps4WddmTessConfigField(Ps4WddmTess(Cmd)->Config,
                                                  PS4_3D_TESS_CONFIG_TOPOLOGY_SHIFT, 0xFUL);

    return Topology == 1UL ? PS4_3D_TOPO_POINTLIST : Topology == 2UL ? PS4_3D_TOPO_LINELIST :
                                                                      PS4_3D_TOPO_TRILIST;
}

/* The primitives that a geometry shader or a stream-output VS takes. */
static __inline ULONG
Ps4WddmStageTopology(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_TESS(Cmd) ? Ps4WddmTessRasterTopology(Cmd) : Cmd->Topology;
}

static __inline ULONG
Ps4WddmVbCount(const PS4_WDDM_3D_CMD *Cmd)
{
    return Cmd != NULL && (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS) != 0UL
        ? PS4_3D_MAX_WDDM_VBS : PS4_3D_MAX_VBS;
}

static __inline const PS4_3D_BUFFER_BINDING *
Ps4WddmVb(const PS4_WDDM_3D_CMD *Cmd, ULONG Slot)
{
    if (Cmd == NULL || Slot >= PS4_3D_MAX_WDDM_VBS)
        return NULL;
    return Slot < PS4_3D_MAX_VBS ? &Cmd->Vbs[Slot]
                                 : &Cmd->ExtendedVbs[Slot - PS4_3D_MAX_VBS];
}

static __inline PS4_3D_BUFFER_BINDING *
Ps4WddmVbMutable(PS4_WDDM_3D_CMD *Cmd, ULONG Slot)
{
    if (Cmd == NULL || Slot >= PS4_3D_MAX_WDDM_VBS)
        return NULL;
    return Slot < PS4_3D_MAX_VBS ? &Cmd->Vbs[Slot]
                                 : &Cmd->ExtendedVbs[Slot - PS4_3D_MAX_VBS];
}

#define PS4_3D_VB_PATCH_OFFSET(i) \
    ((i) < PS4_3D_MAX_VBS ? \
        FIELD_OFFSET(PS4_WDDM_3D_CMD, Vbs) + \
            (i) * sizeof(PS4_3D_BUFFER_BINDING) : \
        FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs) + \
            ((i) - PS4_3D_MAX_VBS) * sizeof(PS4_3D_BUFFER_BINDING))

static __inline ULONG
Ps4WddmPointGsInputVertices(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_POINT_GS
        ? 1UL : Cmd->PointGs.InputVertices;
}

static __inline ULONG
Ps4WddmPointGsInstances(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_POINT_GS
        ? 1UL : (Cmd->PointGs.Instances ? Cmd->PointGs.Instances : 1UL);
}

static __inline int
Ps4WddmUsesViewportArray(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) &&
           (Cmd->PointGs.OutputFlags & PS4_3D_GS_WRITES_VIEWPORT) != 0U;
}

/* Scissor of viewport 1..15 as {top << 16 | left, bottom << 16 | right}; slot 0
 * keeps the ScissorLeft..ScissorBottom fields. */
static __inline const ULONG *
Ps4WddmGsScissor(const PS4_WDDM_3D_CMD *Cmd, ULONG Slot)
{
    return (Slot < 8UL ? Cmd->PointGs.Gs.GsScissors : Cmd->PointGs.GsCopyVs.GsScissors) +
           2UL * (Slot & 7UL);
}

static __inline void
Ps4WddmSetGsScissor(PS4_WDDM_3D_CMD *Cmd, ULONG Slot,
                    ULONG Left, ULONG Top, ULONG Right, ULONG Bottom)
{
    ULONG *Rect = (Slot < 8UL ? Cmd->PointGs.Gs.GsScissors : Cmd->PointGs.GsCopyVs.GsScissors) +
                  2UL * (Slot & 7UL);

    Rect[0] = ((Top & 0xFFFFUL) << 16) | (Left & 0xFFFFUL);
    Rect[1] = ((Bottom & 0xFFFFUL) << 16) | (Right & 0xFFFFUL);
}

/* Target slices the geometry shader can select; 1 for every other record. */
static __inline ULONG
Ps4WddmLayers(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) &&
           (Cmd->PointGs.OutputFlags & PS4_3D_GS_WRITES_LAYER) != 0U &&
           Cmd->PointGs.Layers > 1U ? Cmd->PointGs.Layers : 1UL;
}

/* Bytes from one slice to the next. CB and DB derive the same distance from
 * their slice registers, so the UMD layout may not add any padding. */
static __inline ULONGLONG
Ps4WddmLayerBytes(ULONG PitchBytes, ULONG Height, int Depth)
{
    ULONGLONG Rows = Depth ? ((ULONGLONG)Height + 7ULL) & ~7ULL : (ULONGLONG)Height;
    return (ULONGLONG)PitchBytes * Rows;
}

/* Extends the span of the first slice to all layers of the draw. */
static __inline int
Ps4WddmLayeredSpan(const PS4_WDDM_3D_CMD *Cmd, ULONGLONG LayerBytes, ULONGLONG *Span)
{
    ULONG Layers = Ps4WddmLayers(Cmd);

    if (Layers == 1UL)
        return 1;
    if (Layers > PS4_3D_MAX_LAYERS || LayerBytes == 0ULL || (LayerBytes & 255ULL) != 0ULL ||
        LayerBytes > (1ULL << 40) || *Span > LayerBytes)
        return 0;
    *Span += LayerBytes * (Layers - 1UL);
    return 1;
}

/*
 * HTILE holds one DWORD with the depth range of each 8x8 tile, so that the DB can reject tiles
 * without their texels. AddrLib (Lib::ComputeTileDataWidthAndHeight, with 16384 bits of cache
 * for each of the 8 pipes of GB_ADDR_CONFIG 0x12011003) pads it to blocks of 512x512 pixels,
 * and EgBasedLib::HwlComputeHtileBaseAlign aligns it to a pipe interleave of 256 bytes for each
 * pipe. It follows the planes of a depth surface with one slice and one sample.
 */
#define PS4_3D_HTILE_BLOCK_PIXELS   512UL
#define PS4_3D_HTILE_ALIGN          2048UL
#define PS4_3D_HTILE_MAX_BYTES      0x100000UL /* 4096x4096 pixels; fits one DMA_DATA. */
/* The planes stay expanded: depth from 0 to 1, no compressed or cleared tile. */
#define PS4_3D_HTILE_RESET_DEPTH    0xFFFC000FUL
#define PS4_3D_HTILE_RESET_STENCIL  0xFFFFF30FUL

static __inline int
Ps4WddmHtileLayout(ULONG Format, ULONG Width, ULONG Height, ULONG PitchBytes,
                   ULONGLONG *Offset, ULONGLONG *Bytes)
{
    const ULONG Bpp = Format == PS4_3D_FMT_D16_UNORM ? 2UL : 4UL;
    const ULONG Pitch = PitchBytes / Bpp;
    ULONGLONG End, Rows;

    if ((Format != PS4_3D_FMT_D16_UNORM && Format != PS4_3D_FMT_D32_FLOAT && !Ps4WddmDsvHasStencil(Format)) ||
        Width == 0UL || Height == 0UL || Pitch < Width || Pitch > 16384UL || Height > 16384UL ||
        (PitchBytes % (8UL * Bpp)) != 0UL)
        return 0;
    Rows = (Height + 7UL) & ~7UL;
    End = PitchBytes * Rows;
    if (Ps4WddmDsvHasStencil(Format))
        End = Ps4WddmDsvStencilStart(End, 0UL) + Pitch * Rows;
    *Offset = (End + PS4_3D_HTILE_ALIGN - 1UL) & ~(ULONGLONG)(PS4_3D_HTILE_ALIGN - 1UL);
    *Bytes = (ULONGLONG)((Pitch + PS4_3D_HTILE_BLOCK_PIXELS - 1UL) & ~(PS4_3D_HTILE_BLOCK_PIXELS - 1UL)) *
             ((Rows + PS4_3D_HTILE_BLOCK_PIXELS - 1UL) & ~(ULONGLONG)(PS4_3D_HTILE_BLOCK_PIXELS - 1UL)) / 16UL;
    return *Bytes <= PS4_3D_HTILE_MAX_BYTES;
}

/* From DsvAddress to the HTILE of a record that uses it. FALSE if the record must not. */
static __inline int
Ps4WddmRecordHtile(const PS4_WDDM_3D_CMD *Cmd, ULONGLONG *Offset, ULONGLONG *Bytes)
{
    if ((Cmd->DrawFlags & PS4_3D_DRAW_HTILE) == 0UL ||
        (Cmd->Op != PS4_3D_OP_CLEAR_DSV &&
         (Cmd->Op != PS4_3D_OP_DRAW || (Cmd->DrawFlags & PS4_3D_DRAW_HTILE_RESET) != 0UL)) ||
        PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) || Ps4WddmLayers(Cmd) != 1UL || Cmd->DsvStencilOffset != 0UL)
        return 0;
    return Ps4WddmHtileLayout(Cmd->DsvFormat, Cmd->DsvWidth, Cmd->DsvHeight, Cmd->DsvPitchBytes, Offset, Bytes);
}

static __inline int
Ps4WddmGsUsesTable(const PS4_3D_POINT_GS_DRAW *Geometry)
{
    return ((Geometry->Gs.PgmRsrc2 >> 1) & 0x1FUL) == PS4_3D_GS_TABLE_USER_SGPRS;
}

/* 0 or 1 for the two copy VS register layouts, -1 for anything else. */
static __inline int
Ps4WddmGsCopyVsStreamOutput(ULONG CopyVsRsrc2)
{
    const ULONG Sgprs = (CopyVsRsrc2 >> 1) & 0x1FUL, So = CopyVsRsrc2 & PS4_3D_VS_RSRC2_SO_BITS;

    return Sgprs == PS4_3D_GS_COPY_VS_USER_SGPRS && So == 0UL ? 0 :
           Sgprs == PS4_3D_GS_COPY_VS_SO_USER_SGPRS && So == PS4_3D_VS_RSRC2_SO_BITS ? 1 : -1;
}

/* A geometry draw with output streams above zero or a stream-output copy VS. */
static __inline int
Ps4WddmDrawUsesGsStreams(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) &&
           (Cmd->PointGs.GsVertexDwords > 0xFFUL ||
            (Cmd->PointGs.GsCopyVs.PgmRsrc2 & PS4_3D_VS_RSRC2_SO_BITS) != 0UL);
}

static __inline int
Ps4WddmDrawUsesGsTable(const PS4_WDDM_3D_CMD *Cmd)
{
    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
        return Ps4WddmGsUsesTable(&Cmd->PointGs);
    return PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent &&
           Ps4WddmGsUsesTable(&Cmd->GsSo.Geometry);
}

static __inline int
Ps4WddmValidBindingMap(const PS4_3D_GS_BINDING_MAP *Map)
{
    ULONG i;

    if (Map->Reserved[0] != 0U || Map->Reserved[1] != 0U)
        return 0;
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
        if (Map->Cbs[i] >= PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS &&
            Map->Cbs[i] != PS4_3D_GS_BINDING_UNUSED)
            return 0;
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
        if (Map->Samplers[i] >= 2U * PS4_3D_MAX_PS_SAMPLERS &&
            Map->Samplers[i] != PS4_3D_GS_BINDING_UNUSED)
            return 0;
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        if (Map->Srvs[i] >= PS4_3D_MAX_PS_SRVS &&
            Map->Srvs[i] != PS4_3D_GS_BINDING_UNUSED)
            return 0;
    return 1;
}

/* An HS or DS without a table leaves its map zero. */
static __inline int
Ps4WddmValidTessBindings(const PS4_3D_GS_BINDING_MAP *Map, int UsesTable)
{
    const unsigned char *Bytes = (const unsigned char *)Map;
    ULONG i;

    if (UsesTable)
        return Ps4WddmValidBindingMap(Map);
    for (i = 0; i < sizeof(*Map); ++i)
        if (Bytes[i] != 0U)
            return 0;
    return 1;
}

static __inline int
Ps4WddmGeometryGsQualified(const PS4_WDDM_3D_CMD *Cmd,
                            int PointGsQualified, int GeometryGsQualified)
{
    if (!Cmd || !PointGsQualified)
        return 0;
    return PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_POINT_GS ||
           ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS ||
             PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS ||
             PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT ||
             PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT) &&
            GeometryGsQualified);
}

static __inline int
Ps4WddmValidPointGsDraw(const PS4_WDDM_3D_CMD *Cmd)
{
    ULONG EsGsBytes, GsVsBytes, RingBytes;
    ULONG InputVertices;

    if (!PS4_WDDM_3D_CMD_VALID_VERSION(Cmd) ||
        !PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) ||
        Cmd->Vs.CodeAddress == 0ULL || Cmd->Vs.CodeSizeBytes == 0UL ||
        (Cmd->Ps.CodeAddress == 0ULL) != (Cmd->Ps.CodeSizeBytes == 0UL) ||
        /* An indirect draw reads both counts from its argument buffer. */
        ((Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) == 0UL &&
         (Cmd->VertexOrIndexCount == 0UL || Cmd->InstanceCount == 0UL)) ||
        Cmd->PointGs.Gs.CodeAddress == 0ULL || Cmd->PointGs.Gs.CodeSizeBytes == 0UL ||
        Cmd->PointGs.GsCopyVs.CodeAddress == 0ULL ||
        Cmd->PointGs.GsCopyVs.CodeSizeBytes == 0UL ||
        ((Cmd->PointGs.GsCopyVs.PgmRsrc2 & PS4_3D_VS_RSRC2_SO_BITS) != 0UL &&
         Ps4WddmGsCopyVsStreamOutput(Cmd->PointGs.GsCopyVs.PgmRsrc2) != 1) ||
        Cmd->PointGs.OutputPrimitive > 2UL ||
        (Cmd->PointGs.OutputFlags & ~(PS4_3D_GS_WRITES_LAYER | PS4_3D_GS_WRITES_VIEWPORT)) != 0U ||
        /* The extra viewports share storage with vertex buffers 4..31. */
        ((Cmd->PointGs.OutputFlags & PS4_3D_GS_WRITES_VIEWPORT) != 0U &&
         ((Cmd->Version & PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS) != 0UL ||
          (Cmd->DrawFlags & (PS4_3D_DRAW_Y_UP | PS4_3D_DRAW_GL_CLIP_Z)) != 0UL)) ||
        Cmd->PointGs.Layers > PS4_3D_MAX_LAYERS ||
        (Cmd->PointGs.Layers > 1U &&
         ((Cmd->PointGs.OutputFlags & PS4_3D_GS_WRITES_LAYER) == 0U ||
          PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) || PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) ||
          /* One DB slice size cannot step over a stencil plane between Z slices. */
          (Cmd->DsvAddress != 0ULL && Ps4WddmDsvHasStencil(Cmd->DsvFormat)))) ||
        Ps4WddmPointGsInstances(Cmd) > 32UL ||
        Cmd->PointGs.RingAddress == 0ULL ||
        !(InputVertices = Ps4WddmPointGsInputVertices(Cmd)) ||
        (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_POINT_GS &&
         Cmd->PointGs.InputVertices > 1UL) ||
        (Ps4WddmGsUsesTable(&Cmd->PointGs) &&
         (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_POINT_GS ||
          !Ps4WddmValidBindingMap(&Cmd->GsBindings))) ||
        !Ps4WddmGeometryGsTopologyValid(InputVertices, Ps4WddmStageTopology(Cmd)) ||
        !Ps4WddmGeometryGsRingSizes(InputVertices, Cmd->PointGs.EsItemDwords,
                                    Cmd->PointGs.GsVertexDwords,
                                    Cmd->PointGs.MaxVertices,
                                    &EsGsBytes, &GsVsBytes, &RingBytes) ||
        Cmd->PointGs.RingBytes != RingBytes)
        return 0;
    return 1;
}

static __inline int
Ps4WddmDrawUsesTessTables(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_TESS(Cmd) && (Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_TABLES) != 0UL;
}

/* The vertices, indices and instances of a tessellation draw. */
static __inline int
Ps4WddmValidTessCounts(const PS4_WDDM_3D_CMD *Cmd, ULONG InputPoints, int Relocated)
{
    const int Indexed = (Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) != 0UL;

    if (Indexed ? Relocated && Cmd->IndexBufferAddress == 0ULL :
                  (Cmd->DrawFlags & PS4_3D_DRAW_INDEX_32BIT) != 0UL)
        return 0;
    /* An indirect draw reads both counts from its buffer, and the hardware leaves out an
     * incomplete last patch. For the other draws the caller does. */
    if ((Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) != 0UL)
        return Cmd->IndirectBufferByteSize >= (Indexed ? 20UL : 16UL) &&
               (!Relocated || Cmd->IndirectBufferAddress != 0ULL);
    /* So does DrawAuto, with the vertices that the stream output has written. */
    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd))
        return Cmd->VertexOrIndexCount == 0UL && Cmd->InstanceCount == 1UL;
    return Cmd->InstanceCount != 0UL &&
           Cmd->VertexOrIndexCount != 0UL && Cmd->VertexOrIndexCount % InputPoints == 0UL;
}

/* Without Relocated, the addresses do not count: the miniport has cleared them and the
 * patch list has not filled them yet. */
static __inline int
Ps4WddmValidTessDrawShape(const PS4_WDDM_3D_CMD *Cmd, int Relocated)
{
    const PS4_3D_TESS_DRAW *Tess;
    ULONG Domain, Partition, Topology, InputPoints, OutputPoints;

    if (!PS4_WDDM_3D_CMD_VALID_VERSION(Cmd) || !PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
        return 0;
    Tess = Ps4WddmTess(Cmd);
    Domain = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_DOMAIN_SHIFT, 0xFUL);
    Partition = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_PARTITION_SHIFT, 0xFUL);
    Topology = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_TOPOLOGY_SHIFT, 0xFUL);
    InputPoints = Ps4WddmTessInputPoints(Cmd);
    OutputPoints = Ps4WddmTessConfigField(Tess->Config, PS4_3D_TESS_CONFIG_OUTPUT_CP_SHIFT, 0x3FUL);
    if (Cmd->Topology != PS4_3D_TOPO_PATCHLIST ||
        InputPoints == 0UL || InputPoints > PS4_GFX7_TESS_MAX_POINTS ||
        OutputPoints == 0UL || OutputPoints > PS4_GFX7_TESS_MAX_POINTS ||
        !Ps4Gfx7TessConfigValid(Domain, Partition, Topology) ||
        Tess->Config != Ps4WddmTessConfig(Domain, Partition, Topology, InputPoints, OutputPoints) ||
        (Tess->Flags & ~(PS4_3D_TESS_USES_PRIMITIVE_ID | PS4_3D_TESS_TABLES |
                         (PS4_WDDM_3D_CMD_TESS_TAKES_VOLUME_MIPS(Cmd) ? PS4_3D_TESS_VOLUME_MIPS : 0UL))) != 0UL ||
        Tess->Reserved != 0UL ||
        !Ps4WddmValidTessBindings(&Tess->Hs.Bindings, (Tess->Flags & PS4_3D_TESS_HS_TABLE) != 0UL) ||
        !Ps4WddmValidTessBindings(&Tess->Ds.Bindings, (Tess->Flags & PS4_3D_TESS_DS_TABLE) != 0UL) ||
        Tess->LdsBytesPerPatch > PS4_GFX7_TESS_MAX_LDS_BYTES ||
        Tess->OffchipBytesPerPatch > PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES ||
        Tess->RingBytes != PS4_GFX7_TESS_RING_BYTES ||
        !Ps4WddmValidTessCounts(Cmd, InputPoints, Relocated) ||
        ((Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0UL && !PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd)) ||
        /* The DS tells whether the hardware has to pass the primitive ID. */
        (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID) != 0UL ||
        /* The patches lie where vertex buffers 4..31 and viewports 1..15 would. */
        (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT &&
         ((Cmd->Version & PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS) != 0UL || Ps4WddmUsesViewportArray(Cmd))) ||
        Cmd->Vs.CodeSizeBytes == 0UL || Tess->Hs.CodeSizeBytes == 0UL || Tess->Ds.CodeSizeBytes == 0UL ||
        (Cmd->Vs.PgmRsrc2 & (0x1FFUL << PS4_GFX7_RSRC2_LS_LDS_SIZE_SHIFT)) != 0UL ||
        /* 16 user SGPRs and OC_LDS_EN, maybe SCRATCH_EN; the DS starts with u, v, the
         * patch and maybe its ID. */
        (Tess->Hs.PgmRsrc2 & 0xFEUL) != 0xA0UL || (Tess->Ds.PgmRsrc2 & 0xFEUL) != 0xA0UL ||
        /* The stream-output bits move the off-chip offset. In an ES, they enable exceptions. */
        (Tess->Ds.PgmRsrc2 & PS4_3D_VS_RSRC2_SO_BITS) !=
            (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && !Ps4WddmTessHasGs(Cmd) ? PS4_3D_VS_RSRC2_SO_BITS : 0UL) ||
        (Tess->Ds.PgmRsrc1 & (2UL << 24)) == 0UL)
        return 0;
    return !Relocated ||
           (Cmd->Vs.CodeAddress != 0ULL && Tess->Hs.CodeAddress != 0ULL && Tess->Ds.CodeAddress != 0ULL &&
            Tess->RingAddress != 0ULL && (Cmd->Ps.CodeAddress == 0ULL) == (Cmd->Ps.CodeSizeBytes == 0UL));
}

static __inline int
Ps4WddmValidTessDraw(const PS4_WDDM_3D_CMD *Cmd)
{
    return Ps4WddmValidTessDrawShape(Cmd, 1);
}

#define PS4_3D_VS_SRV_PATCH_OFFSET(i) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, VsSrvs) + (i) * sizeof(PS4_3D_SRV_BINDING) + \
     FIELD_OFFSET(PS4_3D_SRV_BINDING, Address))

#define PS4_3D_SO_BUFFER_PATCH_OFFSET FIELD_OFFSET(PS4_WDDM_3D_CMD, So.BufferAddress)
#define PS4_3D_SO_CURSOR_PATCH_OFFSET FIELD_OFFSET(PS4_WDDM_3D_CMD, So.CursorAddress)
#define PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, SoSlots) + (i) * sizeof(((PS4_WDDM_3D_CMD *)0)->SoSlots[0]))
#define PS4_3D_SO_SLOTS_CURSOR_PATCH_OFFSET(i) \
    (PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i) + FIELD_OFFSET(PS4_3D_SO_TARGET, CursorAddress))
#define PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Targets) + (i) * sizeof(PS4_3D_SO_TARGET) + \
     FIELD_OFFSET(PS4_3D_SO_TARGET, BufferAddress))
#define PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Targets) + (i) * sizeof(PS4_3D_SO_TARGET) + \
     FIELD_OFFSET(PS4_3D_SO_TARGET, CursorAddress))
#define PS4_3D_POINT_GS_CODE_PATCH_OFFSET \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs.Gs) + FIELD_OFFSET(PS4_3D_SHADER_BINDING, CodeAddress))
#define PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs.GsCopyVs) + FIELD_OFFSET(PS4_3D_SHADER_BINDING, CodeAddress))
#define PS4_3D_POINT_GS_RING_PATCH_OFFSET FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs.RingAddress)
#define PS4_3D_TESS_PATCH_OFFSET(Cmd, Field) \
    (Ps4WddmTessOffset(Cmd) + FIELD_OFFSET(PS4_3D_TESS_DRAW, Field))
#define PS4_3D_TESS_HS_PATCH_OFFSET(Cmd)   PS4_3D_TESS_PATCH_OFFSET(Cmd, Hs.CodeAddress)
#define PS4_3D_TESS_DS_PATCH_OFFSET(Cmd)   PS4_3D_TESS_PATCH_OFFSET(Cmd, Ds.CodeAddress)
#define PS4_3D_TESS_RING_PATCH_OFFSET(Cmd) PS4_3D_TESS_PATCH_OFFSET(Cmd, RingAddress)
#define PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET FIELD_OFFSET(PS4_WDDM_3D_CMD, DrawAuto.CursorAddress)
#define PS4_3D_SO_APPEND ((ULONG)~0UL)

static __inline int
Ps4WddmSoTopologyValid(ULONG Topology)
{
    return Topology >= PS4_3D_TOPO_POINTLIST && Topology <= PS4_3D_TOPO_TRISTRIP_ADJ;
}

static __inline BOOLEAN
Ps4WddmValidSoDrawShape(const PS4_WDDM_3D_CMD *Cmd, BOOLEAN CheckAddresses)
{
    ULONG i;
    ULONG Active = 0UL;
    ULONG LayoutVersion = PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd);
    if (!PS4_WDDM_3D_CMD_HAS_SO(Cmd) || !Ps4WddmSoTopologyValid(Ps4WddmStageTopology(Cmd)) ||
        !Cmd->Vs.CodeSizeBytes || Cmd->Vs.PgmRsrc2 == 0UL)
        return FALSE;
    /* An indirect draw, which only v15 and v20 take, reads both counts from its buffer. */
    if (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT)
    {
        if (Cmd->IndirectBufferByteSize < ((Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) ? 20UL : 16UL) ||
            (CheckAddresses && !Cmd->IndirectBufferAddress))
            return FALSE;
    }
    else if (!Cmd->InstanceCount || !Cmd->VertexOrIndexCount)
        return FALSE;
    if (LayoutVersion == PS4_WDDM_3D_CMD_VERSION_SO)
        return Cmd->Topology == PS4_3D_TOPO_POINTLIST && Cmd->InstanceCount == 1UL &&
               Cmd->DrawFlags == 0UL && Cmd->Ps.CodeSizeBytes == 0UL &&
               (Cmd->Vs.PgmRsrc2 & ~1UL) == 0x1120UL && /* Bit 0 is SCRATCH_EN. */
               Cmd->So.BufferBytes >= sizeof(ULONG) && (Cmd->So.BufferBytes & 3UL) == 0UL &&
               Cmd->So.StrideBytes && Cmd->So.StrideBytes <= 2048UL &&
               (Cmd->So.StrideBytes & 3UL) == 0UL &&
               Cmd->So.StrideBytes <= Cmd->So.BufferBytes &&
               (Cmd->So.OffsetBytes == PS4_3D_SO_APPEND ||
                ((Cmd->So.OffsetBytes & 3UL) == 0UL &&
                 Cmd->So.OffsetBytes <= Cmd->So.BufferBytes));
    if (LayoutVersion == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS &&
        Cmd->Topology == PS4_3D_TOPO_POINTLIST && Cmd->InstanceCount == 1UL &&
        Cmd->DrawFlags == 0UL && Cmd->Ps.CodeSizeBytes == 0UL &&
        (Cmd->Vs.PgmRsrc2 & 0x1f20UL) == 0x1f20UL)
    {
        for (i = 0; i < 4UL; ++i)
        {
            const PS4_3D_SO_TARGET *Target = &Cmd->SoSlots[i];
            if (Target->Enabled > 1UL)
                return FALSE;
            if (!Target->Enabled)
            {
                if (Target->BufferBytes || Target->StrideBytes || Target->OffsetBytes ||
                    (CheckAddresses && (Target->BufferAddress || Target->CursorAddress)))
                    return FALSE;
                continue;
            }
            if (!Target->BufferBytes || (Target->BufferBytes & 3UL) ||
                !Target->StrideBytes || Target->StrideBytes > 2048UL ||
                (Target->StrideBytes & 3UL) || Target->StrideBytes > Target->BufferBytes ||
                (Target->OffsetBytes != PS4_3D_SO_APPEND &&
                 ((Target->OffsetBytes & 3UL) || Target->OffsetBytes > Target->BufferBytes)))
                return FALSE;
            ++Active;
        }
        return Active != 0UL;
    }
    if (!PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) ||
        Cmd->GsSo.Reserved || Cmd->GsSo.GeometryPresent > 1UL ||
        (Cmd->GsSo.RasterizedStream > 3UL &&
        Cmd->GsSo.RasterizedStream != 0xFFFFFFFFUL))
        return FALSE;
    {
        ULONG Allowed = PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDEX_32BIT |
                        PS4_3D_DRAW_VS_INSTANCED | PS4_3D_DRAW_INDIRECT |
                        PS4_3D_DRAW_SO_STATS;
        if (Cmd->GsSo.RasterizedStream != 0xFFFFFFFFUL)
            Allowed |= PS4_3D_DRAW_SCISSOR_ENABLE | PS4_3D_DRAW_FRONT_CCW |
                       PS4_3D_DRAW_WIREFRAME | PS4_3D_DRAW_BLEND_ENABLE |
                       PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE |
                       PS4_3D_DRAW_STENCIL_ENABLE | PS4_3D_DRAW_PS_KILL_ENABLE |
                       PS4_3D_DRAW_DEPTH_CLIP_DISABLE | PS4_3D_DRAW_PS_DEPTH_EXPORT |
                       PS4_3D_DRAW_DUAL_SOURCE_BLEND | PS4_3D_DRAW_PROVOKING_LAST;
        /* Both results have the same address in the record. */
        if (Cmd->GsSo.RasterizedStream != 0xFFFFFFFFUL && !(Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS))
            Allowed |= PS4_3D_DRAW_OCCLUSION;
        if (Cmd->DrawFlags & ~Allowed)
            return FALSE;
    }
    if (
        ((Cmd->DrawFlags & PS4_3D_DRAW_INDEX_32BIT) &&
         !(Cmd->DrawFlags & PS4_3D_DRAW_INDEXED)) ||
        ((Cmd->GsSo.RasterizedStream == 0xFFFFFFFFUL) !=
         (Cmd->Ps.CodeSizeBytes == 0UL)) ||
        /* After tessellation, Ps4WddmValidTessDrawShape checks the DS instead. */
        (!Cmd->GsSo.GeometryPresent && !PS4_WDDM_3D_CMD_HAS_TESS(Cmd) &&
         (Cmd->Vs.PgmRsrc2 & 0x1f20UL) != 0x1f20UL))
        return FALSE;
    for (i = 0; i < 4UL; ++i)
    {
        const PS4_3D_SO_TARGET *Target = &Cmd->GsSo.Targets[i];
        if (Target->Enabled > 1UL)
            return FALSE;
        if (!Target->Enabled)
        {
            if (Target->BufferBytes || Target->StrideBytes || Target->OffsetBytes ||
                (CheckAddresses && (Target->BufferAddress || Target->CursorAddress)) ||
                Cmd->GsSo.Streams[i])
                return FALSE;
            continue;
        }
        if (Cmd->GsSo.Streams[i] >= 4UL ||
            !Target->BufferBytes || (Target->BufferBytes & 3UL) ||
            !Target->StrideBytes || Target->StrideBytes > 2048UL ||
            (Target->StrideBytes & 3UL) || Target->StrideBytes > Target->BufferBytes ||
            (Target->OffsetBytes != PS4_3D_SO_APPEND &&
             ((Target->OffsetBytes & 3UL) || Target->OffsetBytes > Target->BufferBytes)))
            return FALSE;
        ++Active;
    }
    if (!Active)
        return FALSE;
    if (!Cmd->GsSo.GeometryPresent)
        return (!CheckAddresses || (Cmd->GsSo.Geometry.Gs.CodeAddress == 0ULL &&
                                   Cmd->GsSo.Geometry.GsCopyVs.CodeAddress == 0ULL &&
                                   Cmd->GsSo.Geometry.RingAddress == 0ULL)) &&
               Cmd->GsSo.Geometry.Gs.CodeSizeBytes == 0UL &&
               Cmd->GsSo.Geometry.GsCopyVs.CodeSizeBytes == 0UL &&
               Cmd->GsSo.Geometry.RingBytes == 0UL;
    {
        ULONG EsGsBytes, GsVsBytes, RingBytes;
        ULONG InputVertices = Cmd->GsSo.Geometry.InputVertices;
        return (!CheckAddresses ||
                (Cmd->GsSo.Geometry.Gs.CodeAddress != 0ULL &&
                 Cmd->GsSo.Geometry.GsCopyVs.CodeAddress != 0ULL &&
                 Cmd->GsSo.Geometry.RingAddress != 0ULL)) &&
               Cmd->GsSo.Geometry.Gs.CodeSizeBytes != 0UL &&
               Cmd->GsSo.Geometry.GsCopyVs.CodeSizeBytes != 0UL &&
               Ps4WddmGsCopyVsStreamOutput(Cmd->GsSo.Geometry.GsCopyVs.PgmRsrc2) == 1 &&
               InputVertices != 0UL &&
               (!Ps4WddmGsUsesTable(&Cmd->GsSo.Geometry) || Ps4WddmValidBindingMap(&Cmd->GsBindings)) &&
               Ps4WddmGeometryGsTopologyValid(InputVertices, Ps4WddmStageTopology(Cmd)) &&
               Ps4WddmGeometryGsRingSizes(InputVertices,
                   Cmd->GsSo.Geometry.EsItemDwords,
                   Cmd->GsSo.Geometry.GsVertexDwords,
                   Cmd->GsSo.Geometry.MaxVertices,
                   &EsGsBytes, &GsVsBytes, &RingBytes) &&
               Cmd->GsSo.Geometry.RingBytes == RingBytes;
    }
}

static __inline BOOLEAN
Ps4WddmValidSoDraw(const PS4_WDDM_3D_CMD *Cmd)
{
    return Ps4WddmValidSoDrawShape(Cmd, TRUE);
}

static __inline BOOLEAN
Ps4WddmSoHasAppend(const PS4_WDDM_3D_CMD *Cmd)
{
    ULONG i;
    if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
        return Cmd->So.OffsetBytes == PS4_3D_SO_APPEND;
    if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
    {
        for (i = 0; i < 4UL; ++i)
            if (Cmd->SoSlots[i].Enabled && Cmd->SoSlots[i].OffsetBytes == PS4_3D_SO_APPEND)
                return TRUE;
    }
    else if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd))
    {
        for (i = 0; i < 4UL; ++i)
            if (Cmd->GsSo.Targets[i].Enabled && Cmd->GsSo.Targets[i].OffsetBytes == PS4_3D_SO_APPEND)
                return TRUE;
    }
    return FALSE;
}

static __inline BOOLEAN
Ps4WddmSoVertexCount(ULONG CursorBytes, ULONG StartBytes, ULONG LimitBytes, ULONG StrideBytes, ULONG *Count)
{
    ULONG Written;
    if (!StrideBytes || (StrideBytes & 3UL) || (StartBytes & 3UL) ||
        CursorBytes < StartBytes || CursorBytes > LimitBytes)
        return FALSE;
    Written = CursorBytes - StartBytes;
    if (Written % StrideBytes)
        return FALSE;
    *Count = Written / StrideBytes;
    return TRUE;
}

static __inline BOOLEAN
Ps4WddmValidDrawAutoShape(const PS4_WDDM_3D_CMD *Cmd, BOOLEAN CheckAddresses)
{
    return PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd) &&
           Ps4WddmSoTopologyValid(Ps4WddmStageTopology(Cmd)) &&
           Cmd->Vs.CodeSizeBytes != 0UL &&
           (!CheckAddresses || Cmd->Vbs[0].Address != 0ULL) &&
           Cmd->Vbs[0].ByteSize != 0UL &&
           Cmd->Vbs[0].Stride == Cmd->DrawAuto.StrideBytes &&
           Cmd->VertexOrIndexCount == 0UL && Cmd->InstanceCount == 1UL &&
           Cmd->StartVertexOrIndex == 0UL &&
           Cmd->StartInstanceLocation == 0UL && Cmd->BaseVertexLocation == 0 &&
           (Cmd->DrawFlags & (PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDIRECT)) == 0UL &&
           (!CheckAddresses || Cmd->DrawAuto.CursorAddress != 0ULL) &&
           Cmd->DrawAuto.StrideBytes != 0UL &&
           (Cmd->DrawAuto.StrideBytes & 3UL) == 0UL &&
           Cmd->DrawAuto.StrideBytes <= PS4_3D_DRAW_AUTO_MAX_STRIDE &&
           (Cmd->DrawAuto.OffsetBytes & 3UL) == 0UL &&
           Cmd->DrawAuto.OffsetBytes < Cmd->DrawAuto.BufferBytes &&
           Cmd->DrawAuto.BufferBytes - Cmd->DrawAuto.OffsetBytes == Cmd->Vbs[0].ByteSize &&
           Cmd->DrawAuto.Reserved == 0UL;
}

static __inline BOOLEAN
Ps4WddmValidDrawAuto(const PS4_WDDM_3D_CMD *Cmd)
{
    return Ps4WddmValidDrawAutoShape(Cmd, TRUE);
}

static __inline BOOLEAN
Ps4WddmGsSoRasterizes(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) &&
           Cmd->GsSo.RasterizedStream != 0xFFFFFFFFUL;
}

/* The parts of a v15 or v20 record that only the geometry stream-output probe covers. */
static __inline BOOLEAN
Ps4WddmSoNeedsGsProbe(const PS4_WDDM_3D_CMD *Cmd)
{
    return PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) &&
           (Cmd->GsSo.GeometryPresent || Cmd->GsSo.RasterizedStream != 0xFFFFFFFFUL ||
            (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) != 0UL);
}

static __inline BOOLEAN
Ps4WddmSoPatchSpan(
    const PS4_WDDM_3D_CMD *Cmd,
    ULONG RecordOffset,
    ULONG AllocationOffset,
    ULONGLONG *Span)
{
    ULONG i;

    if (Span == NULL)
        return FALSE;
    if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
    {
        if (RecordOffset != PS4_3D_SO_BUFFER_PATCH_OFFSET &&
            RecordOffset != PS4_3D_SO_CURSOR_PATCH_OFFSET)
            return FALSE;
        if (!Ps4WddmValidSoDrawShape(Cmd, FALSE) || (AllocationOffset & 3UL))
            return FALSE;
        *Span = RecordOffset == PS4_3D_SO_BUFFER_PATCH_OFFSET
            ? Cmd->So.BufferBytes : sizeof(ULONG);
        return TRUE;
    }
    if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
    {
        for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
        {
            if (RecordOffset == PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i) ||
                RecordOffset == PS4_3D_SO_SLOTS_CURSOR_PATCH_OFFSET(i))
            {
                if (!Ps4WddmValidSoDrawShape(Cmd, FALSE) || (AllocationOffset & 3UL) ||
                    !Cmd->SoSlots[i].Enabled)
                    return FALSE;
                *Span = RecordOffset == PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i)
                    ? Cmd->SoSlots[i].BufferBytes : sizeof(ULONG);
                return TRUE;
            }
        }
        return FALSE;
    }
    if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd))
    {
        for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
        {
            if (RecordOffset == PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i) ||
                RecordOffset == PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i))
            {
                if (!Ps4WddmValidSoDrawShape(Cmd, FALSE) || (AllocationOffset & 3UL) ||
                    !Cmd->GsSo.Targets[i].Enabled)
                    return FALSE;
                *Span = RecordOffset == PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i)
                    ? Cmd->GsSo.Targets[i].BufferBytes : sizeof(ULONG);
                return TRUE;
            }
        }
        if (Cmd->GsSo.GeometryPresent &&
            RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress))
        {
            *Span = Cmd->GsSo.Geometry.Gs.CodeSizeBytes;
            return TRUE;
        }
        if (Cmd->GsSo.GeometryPresent &&
            RecordOffset ==
                FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.GsCopyVs.CodeAddress))
        {
            *Span = Cmd->GsSo.Geometry.GsCopyVs.CodeSizeBytes;
            return TRUE;
        }
        if (Cmd->GsSo.GeometryPresent &&
            RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.RingAddress))
        {
            *Span = Cmd->GsSo.Geometry.RingBytes;
            return TRUE;
        }
        return FALSE;
    }
    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd) &&
        RecordOffset == PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET)
    {
        if (!Ps4WddmValidDrawAutoShape(Cmd, FALSE) || (AllocationOffset & 3UL))
            return FALSE;
        *Span = sizeof(ULONG);
        return TRUE;
    }
    return FALSE;
}

static __inline BOOLEAN
Ps4WddmSeparateSrvSpan(const PS4_3D_SRV_BINDING *Srv, ULONGLONG *Span)
{
    if (Srv->Flags != 0UL || Srv->Format != PS4_3D_FMT_R8G8B8A8_UNORM ||
        Srv->DepthOrArray != 1UL || Srv->MipLevels != 1UL ||
        Srv->Width == 0UL || Srv->Width > 16384UL ||
        Srv->Height == 0UL || Srv->Height > 16384UL ||
        (Srv->PitchBytes & 3UL) || Srv->PitchBytes < Srv->Width * 4UL ||
        Srv->PitchBytes > 16384UL * 4UL)
        return FALSE;
    *Span = (ULONGLONG)Srv->PitchBytes * Srv->Height;
    return *Span <= Srv->ByteSize;
}

static __inline ULONG
Ps4WddmFloatToClearInteger(float Value, ULONG Bits, BOOLEAN Signed)
{
    const long long Limit = 1LL << (Bits - (Signed ? 1UL : 0UL));
    const long long Min = Signed ? -Limit : 0;
    const long long Max = Limit - 1;
    const double Exact = Value;

    if (Exact != Exact)
        return 0;
    if (Exact <= (double)Min)
        return (ULONG)Min;
    if (Exact >= (double)Max)
        return (ULONG)Max;

    return (ULONG)(long long)Exact;
}

static __inline ULONG
Ps4WddmMsaaResolveBpp(ULONG Format)
{
    switch (Format)
    {
        case PS4_3D_FMT_R8_UNORM:
        case PS4_3D_FMT_R8_SNORM:
        case PS4_3D_FMT_A8_UNORM:
            return 1UL;
        case PS4_3D_FMT_R8G8_UNORM:
        case PS4_3D_FMT_R8G8_SNORM:
        case PS4_3D_FMT_R16_UNORM:
        case PS4_3D_FMT_R16_SNORM:
        case PS4_3D_FMT_R16_FLOAT:
        case PS4_3D_FMT_B5G6R5_UNORM:
            return 2UL;
        case PS4_3D_FMT_R8G8B8A8_UNORM:
        case PS4_3D_FMT_R8G8B8A8_SNORM:
        case PS4_3D_FMT_R8G8B8A8_SRGB:
        case PS4_3D_FMT_B8G8R8A8_UNORM:
        case PS4_3D_FMT_B8G8R8A8_SRGB:
        case PS4_3D_FMT_B8G8R8X8_UNORM:
        case PS4_3D_FMT_R10G10B10A2_UNORM:
        case PS4_3D_FMT_R11G11B10_FLOAT:
        case PS4_3D_FMT_R16G16_UNORM:
        case PS4_3D_FMT_R16G16_SNORM:
        case PS4_3D_FMT_R16G16_FLOAT:
        case PS4_3D_FMT_R32_FLOAT:
            return 4UL;
        case PS4_3D_FMT_R16G16B16A16_UNORM:
        case PS4_3D_FMT_R16G16B16A16_SNORM:
        case PS4_3D_FMT_R16G16B16A16_FLOAT:
        case PS4_3D_FMT_R32G32_FLOAT:
            return 8UL;
        case PS4_3D_FMT_R32G32B32A32_FLOAT:
            return 16UL;
        default:
            return 0UL;
    }
}

/* The width of the integer channels, or 0. The alpha of R10G10B10A2_UINT has 2 bits. */
static __inline ULONG
Ps4WddmIntegerFormatBits(ULONG Format, BOOLEAN *Signed)
{
    *Signed = FALSE;
    switch (Format)
    {
        case PS4_3D_FMT_R8_SINT:
        case PS4_3D_FMT_R8G8_SINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
            *Signed = TRUE;
            return 8UL;
        case PS4_3D_FMT_R8_UINT:
        case PS4_3D_FMT_R8G8_UINT:
        case PS4_3D_FMT_R8G8B8A8_UINT:
            return 8UL;
        case PS4_3D_FMT_R10G10B10A2_UINT:
            return 10UL;
        case PS4_3D_FMT_R16_SINT:
        case PS4_3D_FMT_R16G16_SINT:
        case PS4_3D_FMT_R16G16B16A16_SINT:
            *Signed = TRUE;
            return 16UL;
        case PS4_3D_FMT_R16_UINT:
        case PS4_3D_FMT_R16G16_UINT:
        case PS4_3D_FMT_R16G16B16A16_UINT:
            return 16UL;
        case PS4_3D_FMT_R32_SINT:
        case PS4_3D_FMT_R32G32_SINT:
        case PS4_3D_FMT_R32G32B32A32_SINT:
            *Signed = TRUE;
            return 32UL;
        case PS4_3D_FMT_R32_UINT:
        case PS4_3D_FMT_R32G32_UINT:
        case PS4_3D_FMT_R32G32B32A32_UINT:
            return 32UL;
        default:
            return 0UL;
    }
}

static __inline BOOLEAN
Ps4WddmIsMsaaIntegerFormat(ULONG Format)
{
    BOOLEAN Signed;
    return Ps4WddmIntegerFormatBits(Format, &Signed) != 0UL;
}

/* The color formats that only the GfxMsaaFormatsProbe qualifies. */
static __inline BOOLEAN
Ps4WddmIsMsaaExtendedFormat(ULONG Format)
{
    switch (Format)
    {
        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
            return FALSE;
        case PS4_3D_FMT_A8_UNORM:
        case PS4_3D_FMT_B8G8R8A8_SRGB:
        case PS4_3D_FMT_R8_SNORM:
        case PS4_3D_FMT_R8G8_SNORM:
        case PS4_3D_FMT_R8G8B8A8_SNORM:
        case PS4_3D_FMT_R16_SNORM:
        case PS4_3D_FMT_R16G16_SNORM:
        case PS4_3D_FMT_R16G16B16A16_SNORM:
            return TRUE;
        default:
            return Ps4WddmIsMsaaIntegerFormat(Format);
    }
}

/* The color formats without alpha that only the GfxMsaaOpaqueFormatsProbe qualifies.
 * B8G8R8X8_SRGB is a shader view of a B8G8R8A8_SRGB target. */
static __inline BOOLEAN
Ps4WddmIsMsaaOpaqueFormat(ULONG Format)
{
    return Format == PS4_3D_FMT_B5G6R5_UNORM || Format == PS4_3D_FMT_B8G8R8X8_UNORM ||
           Format == PS4_3D_FMT_B8G8R8X8_SRGB;
}

/* No probe drew these with the center sample pattern. */
static __inline BOOLEAN
Ps4WddmIsMsaaStandardPatternFormat(ULONG Format)
{
    return Format == PS4_3D_FMT_R8G8B8A8_SRGB || Ps4WddmIsMsaaIntegerFormat(Format) ||
           Ps4WddmIsMsaaExtendedFormat(Format) || Ps4WddmIsMsaaOpaqueFormat(Format);
}

static __inline ULONG
Ps4WddmMsaaColorBpp(ULONG Format)
{
    switch (Format)
    {
        case PS4_3D_FMT_R8_UINT:
        case PS4_3D_FMT_R8_SINT:
            return 1UL;
        case PS4_3D_FMT_R8G8_UINT:
        case PS4_3D_FMT_R8G8_SINT:
        case PS4_3D_FMT_R16_UINT:
        case PS4_3D_FMT_R16_SINT:
            return 2UL;
        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
        case PS4_3D_FMT_R10G10B10A2_UINT:
        case PS4_3D_FMT_R16G16_UINT:
        case PS4_3D_FMT_R16G16_SINT:
        case PS4_3D_FMT_R32_UINT:
        case PS4_3D_FMT_R32_SINT:
        case PS4_3D_FMT_B8G8R8X8_SRGB:
            return 4UL;
        case PS4_3D_FMT_R16G16B16A16_UINT:
        case PS4_3D_FMT_R16G16B16A16_SINT:
        case PS4_3D_FMT_R32G32_UINT:
        case PS4_3D_FMT_R32G32_SINT:
            return 8UL;
        case PS4_3D_FMT_R32G32B32A32_UINT:
        case PS4_3D_FMT_R32G32B32A32_SINT:
            return 16UL;
        default:
            return Ps4WddmMsaaResolveBpp(Format); /* D3D defines no resolve for integers. */
    }
}

static __inline BOOLEAN
Ps4WddmIsMsaaColorFormat(ULONG Format)
{
    return Ps4WddmMsaaColorBpp(Format) != 0UL;
}

/* The slices of a view are reservations of AllocationBytes, each rounded up to pages. */
static __inline BOOLEAN
Ps4Gfx7MsaaSrvBytes(const PS4_3D_SRV_BINDING *Srv, ULONG AllocationBytes)
{
    const ULONGLONG PageMask = (1ULL << PS4_GFX7_MSAA_SLICE_PAGE_SHIFT) - 1ULL;

    if (!(Srv->Flags & PS4_3D_SRV_MSAA_ARRAY))
        return Srv->DepthOrArray == 1UL && Srv->ByteSize == AllocationBytes;
    return Srv->DepthOrArray != 0UL && Srv->DepthOrArray <= 2048UL &&
           (((ULONGLONG)AllocationBytes + PageMask) & ~PageMask) * Srv->DepthOrArray == Srv->ByteSize;
}

static __inline BOOLEAN
Ps4Gfx7Rgba8SrvLayout(const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_SRV_BINDING *Srv,
                      PS4_GFX7_MSAA_COLOR_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Out;
    ULONG Log = PS4_3D_SRV_MSAA_LOG(Srv->Flags);
    ULONG Bpp = Ps4WddmMsaaColorBpp(Srv->Format);
    if ((Cmd->Op != PS4_3D_OP_DRAW && Cmd->Op != PS4_3D_OP_DISPATCH) ||
        !(Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_SRV) ||
        (Srv->Flags & ~(PS4_3D_SRV_MSAA_CENTER | PS4_3D_SRV_MSAA_ARRAY)) !=
            (Log << PS4_3D_SRV_MSAA_SHIFT) ||
        (Ps4WddmIsMsaaStandardPatternFormat(Srv->Format) &&
         (Srv->Flags & PS4_3D_SRV_MSAA_CENTER)) ||
        (Log != 2UL && Log != 3UL) ||
        Srv->MipLevels != 1UL ||
        !Ps4Gfx7LiverpoolColorMsaaLayout(Srv->Width, Srv->Height, 1UL << Log, Bpp, &Out) ||
        Srv->PitchBytes != Out.Color.Pitch * Bpp ||
        !Ps4Gfx7MsaaSrvBytes(Srv, Out.AllocationBytes))
        return FALSE;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7ColorSrvPatchSpan(const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_SRV_BINDING *Srv,
                         ULONG AllocationOffset, ULONGLONG *Span)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
    if (!Ps4Gfx7Rgba8SrvLayout(Cmd, Srv, &Layout) ||
        ((Srv->Flags & PS4_3D_SRV_MSAA_ARRAY) &&
         AllocationOffset % (Srv->ByteSize / Srv->DepthOrArray)))
        return FALSE;
    *Span = Srv->ByteSize;
    return TRUE;
}

/* The surface in the first of several slices, and what a shader needs to find the others. */
static __inline BOOLEAN
Ps4Gfx7PlaceMsaaSlices(const PS4_3D_SRV_BINDING *Srv, ULONG SurfaceBytes,
                       ULONGLONG Raw, ULONGLONG *First, ULONG *Metadata)
{
    ULONG Stride;
    ULONGLONG Last, LastBase;

    /* The layout validator has checked a whole number of page-rounded reservations. */
    if (!Srv->DepthOrArray || (Raw & ((1ULL << PS4_GFX7_MSAA_SLICE_PAGE_SHIFT) - 1ULL)) ||
        !Ps4Gfx7PlaceMsaa(Raw, Srv->ByteSize, SurfaceBytes, First))
        return FALSE;
    Stride = Srv->ByteSize / Srv->DepthOrArray;
    Last = Raw + (ULONGLONG)(Srv->DepthOrArray - 1UL) * Stride;
    if (!Ps4Gfx7PlaceMsaa(Last, Stride, SurfaceBytes, &LastBase))
        return FALSE;
    if (Metadata)
        *Metadata |= ((Stride >> PS4_GFX7_MSAA_SLICE_PAGE_SHIFT) << PS4_GFX7_MSAA_SLICE_STRIDE_SHIFT) |
                     ((ULONG)((*First - Raw) >> PS4_GFX7_MSAA_SLICE_PAGE_SHIFT) << PS4_GFX7_MSAA_SLICE_PAD_SHIFT);
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7PlaceColorSrv(const PS4_3D_SRV_BINDING *Srv, const PS4_GFX7_MSAA_COLOR_LAYOUT *Layout,
                    ULONGLONG Raw, ULONGLONG *First, ULONG *Metadata)
{
    if (!(Srv->Flags & PS4_3D_SRV_MSAA_ARRAY))
        return Ps4Gfx7PlaceRgba8Msaa(Raw, Layout->AllocationBytes, Layout, First);
    return Ps4Gfx7PlaceMsaaSlices(Srv, Layout->Bytes, Raw, First, Metadata);
}

static __inline ULONG
Ps4WddmMsaaDepthSrvBpp(ULONG Format)
{
    return Format == PS4_3D_FMT_D16_UNORM ? 2UL :
           Format == PS4_3D_FMT_D32_FLOAT || Format == PS4_3D_FMT_MSAA_D32S8_Z ? 4UL :
           Format == PS4_3D_FMT_MSAA_D32S8_S ? 1UL : 0UL;
}

static __inline BOOLEAN
Ps4WddmIsMsaaD32S8Srv(ULONG Format)
{
    return Format == PS4_3D_FMT_MSAA_D32S8_Z || Format == PS4_3D_FMT_MSAA_D32S8_S;
}

static __inline BOOLEAN
Ps4Gfx7DepthSrvLayout(const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_SRV_BINDING *Srv,
                      PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_DEPTH_LAYOUT Out;
    ULONG Log = PS4_3D_SRV_MSAA_LOG(Srv->Flags);
    ULONG Bpp = Ps4WddmMsaaDepthSrvBpp(Srv->Format);
    BOOLEAN Split = Ps4WddmIsMsaaD32S8Srv(Srv->Format);
    BOOLEAN Stencil = Srv->Format == PS4_3D_FMT_MSAA_D32S8_S;
    if ((Cmd->Op != PS4_3D_OP_DRAW && Cmd->Op != PS4_3D_OP_DISPATCH) ||
        !(Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_SRV) ||
        !Bpp || (Log != 2UL && Log != 3UL) ||
        (Srv->Flags & ~PS4_3D_SRV_MSAA_ARRAY) != (Log << PS4_3D_SRV_MSAA_SHIFT) || Srv->MipLevels != 1UL ||
        !Ps4Gfx7LiverpoolDsvMsaaLayout(Srv->Width, Srv->Height, 1UL << Log, Split ? 4UL : Bpp, Split, &Out) ||
        Srv->PitchBytes != (Stencil ? Out.Stencil.Pitch : Out.Z.Pitch * Bpp) ||
        !Ps4Gfx7MsaaSrvBytes(Srv, Out.AllocationBytes))
        return FALSE;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7PlaceD32S8Srv(ULONGLONG AllocationBase, const PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout,
                     ULONG Format, ULONGLONG *Plane)
{
    ULONGLONG Base;
    if (!Ps4WddmIsMsaaD32S8Srv(Format) || !Layout->StencilOffset ||
        !Ps4Gfx7PlaceMsaa(AllocationBase, Layout->AllocationBytes, Layout->Bytes, &Base))
        return FALSE;
    *Plane = Base + (Format == PS4_3D_FMT_MSAA_D32S8_S ? Layout->StencilOffset : 0UL);
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7DepthSrvPatchSpan(const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_SRV_BINDING *Srv,
                         ULONG AllocationOffset, ULONGLONG *Span)
{
    PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
    if (!Ps4Gfx7DepthSrvLayout(Cmd, Srv, &Layout) ||
        ((Srv->Flags & PS4_3D_SRV_MSAA_ARRAY) ?
         AllocationOffset % (Srv->ByteSize / Srv->DepthOrArray) : AllocationOffset) != 0UL)
        return FALSE;
    *Span = Srv->ByteSize;
    return TRUE;
}

/* The record layouts of a clear or draw that can bind multisampled targets. The other
 * draw layouts add stream output or volume tables, which no driver combines with samples. */
static __inline BOOLEAN
Ps4WddmLayoutTakesMsaa(const PS4_WDDM_3D_CMD *Cmd)
{
    switch (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd))
    {
        case PS4_WDDM_3D_CMD_VERSION:
            return TRUE;
        case PS4_WDDM_3D_CMD_VERSION_TESS:
        case PS4_WDDM_3D_CMD_VERSION_MRT:
        case PS4_WDDM_3D_CMD_VERSION_TESS_MRT:
            return Cmd->Op == PS4_3D_OP_DRAW;
        case PS4_WDDM_3D_CMD_VERSION_POINT_GS:
        case PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS:
        case PS4_WDDM_3D_CMD_VERSION_TESS_GS:
        case PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT:
        case PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT:
            return Cmd->Op == PS4_3D_OP_DRAW && Ps4WddmLayers(Cmd) == 1UL;
        default:
            return FALSE;
    }
}

/* D24S8 has the storage of D32S8, as it does without samples. */
static __inline BOOLEAN
Ps4WddmIsMsaaDepthFormat(ULONG Format)
{
    return Format == PS4_3D_FMT_D16_UNORM || Format == PS4_3D_FMT_D32_FLOAT || Ps4WddmDsvHasStencil(Format);
}

static __inline BOOLEAN
Ps4Gfx7DsvMsaaLayout(const PS4_WDDM_3D_CMD *Cmd, PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_DEPTH_LAYOUT Out;
    ULONG Bpp = Cmd->DsvFormat == PS4_3D_FMT_D16_UNORM ? 2UL : 4UL;
    if (!PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) ||
        !Ps4WddmLayoutTakesMsaa(Cmd) ||
        (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES) ||
        !Ps4WddmIsMsaaDepthFormat(Cmd->DsvFormat) ||
        !Ps4Gfx7LiverpoolDsvMsaaLayout(Cmd->DsvWidth, Cmd->DsvHeight, Cmd->RtvSampleCount, Bpp,
                                      Ps4WddmDsvHasStencil(Cmd->DsvFormat) != 0, &Out) ||
        Cmd->DsvPitchBytes != Out.Z.Pitch * Bpp)
        return FALSE;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7DsvMsaaCopyLayout(const PS4_WDDM_3D_CMD *Cmd, PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_DEPTH_LAYOUT Out;
    ULONG Bpp = Cmd->CopyFormat == PS4_3D_FMT_D16_UNORM ? 2UL : 4UL;
    if (Cmd->Op != PS4_3D_OP_COPY_MSAA_RGBA8 || !Ps4WddmIsMsaaDepthFormat(Cmd->CopyFormat) ||
        Cmd->SrcWidth != Cmd->DstWidth || Cmd->SrcHeight != Cmd->DstHeight ||
        Cmd->SrcPitchBytes != Cmd->DstPitchBytes ||
        !Ps4Gfx7LiverpoolDsvMsaaLayout(Cmd->SrcWidth, Cmd->SrcHeight, Cmd->CopyBpp, Bpp,
                                      Ps4WddmDsvHasStencil(Cmd->CopyFormat) != 0, &Out) ||
        Cmd->SrcPitchBytes != Out.Z.Pitch * Bpp)
        return FALSE;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7MsaaTargetLayout(const PS4_WDDM_3D_CMD *Cmd, ULONG Format, ULONG Width, ULONG Height,
                        ULONG PitchBytes, PS4_GFX7_MSAA_COLOR_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Out;
    ULONG Bpp = Ps4WddmMsaaColorBpp(Format);
    if (!PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) ||
        !Ps4WddmLayoutTakesMsaa(Cmd) ||
        (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES) ||
        (Ps4WddmIsMsaaStandardPatternFormat(Format) &&
         (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER)) ||
        !Ps4Gfx7LiverpoolColorMsaaLayout(Width, Height, Cmd->RtvSampleCount, Bpp, &Out) ||
        PitchBytes != Out.Color.Pitch * Bpp)
        return FALSE;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7Rgba8TargetLayout(const PS4_WDDM_3D_CMD *Cmd, PS4_GFX7_MSAA_COLOR_LAYOUT *Layout)
{
    return Ps4Gfx7MsaaTargetLayout(Cmd, Cmd->RtvFormat, Cmd->RtvWidth, Cmd->RtvHeight,
                                   Cmd->RtvPitchBytes, Layout);
}

static __inline BOOLEAN
Ps4Gfx7Rgba8TransferLayout(const PS4_WDDM_3D_CMD *Cmd, PS4_GFX7_MSAA_COLOR_LAYOUT *Layout, ULONGLONG *DstSize)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Out;
    ULONG Bpp = Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 ? Ps4WddmMsaaResolveBpp(Cmd->CopyFormat) :
                                                   Ps4WddmMsaaColorBpp(Cmd->CopyFormat);
    if ((Cmd->Op != PS4_3D_OP_RESOLVE_RGBA8 && Cmd->Op != PS4_3D_OP_COPY_MSAA_RGBA8) ||
        Cmd->SrcWidth != Cmd->DstWidth || Cmd->SrcHeight != Cmd->DstHeight ||
        !Ps4Gfx7LiverpoolColorMsaaLayout(Cmd->SrcWidth, Cmd->SrcHeight, Cmd->CopyBpp, Bpp, &Out) ||
        Cmd->SrcPitchBytes != Out.Color.Pitch * Bpp)
        return FALSE;
    if (Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        if (Cmd->DstPitchBytes != Cmd->SrcPitchBytes)
            return FALSE;
        *DstSize = Out.AllocationBytes;
    }
    else
    {
        if (Cmd->DstPitchBytes < Cmd->DstWidth * Bpp || Cmd->DstPitchBytes > 16384UL * Bpp ||
            (Cmd->DstPitchBytes & (Bpp - 1UL)))
            return FALSE;
        *DstSize = (ULONGLONG)Cmd->DstHeight * Cmd->DstPitchBytes;
    }
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7MsaaTransferSpans(const PS4_WDDM_3D_CMD *Cmd, ULONGLONG *SrcSize, ULONGLONG *DstSize)
{
    if (Ps4WddmIsMsaaDepthFormat(Cmd->CopyFormat))
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
        if (!Ps4Gfx7DsvMsaaCopyLayout(Cmd, &Layout))
            return FALSE;
        *SrcSize = *DstSize = Layout.AllocationBytes;
    }
    else
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
        if (!Ps4Gfx7Rgba8TransferLayout(Cmd, &Layout, DstSize))
            return FALSE;
        *SrcSize = Layout.AllocationBytes;
    }
    return TRUE;
}

#define PS4_3D_MRT_PATCH_OFFSET(Index) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, Mrt.Rtvs) + (Index) * sizeof(PS4_3D_RTV_BINDING) + \
     FIELD_OFFSET(PS4_3D_RTV_BINDING, Address))
#define PS4_3D_GS_MRT_PATCH_OFFSET(Index) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, GsMrt.Mrt.Rtvs) + (Index) * sizeof(PS4_3D_RTV_BINDING) + \
     FIELD_OFFSET(PS4_3D_RTV_BINDING, Address))

static __inline ULONG
Ps4WddmMrtPatchOffset(const PS4_WDDM_3D_CMD *Cmd, ULONG Index)
{
    return (ULONG)(PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd)
        ? PS4_3D_GS_MRT_PATCH_OFFSET(Index) : PS4_3D_MRT_PATCH_OFFSET(Index));
}

#define PS4_3D_CS_COUNTER_PATCH_OFFSET(Index) \
    (FIELD_OFFSET(PS4_WDDM_3D_CMD, CsCounters.Addresses) + (Index) * sizeof(ULONGLONG))

typedef struct _PS4_3D_COPY_RECT
{
    ULONGLONG SrcStart, DstStart, SrcEnd, DstEnd; /* Relative to the allocation base. */
    ULONG RowBytes;
} PS4_3D_COPY_RECT;

static __inline BOOLEAN
Ps4WddmCopyRectLayout(const PS4_WDDM_3D_CMD *Cmd, PS4_3D_COPY_RECT *Out)
{
    const ULONG Width = Cmd->CopyWidth, Height = Cmd->CopyHeight, Bpp = Cmd->CopyBpp;
    const ULONGLONG RowBytes = (ULONGLONG)Width * Bpp;
    ULONG SrcX, SrcY, DstX, DstY;

    if (!Width || !Height || (Bpp != 1UL && Bpp != 2UL && Bpp != 4UL && Bpp != 8UL && Bpp != 12UL && Bpp != 16UL) ||
        Cmd->SrcX < 0 || Cmd->SrcY < 0 || Cmd->DstX < 0 || Cmd->DstY < 0)
        return FALSE;
    SrcX = (ULONG)Cmd->SrcX; SrcY = (ULONG)Cmd->SrcY;
    DstX = (ULONG)Cmd->DstX; DstY = (ULONG)Cmd->DstY;
    if ((ULONGLONG)SrcX + Width > Cmd->SrcWidth || (ULONGLONG)SrcY + Height > Cmd->SrcHeight ||
        (ULONGLONG)DstX + Width > Cmd->DstWidth || (ULONGLONG)DstY + Height > Cmd->DstHeight ||
        (ULONGLONG)Cmd->SrcWidth * Bpp > Cmd->SrcPitchBytes ||
        (ULONGLONG)Cmd->DstWidth * Bpp > Cmd->DstPitchBytes)
        return FALSE;
    Out->RowBytes = (ULONG)RowBytes;
    Out->SrcStart = (ULONGLONG)SrcY * Cmd->SrcPitchBytes + (ULONGLONG)SrcX * Bpp;
    Out->DstStart = (ULONGLONG)DstY * Cmd->DstPitchBytes + (ULONGLONG)DstX * Bpp;
    Out->SrcEnd = Out->SrcStart + (ULONGLONG)(Height - 1UL) * Cmd->SrcPitchBytes + RowBytes;
    Out->DstEnd = Out->DstStart + (ULONGLONG)(Height - 1UL) * Cmd->DstPitchBytes + RowBytes;
    return TRUE;
}

#ifdef __cplusplus
}
#endif
