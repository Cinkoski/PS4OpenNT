/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD GFX7 / GCN 1.1 (Sea Islands / Liverpool) native 3D graphics
 *              pipeline, compute shader dispatcher, and hardware rasterizer test
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>
#include <windef.h>
#include <dispmprt.h>
#include <ps4/ps4gpu_uapi.h>
#include <ps4/ps4_wddm_3d.h>
#include "ps4_gmc7.h"
#include "ps4_gfx7.h"
#include "ps4_sdma.h"

#define PS4_GFX3D_RING_SLOTS        16UL
#define PS4_WDDM_BORDER_TABLE_ALIGN 256UL
#define PS4_WDDM_BORDER_TABLE_BYTES 2560UL /* 16 sampler border entries for VS/PS/CS/GS/HS/DS. */
#define PS4_GFX3D_IB_SLOT_BYTES     65536UL
#define PS4_GFX3D_VBO_SLOT_BYTES    4096UL
#define PS4_GFX3D_IB_BYTES          (PS4_GFX3D_RING_SLOTS * PS4_GFX3D_IB_SLOT_BYTES)
#define PS4_GFX3D_VBO_BYTES         (PS4_GFX3D_RING_SLOTS * PS4_GFX3D_VBO_SLOT_BYTES) /* 64 KiB (16 x 4 KiB VBO slots) */
#define PS4_GFX3D_SHADER_BO_BYTES   (16UL * 1024UL) /* 16 KiB GCN 1.1 shader code BO */

typedef struct _PS4_GFX3D_STATE
{
    PPS4_GMC7_STATE Gmc;
    PPS4_GFX7_STATE Gfx;
    PPS4_SDMA_STATE Sdma;
    BOOLEAN         Initialized;
    volatile LONG   BaseStateInitialized;
    volatile LONG   WddmNeedsClearState;
    KMUTEX          Lock;
    KMUTEX          SmokeLock;

    /* Persistent GTT allocations for shaders, ring-buffered IB slots, and VBO slots */
    PS4_GPU_ALLOC   ShaderBo;
    ULONGLONG       VsColorMcAddr;
    ULONGLONG       PsColorMcAddr;
    ULONGLONG       VsTexMcAddr;
    ULONGLONG       PsTexMcAddr;
    ULONGLONG       CsMadMcAddr;
    ULONGLONG       VsColorMvpMcAddr;
    ULONGLONG       VsTexMvpMcAddr;
    ULONGLONG       CsClearRawMcAddr;
    ULONGLONG       CsClearTypedBufMcAddr;
    ULONGLONG       CsClearImgMcAddr;
    ULONGLONG       CsClearImgDaMcAddr;
    ULONGLONG       CsClearImg1dDaMcAddr;

    PS4_GPU_ALLOC   IbBo;
    PS4_GPU_ALLOC   VboBo;
    PS4_GPU_ALLOC   ResolveProbeBo; /* Retained on fence timeout until shutdown. */
    PS4_GPU_ALLOC   PointGsProbeBo;
    PS4_GPU_ALLOC   CompiledTessProbeBo;
    PS4_GPU_ALLOC   SmokeRenderBo;
    PS4_GPU_ALLOC   SmokeSrcBo;
    PS4_GPU_ALLOC   SmokeDstBo;
    BOOLEAN         AdvancedProbePending;
    ULONG           NextSlot;
    ULONGLONG       SlotFence[PS4_GFX3D_RING_SLOTS];
    BOOLEAN         SlotIsCompute[PS4_GFX3D_RING_SLOTS];

    /* Boot sanity check results & counters */
    NTSTATUS        RenderTestStatus;
    NTSTATUS        ComputeTestStatus;
    BOOLEAN         PipelineStatsProbePassed;
    BOOLEAN         DrawPredicateProbePassed;
    BOOLEAN         MsaaResolveProbePassed;
    BOOLEAN         ExperimentalMsaaArrayEnabled;
    BOOLEAN         MsaaSrgbProbePassed;
    BOOLEAN         MsaaIntegerProbePassed;
    BOOLEAN         MsaaDepthProbePassed;
    BOOLEAN         MsaaDepthSrvProbePassed;
    BOOLEAN         MsaaD16SrvProbePassed;
    BOOLEAN         MsaaD32S8SrvsProbePassed;
    BOOLEAN         DispatchPredicateProbePassed;
    BOOLEAN         ResourcePredicateProbePassed;
    BOOLEAN         LinearCopyPredicateProbePassed;
    BOOLEAN         RectCopyPredicateProbePassed;
    BOOLEAN         SeparateVsSrvsProbePassed;
    BOOLEAN         ExperimentalPsUavsEnabled;
    BOOLEAN         CompiledVsSoProbePassed;
    BOOLEAN         MultiSlotSoProbePassed; /* Remains false until four-base GFX7 qualification exists. */
    BOOLEAN         GsSoProbePassed; /* False until copy-VS/raster-stream contract is probed. */
    BOOLEAN         DrawAutoProbePassed;
    /* Set only by an eventual line/triangle/adjacency/instance HW probe.
     * The point-GS probe does not qualify P43D v14. */
    BOOLEAN         GeometryGsProbePassed;
    BOOLEAN         ResourceMinLodTestEnabled;
    ULONG           ExperimentalTimestampHz;
    ULONG           RenderTestDurationUs;
    ULONG           ComputeTestDurationUs;
    ULONG           TestCornerPixel;
    ULONG           TestCenterPixel;
    ULONG           ComputeTestErrors;
    ULONG           ComputeTestElements;
    ULONGLONG       RenderTestFence;
    ULONGLONG       ComputeTestFence;

    volatile LONG64 DrawCount;
    volatile LONG64 ClearCount;
    volatile LONG64 ComputeCount;
} PS4_GFX3D_STATE, *PPS4_GFX3D_STATE;

static __inline BOOLEAN
Ps4Gfx3dMsaaFormatQualified(const PS4_GFX3D_STATE *Gfx3d, ULONG Format)
{
    switch (Format)
    {
        case PS4_3D_FMT_R8G8B8A8_SRGB:
            return Gfx3d->MsaaSrgbProbePassed;
        case PS4_3D_FMT_B8G8R8A8_SRGB:
            return FALSE;
        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
            return Gfx3d->MsaaIntegerProbePassed;
        default:
            return TRUE;
    }
}

static __inline BOOLEAN
Ps4Gfx3dMsaaSrvFormatQualified(
    const PS4_GFX3D_STATE *Gfx3d,
    ULONG Format)
{
    if (Ps4WddmIsMsaaD32S8Srv(Format))
        return Gfx3d->MsaaD32S8SrvsProbePassed;
    if (Format == PS4_3D_FMT_D16_UNORM)
        return Gfx3d->MsaaD16SrvProbePassed;
    if (Format == PS4_3D_FMT_D32_FLOAT)
        return Gfx3d->MsaaDepthSrvProbePassed;
    return Ps4Gfx3dMsaaFormatQualified(Gfx3d, Format);
}

NTSTATUS
Ps4Gfx3dInit(
    _Out_ PPS4_GFX3D_STATE Gfx3d,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma);

VOID
Ps4Gfx3dShutdown(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

/* Clear a 32-bit BGRA/ARGB linear VRAM render target */
NTSTATUS
Ps4Gfx3dClear(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONGLONG TargetMcAddr,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ ULONG ArgbColor,
    _In_ BOOLEAN WaitIdle,
    _Out_opt_ PULONGLONG OutFence);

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
    _Out_opt_ PULONGLONG OutFence);

/* Draw colored or textured triangles via real GCN 1.1 VS+PS on GFX Ring 0 */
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
    _Out_opt_ PULONG OutDurationUs);

/* Draw up to PS4GPU_GFX3D_MAX_BO_VERTICES directly from a GPU-mapped vertex BO */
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
    _Out_opt_ PULONG OutDurationUs);

typedef struct _PS4_GFX3D_DRAW_PARAMS
{
    ULONGLONG             TargetMcAddr;
    ULONG                 Width;
    ULONG                 Height;
    ULONG                 PitchPixels;
    ULONGLONG             TextureMcAddr;
    ULONG                 TextureWidth;
    ULONG                 TextureHeight;
    ULONG                 TexturePitchPixels;
    const PS4GPU_VERTEX  *InlineVertices;
    ULONGLONG             ExternalVertexMcAddr;
    ULONG                 VertexCount;
    ULONG                 ClearColorArgb;
    ULONG                 Flags;
    const float          *MvpMatrix16;
    LONG                  ViewportX;
    LONG                  ViewportY;
    ULONG                 ViewportWidth;
    ULONG                 ViewportHeight;
    ULONG                 ScissorX;
    ULONG                 ScissorY;
    ULONG                 ScissorWidth;
    ULONG                 ScissorHeight;
    ULONG                 ColorMask;
    ULONGLONG             WaitMemGpuAddr;
    ULONG                 WaitMemRef;
} PS4_GFX3D_DRAW_PARAMS, *PPS4_GFX3D_DRAW_PARAMS;

/* Extended 3D draw v2 with hardware viewport, scissor, Y_UP, color mask, sampler flags, and clear-only */
NTSTATUS
Ps4Gfx3dDrawEx2(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_GFX3D_DRAW_PARAMS *Params,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs);

/* Extended BO-backed 3D draw with optional GPU-side 4x4 column-major MVP matrix */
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
    _Out_opt_ PULONG OutDurationUs);

/* Mark cached GFX3D base state dirty (e.g. after raw user GFX CS submission) */
VOID
Ps4Gfx3dInvalidateState(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

/* A nonzero OutFence identifies published work even on failure; OutIsCompute
 * identifies its ring. */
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
    _Out_opt_ PBOOLEAN OutIsCompute);

/* Internal hardware 3D Gouraud triangle rasterization + compute sanity check */
NTSTATUS
Ps4Gfx3dSmokeTest(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _Out_opt_ PPS4GPU_ESCAPE_GFX3D_TEST OutReport);

NTSTATUS
Ps4Gfx3dProbeTimestamp(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG ExpectedHz);

NTSTATUS
Ps4Gfx3dProbeMsaaResolve(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestSrgb,
    _In_ BOOLEAN TestIntegerClear);

NTSTATUS
Ps4Gfx3dProbeMsaaArray(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestFmask,
    _In_ BOOLEAN TestRtv);

NTSTATUS
Ps4Gfx3dProbeMsaaRaster(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestFmask,
    _In_ BOOLEAN TestDepth,
    _In_ BOOLEAN TestSrgb);

NTSTATUS
Ps4Gfx3dProbeMsaaDepth(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN TestZ24);

NTSTATUS
Ps4Gfx3dProbeMsaaDepthSrv(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG DsvFormat);

NTSTATUS
Ps4Gfx3dProbeDrawAuto(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbeVsStreamOutput(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN Compiled);

NTSTATUS
Ps4Gfx3dProbeSeparateVsSrvs(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbeExtendedBindings(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbeVolumeSampling(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbeStreamOutputCounters(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbeConditionalExecution(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbeOcclusionReduction(
    _Inout_ PPS4_GFX3D_STATE Gfx3d);

NTSTATUS
Ps4Gfx3dProbePredicatedResource(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ ULONG Op);

NTSTATUS
Ps4Gfx3dProbePipelineStats(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ BOOLEAN Predicated);

typedef struct _PS4_WDDM_3D_MRT
{
    ULONG ExportMask;
    PS4GPU_MRT_TARGET Rtvs[PS4GPU_MRT_MAX_TARGETS - 1UL]; /* Resolved GPU MC addresses. */
} PS4_WDDM_3D_MRT, *PPS4_WDDM_3D_MRT;

typedef struct _PS4_GFX7_MSAA_DEPTH
{
    PS4_GFX7_MSAA_PLANE Z, Stencil;
    ULONG DepthInfo, ZInfo, StencilInfo, ZTileIndex;
} PS4_GFX7_MSAA_DEPTH;

/* Pre-translated GPU MC addresses corresponding to PS4_WDDM_3D_CMD address slots */
typedef struct _PS4_GFX7_MSAA_DRAW_PROBE
{
    ULONGLONG Fmask, Cmask;
    ULONGLONG Stencil;
    const PS4_GFX7_MSAA_DEPTH *Depth;
    ULONG Samples, Mask;
    ULONG ColorRows, FmaskPitch, FmaskRows;
    BOOLEAN PerSample;
    BOOLEAN Center;
    ULONG FirstSlice, CmaskSliceTileMax;
} PS4_GFX7_MSAA_DRAW_PROBE;

BOOLEAN
Ps4Gfx3dPlaceMsaaColor(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_GFX7_MSAA_COLOR_LAYOUT *Layout,
    _In_ ULONGLONG AllocationBase,
    _Out_ PULONGLONG Rtv,
    _Out_ PS4_GFX7_MSAA_DRAW_PROBE *Target);

BOOLEAN
Ps4Gfx3dPlaceMsaaDepth(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout,
    _In_ ULONGLONG AllocationBase,
    _Out_ PULONGLONG Dsv,
    _Out_ PS4_GFX7_MSAA_DEPTH *Depth,
    _Inout_ PS4_GFX7_MSAA_DRAW_PROBE *Target);

typedef struct _PS4_WDDM_3D_ADDRS
{
    ULONGLONG   Rtv;
    ULONGLONG   Dsv;
    ULONGLONG   Src;
    ULONGLONG   Dst;
    ULONGLONG   Predicate;
    ULONGLONG   ProbeDrawAutoCounter; /* Private boot probe; never set by WDDM. */
    ULONGLONG   DrawAutoCursor;
    const struct _PS4_GFX7_TESS_TRI_BACKING *ProbeTessTri; /* Never set by WDDM. */
    const struct _PS4_GFX7_ADVANCED_PROBE *ProbeAdvanced; /* Never set by WDDM. */
    ULONG       ProbeVsSoPass;       /* Private boot probe: 1 = set offset, 2 = append. */
    BOOLEAN     ProbeVsSoCompiled;   /* Private probe uses the DXBC-compiled VS. */
    ULONGLONG   SoBuffers[4], SoCursors[4];
    BOOLEAN     ProbeSeparateVsSrvs; /* Private boot probe; never set by WDDM. */
    BOOLEAN     ProbeMsaaIntegerClear;
    const PS4_GFX7_MSAA_DRAW_PROBE *ProbeMsaa;
    ULONGLONG   Ib;
    ULONGLONG   Indirect;
    ULONGLONG   VsCode;
    ULONGLONG   TessLsCode, TessHsCode, TessDsCode, TessRing;
    ULONGLONG   GsCode;
    ULONGLONG   GsCopyVsCode;
    ULONGLONG   PointGsRing;
    ULONGLONG   PsCode;
    ULONGLONG   CsCode;
    ULONGLONG   Vbs[PS4_3D_MAX_WDDM_VBS];
    ULONGLONG   VsCbs[PS4_3D_MAX_VS_CBS];
    ULONGLONG   PsCbs[PS4_3D_MAX_PS_CBS];
    ULONGLONG   PsSrvs[PS4_3D_MAX_PS_SRVS];
    ULONGLONG   CsUavs[PS4_3D_MAX_CS_UAVS];
    ULONGLONG   CsCounters[PS4_3D_MAX_CS_UAVS];
    ULONGLONG   VsSrvs[PS4_3D_MAX_VS_SRVS];
    ULONGLONG   GsCbs[PS4_3D_MAX_PS_CBS];
    ULONGLONG   GsSrvs[PS4_3D_MAX_PS_SRVS];
    ULONGLONG   HsCbs[PS4_3D_MAX_PS_CBS];
    ULONGLONG   HsSrvs[PS4_3D_MAX_PS_SRVS];
    ULONGLONG   DsCbs[PS4_3D_MAX_PS_CBS];
    ULONGLONG   DsSrvs[PS4_3D_MAX_PS_SRVS];
    const PS4_WDDM_3D_MRT *Mrt;
    ULONG       NativeMip2dMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       MsaaSrvMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       VsNativeMip2dMask[(PS4_3D_MAX_VS_SRVS + 31UL) / 32UL];
    ULONG       VsMsaaSrvMask[(PS4_3D_MAX_VS_SRVS + 31UL) / 32UL];
    ULONG       GsNativeMip2dMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       GsMsaaSrvMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       HsNativeMip2dMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       HsMsaaSrvMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       DsNativeMip2dMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
    ULONG       DsMsaaSrvMask[(PS4_3D_MAX_PS_SRVS + 31UL) / 32UL];
} PS4_WDDM_3D_ADDRS, *PPS4_WDDM_3D_ADDRS;

static __inline VOID
Ps4WddmSrvMaskSet(PULONG Mask, ULONG Slot)
{
    Mask[Slot >> 5] |= 1UL << (Slot & 31UL);
}

static __inline BOOLEAN
Ps4WddmSrvMaskTest(const ULONG *Mask, ULONG Slot)
{
    return (Mask[Slot >> 5] & (1UL << (Slot & 31UL))) != 0UL;
}

static __inline BOOLEAN
Ps4WddmSrvMaskAny(const ULONG *Mask)
{
    ULONG i;
    for (i = 0; i < (PS4_3D_MAX_PS_SRVS + 31UL) / 32UL; ++i)
        if (Mask[i] != 0UL)
            return TRUE;
    return FALSE;
}

/* Private, unwired probe. Caller owns exclusive graphics use and keeps the
 * replacement rings resident and the device state alive through retirement.
 * On timeout, do not resume other graphics work until retirement or device reset. */
NTSTATUS
Ps4Gfx3dBuildTessTriProbeIb(PPS4_GFX3D_STATE Gfx3d, struct _PS4_GFX7_TESS_TRI_BACKING *Backing,
                           ULONGLONG ReplacementMc, ULONG ReplacementDwords, ULONG ReplacementOffchip,
                           PULONG IbDwords);

NTSTATUS
Ps4Gfx3dRunTessTriProbe(PPS4_GFX3D_STATE Gfx3d, struct _PS4_GFX7_TESS_TRI_BACKING *Backing,
                       ULONGLONG ReplacementMc, ULONG ReplacementDwords, ULONG ReplacementOffchip,
                       PULONGLONG Fence, PULONGLONG Samples);

NTSTATUS
Ps4Gfx3dRetireTessTriProbe(PPS4_GFX3D_STATE Gfx3d, struct _PS4_GFX7_TESS_TRI_BACKING *Backing,
                          PULONGLONG Samples);

NTSTATUS
Ps4Gfx3dProbeAdvancedRaster(PPS4_GFX3D_STATE Gfx3d, BOOLEAN Tessellate);

/* Slot memory layout inside each GTT IB slot passed to Ps4Gfx3dBuildWddmCmdIb */
#define PS4_WDDM_3D_SLOT_VS_TBL_OFF         0x000UL
#define PS4_WDDM_3D_SLOT_PS_TBL_OFF         0x300UL
#define PS4_WDDM_3D_SLOT_PS_UAV_OFF         (PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_UAV_TBL_OFFSET)
#define PS4_WDDM_3D_SLOT_SCRATCH_OFF        0xA00UL /* 256B scratch vertices */
#define PS4_WDDM_3D_SLOT_CS_TBL_OFF         0x000UL
#define PS4_WDDM_3D_SLOT_VOLUME_DATA_OFF    (PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_VOLUME_OFFSET)
#define PS4_WDDM_3D_SLOT_IB_OFF             0x1A00UL /* PM4 after all descriptor overlays */
#define PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF      0x1A00UL /* PM4 for P43D v7 */
#define PS4_WDDM_3D_SLOT_PS_UAV_IB_OFF      0x1A00UL /* PM4 for P43D v10 */
#define PS4_WDDM_3D_SLOT_VOLUME_IB_OFF      0x1A00UL /* PM4 after volume + extended VB data */
#define PS4_WDDM_3D_SLOT_FULL_VS_SRV_OFF    PS4_3D_FULL_VS_SRV_TABLE_OFFSET
#define PS4_WDDM_3D_FULL_SRV_STAGE_BYTES    PS4_3D_FULL_SRV_STAGE_BYTES
#define PS4_WDDM_3D_SLOT_FULL_PS_SRV_OFF    PS4_3D_FULL_PS_SRV_TABLE_OFFSET
#define PS4_WDDM_3D_ADV_STAGE_TABLE_BYTES   0x1C00UL
#define PS4_WDDM_3D_ADV_SRV_OFFSET          0x0400UL
#define PS4_WDDM_3D_ADV_DIM_OFFSET          0x1400UL
#define PS4_WDDM_3D_SLOT_GS_TBL_OFF         0x5000UL
#define PS4_WDDM_3D_SLOT_HS_TBL_OFF         0x6C00UL
#define PS4_WDDM_3D_SLOT_DS_TBL_OFF         0x8800UL
#define PS4_WDDM_3D_SLOT_FULL_IB_OFF        0xA400UL
#define PS4_WDDM_3D_SLOT_MIN_BYTES          0x700UL

static __inline VOID
Ps4Gfx3dResetVsDrawTable(PULONG Table)
{
    ULONG i;
    ULONG ExtendedEnd = PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET / sizeof(ULONG) +
                        PS4_3D_EXTENDED_VBS;

    for (i = 0; i < PS4_3D_VS_TBL_SIZE / sizeof(ULONG); ++i)
        Table[i] = 0UL;
    for (i = PS4_3D_VS_TBL_VB_EXT_OFFSET / sizeof(ULONG); i < ExtendedEnd; ++i)
        Table[i] = 0UL;
}

static __inline BOOLEAN
Ps4Gfx3dHasSoTarget(_In_ const PS4_WDDM_3D_ADDRS *Addrs)
{
    ULONG i;

    if (Addrs == NULL)
        return FALSE;
    for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
        if (Addrs->SoBuffers[i] != 0ULL && Addrs->SoCursors[i] != 0ULL)
            return TRUE;
    return FALSE;
}

ULONG
Ps4Gfx3dFormatBytesPerPixel(
    _In_ ULONG Format);

BOOLEAN
Ps4Gfx3dMrtColorSpan(
    _In_ ULONG Format,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _Out_ PULONGLONG Span);

BOOLEAN
Ps4Gfx3dVolumeBlitSpans(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PULONGLONG SrcBytes,
    _Out_ PULONGLONG DstBytes);

BOOLEAN
Ps4Gfx3dBcTiledSrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes);

BOOLEAN
Ps4Gfx3dStencilSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes);

BOOLEAN
Ps4Gfx3dNativeMip2dSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes);

BOOLEAN
Ps4Gfx3dVolumeSrvSpan(
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG Bytes);

BOOLEAN
Ps4Gfx3dFormatIsBlockCompressed(
    _In_ ULONG Format);

/* DISPATCH_LEVEL-safe, zero-allocation, zero-blocking programmable GFX7 PM4 builder */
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
    _Out_ PULONG OutIbDwords);

/* Private MSAA builder. Sample == MAXULONG selects resolve; otherwise read that sample. */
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
    _Out_ PULONG IbDwords);

/* PASSIVE_LEVEL escape helper executing a programmable PS4_WDDM_3D_CMD via Gfx3d IB ring */
NTSTATUS
Ps4Gfx3dExecWddmCmd(
    _Inout_ PPS4_GFX3D_STATE Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_WDDM_3D_ADDRS *Addrs,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _In_ BOOLEAN WaitIdle,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs);
