/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal structures, constants, and helpers for ps4d3d11.dll
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <d3dkmthk.h>
#include <d3dumddi.h>
#include <dxgiddi.h>
#include <d3d10umddi.h>
#include <ps4/softgpu_2d_shared.h>
#include <ps4/ps4_wddm_3d.h>
#include <ps4/ps4kmt.h>
#include <ps4/ps4uvd_dxva.h>
#include "dxbc_gcn.h"
#include "fl11_policy.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS4_D3D11_SHARED_DESC_MAGIC     0x52533450UL /* 'P4SR' */
#define PS4_D3D11_SHARED_DESC_VERSION   1UL
/* The mip layout of the texture unit. A UMD that does not know it must not open the resource. */
#define PS4_D3D11_SHARED_DESC_VERSION_NATIVE_MIPS 2UL

/* Every buffer may have DYNAMIC_RING_SIZE rename slots. It gets more, up to MAX_SLOTS, only
 * while its slots fit into MAX_BYTES and those of the device beyond the first ones into
 * DEVICE_BYTES: the WDDM memory segment has just 192 MiB for everything. */
#define PS4_D3D11_DYNAMIC_RING_SIZE     4U
#define PS4_D3D11_DYNAMIC_RING_MAX_SLOTS 256U
#define PS4_D3D11_DYNAMIC_RING_MAX_BYTES (4U * 1024U * 1024U)
#define PS4_D3D11_DYNAMIC_DEVICE_BYTES  (32U * 1024U * 1024U)
/* A dynamic texture may be renamed up to this size. Beyond SMALL, DEVICE_BYTES counts every
 * slot of a texture that it gets in addition to its own allocation. */
#define PS4_D3D11_DYNAMIC_TEXTURE_BYTES (8U * 1024U * 1024U)
#define PS4_D3D11_DYNAMIC_TEXTURE_SMALL (1U * 1024U * 1024U)
/* Memory for updates that the GPU copies because it still uses the target. */
#define PS4_D3D11_UPLOAD_CHUNKS         8U
#define PS4_D3D11_UPLOAD_CHUNK_BYTES    (1U * 1024U * 1024U)
#define PS4_D3D11_UPLOAD_MAX_BYTES      (16U * 1024U * 1024U)
#define PS4_D3D11_UPLOAD_ALIGN          256U
/* More copies than this in a batch cost the GPU more than a wait costs the CPU. */
#define PS4_D3D11_MAX_STAGED_COPIES     32U
/* A submission keeps everything it uses resident. With more than this, it stops at the size
 * of a normal context, so that a batch cannot need most of the memory segment. */
#define PS4_D3D11_LARGE_BATCH_BYTES     (64U * 1024U * 1024U)
#define PS4_D3D11_VS_CACHE_SIZE         8U

#define PS4_D3D11_MAX_RTVS              8U
#define PS4_D3D11_MAX_VBS               32U
#define PS4_D3D11_MAX_CBS               PS4_GCN_LOGICAL_CBS
#define PS4_D3D11_MAX_SRVS              PS4_GCN_LOGICAL_SRVS
#define PS4_D3D11_MAX_SAMPLERS          PS4_GCN_LOGICAL_SAMPLERS
#define PS4_D3D11_MAX_UAVS              8U
#define PS4_D3D11_MAX_VIEWPORTS         16U
#define PS4_D3D11_MAX_SCISSORS          16U

#define PS4_D3D11_MAX_PATCHES_PER_CMD   64U
#define PS4_D3D11_MAX_ALLOCS_PER_CMD    64U
/* More waves can run at once only if the ring does not get larger than this. */
#define PS4_D3D11_SCRATCH_RING_BYTES    (32U * 1024U * 1024U)

#define PS4_D3D11_PAGE_SIZE             4096U
#define PS4_D3D11_SURFACE_ALIGN         256U

#define PS4_D3D11_MAX_TEXTURE3D_DIMENSION 2048U

static __inline UINT
Ps4AlignUpU32(UINT Value, UINT Alignment)
{
    if (Alignment <= 1U)
        return Value;
    return (Value + Alignment - 1U) & ~(Alignment - 1U);
}

static __inline SIZE_T
Ps4AlignUpSize(SIZE_T Value, SIZE_T Alignment)
{
    if (Alignment <= 1U)
        return Value;
    return (Value + Alignment - 1U) & ~(Alignment - 1U);
}

/*
 * Optional resource-level private driver data stored in WDDM shared resources
 * created by ps4d3d11.dll so cross-process pfnOpenResource can recover full
 * metadata even for non-BGRA8 formats.
 */
typedef struct _PS4_D3D11_SHARED_RESOURCE_DESC
{
    ULONG Magic;
    ULONG Version;
    ULONG ResourceDimension;
    ULONG DxgiFormat;
    ULONG Width;
    ULONG Height;
    ULONG Depth;
    ULONG MipLevels;
    ULONG ArraySize;
    ULONG RowPitch;
    ULONG ByteSize;
    ULONG Reserved;
} PS4_D3D11_SHARED_RESOURCE_DESC;

typedef struct _PS4_D3D11_ADAPTER
{
    D3D10DDI_HRTADAPTER hRTAdapter;
    UINT Interface;
    UINT Version;
    ULONG Fl11HardwareQualified;
    ULONG UmdFeatures; /* PS4GPU_UMD_FEATURE_* */
    D3DDDI_ADAPTERCALLBACKS AdapterCallbacks;
} PS4_D3D11_ADAPTER;

typedef struct _PS4_D3D11_SUBRESOURCE
{
    UINT Offset;
    UINT Width;
    UINT Height;
    UINT Depth;
    UINT RowPitch;
    UINT SlicePitch;
    UINT StencilOffset;     /* Zero if a stencil plane follows the depth plane. */
} PS4_D3D11_SUBRESOURCE;

/* A slice of a texture with a depth format in CPU memory. */
typedef struct _PS4_DEPTH_SLICE
{
    BYTE *Texels;           /* The depth plane if tiled, otherwise texels as D3D defines them. */
    BYTE *Stencil;          /* The stencil plane of a tiled slice, or NULL. */
    UINT RowPitch;
    UINT TexelBytes;
    BOOL Tiled;
    BOOL IsD24;
} PS4_DEPTH_SLICE;

typedef struct _PS4_D3D11_DYNAMIC_SLOT
{
    D3DKMT_HANDLE hAllocation;
    UINT64 LastQueuedBatch;
} PS4_D3D11_DYNAMIC_SLOT;

/* Memory that updates fill from the start. It starts again when the GPU has copied everything. */
typedef struct _PS4_D3D11_UPLOAD
{
    D3DKMT_HANDLE hAllocation;
    UINT Bytes;
    UINT Used;
    UINT64 LastQueuedBatch;
} PS4_D3D11_UPLOAD;

typedef struct _PS4_D3D11_RESOURCE
{
    D3D10DDI_HRTRESOURCE hRTResource;
    D3DKMT_HANDLE hKMResource;
    D3DKMT_HANDLE hAllocation;

    D3D10DDIRESOURCE_TYPE Dimension;
    UINT Usage;
    UINT BindFlags;
    UINT MapFlags;
    UINT MiscFlags;
    DXGI_FORMAT DxgiFormat;
    PS4_3D_FORMAT Ps4Format;
    UINT BytesPerPixel;
    UINT MsaaSamples;       /* Zero for the regular single-sample layout. */
    BOOL MsaaCenter;
    UINT MipLevels;
    UINT ArraySize;
    UINT SubresourceCount;
    UINT ByteSize;          /* Logical size (buffer byte width or total tex bytes) */
    UINT TotalAllocBytes;   /* Backing WDDM allocation byte size (page aligned) */
    UINT StructureByteStride; /* Structured buffer element stride (ByteStride from DDI) */
    BOOL IsPrimary;
    BOOL IsShared;
    BOOL IsOpened;
    BOOL HasSoftGpuPrivate;
    BOOL PitchAlignedForRtv;
    BOOL IsBlockCompressed;
    BOOL NativeMip2d;       /* Native mip chain with PS4_3D_SRV_FLAG_NATIVE_MIP2D views. */
    BOOL NativeMips;        /* Native mip chain with PS4_3D_SRV_FLAG_NATIVE_MIPS views. */
    BOOL BcTiled;
    BOOL BcExpanded;
    BOOL NativeDepth;       /* Native mip chains of the depth and the stencil plane. */
    BOOL DepthTiled;        /* Depth micro tiles, with float depth and a stencil plane for D24S8 and D32S8. */
    UINT HtileOffset;       /* Of the depth ranges behind the planes, or 0. */
    UINT HtileEpoch;        /* The ranges describe the planes if this equals that of the device. */
    BYTE *BcShadow;         /* Linear rows of blocks that the CPU maps while BcTiled is set. */
    FLOAT ResourceMinLod;

    /* Subresource layout table: uses InlineSubresource when SubresourceCount == 1 */
    PS4_D3D11_SUBRESOURCE InlineSubresource;
    PS4_D3D11_SUBRESOURCE *Subresources;

    /* Rename ring for WRITE_DISCARD and whole updates, oldest slot after the current one.
     * Slot 0 is the allocation of the runtime, the others are standalone. */
    BOOL DynamicRingEnabled;
    UINT DynamicSlotIndex;
    UINT DynamicSlotCount;
    UINT DynamicSlotCapacity;
    PS4_D3D11_DYNAMIC_SLOT *DynamicRing;    /* InlineRing or heap */
    PS4_D3D11_DYNAMIC_SLOT InlineRing[PS4_D3D11_DYNAMIC_RING_SIZE];

    /* Hazard tracking and CPU map state */
    D3DKMT_HANDLE hSoCursor; /* Dedicated to hAllocation; SO excludes renamed/shared buffers. */
    UINT SoStrideBytes;
    UINT64 LastQueuedBatch;
    BOOL IsMapped;
    UINT MapRefCount;
    UINT MappedSubresource;
    D3DKMT_HANDLE MappedAllocation;
    VOID *MappedPtr;
} PS4_D3D11_RESOURCE;

typedef struct _PS4_D3D11_RTV
{
    PS4_D3D11_RESOURCE *Resource;
    DXGI_FORMAT DxgiFormat;
    PS4_3D_FORMAT Ps4Format;
    D3D10DDIRESOURCE_TYPE Dimension;
    UINT MipSlice;
    UINT FirstArraySlice;
    UINT ArraySize;
    UINT FirstW;
    UINT WSize;
    UINT Subresource;
} PS4_D3D11_RTV;

typedef struct _PS4_D3D11_DSV
{
    PS4_D3D11_RESOURCE *Resource;
    DXGI_FORMAT DxgiFormat;
    PS4_3D_FORMAT Ps4Format;
    D3D10DDIRESOURCE_TYPE Dimension;
    UINT Flags;
    UINT MipSlice;
    UINT FirstArraySlice;
    UINT ArraySize;
    UINT Subresource;
} PS4_D3D11_DSV;

typedef struct _PS4_D3D11_SRV
{
    PS4_D3D11_RESOURCE *Resource;
    DXGI_FORMAT DxgiFormat;
    PS4_3D_FORMAT Ps4Format;
    D3D10DDIRESOURCE_TYPE Dimension;
    BOOL IsBuffer;
    BOOL IsRawBuffer;
    BOOL IsStructuredBuffer;
    UINT FirstElement;
    UINT NumElements;
    UINT ElementStride;
    UINT MostDetailedMip;
    UINT MipLevels;
    UINT FirstArraySlice;
    UINT ArraySize;
    UINT Subresource;
    UINT NativeSpan; /* Bytes of the levels and slices of a native mip chain, 0 if not computed. */
} PS4_D3D11_SRV;

typedef struct _PS4_D3D11_UAV
{
    PS4_D3D11_RESOURCE *Resource;
    DXGI_FORMAT DxgiFormat;
    PS4_3D_FORMAT Ps4Format;
    D3D10DDIRESOURCE_TYPE Dimension;
    BOOL IsBuffer;
    BOOL IsRawBuffer;
    BOOL IsStructuredBuffer;
    UINT BufferFlags;
    D3DKMT_HANDLE hCounterAllocation;
    UINT64 CounterLastQueuedBatch;
    UINT FirstElement;
    UINT NumElements;
    UINT ElementStride;
    UINT MipSlice;
    UINT FirstArraySlice;
    UINT ArraySize;
    UINT FirstW;
    UINT WSize;
    UINT Subresource;
} PS4_D3D11_UAV;

typedef struct _PS4_D3D11_ELEMENT_LAYOUT
{
    UINT NumElements;
    UINT64 LayoutHash;
    PS4_GCN_INPUT_ELEMENT Elements[PS4_GCN_MAX_INPUT_ELEMENTS];
} PS4_D3D11_ELEMENT_LAYOUT;

typedef struct _PS4_D3D11_SHADER_VARIANT
{
    BOOL Valid;
    PS4_GCN_STAGE LinkStage; /* Another stage than that of the shader: VS as ES or LS, tessellation. */
    UINT64 LinkLayoutHash;   /* The layout that a LinkStage variant shares with the next stage. */
    UINT64 LayoutHash;
    UINT64 CompileOptions;
    UINT ElementCount;
    PS4_GCN_INPUT_ELEMENT Elements[PS4_GCN_MAX_INPUT_ELEMENTS];
    D3DKMT_HANDLE hCodeAllocation;
    UINT CodeAllocBytes;
    UINT CodeSizeBytes;
    UINT PgmRsrc1;
    UINT PgmRsrc2;
    UINT ParamCount;
    UINT VsDistanceMasks;
    UINT PsInputEna;
    UINT PsInputCntl[PS4_GCN_MAX_INTERP_PARAMS];
    UCHAR ParamRegMap[PS4_GCN_MAX_INTERP_PARAMS];
    PS4_GCN_PS_LANES PsLanes;
    UCHAR CbSlots[PS4_GCN_PHYSICAL_CBS];
    UCHAR SrvSlots[PS4_GCN_PHYSICAL_SRVS];
    UCHAR TextureSrvDims[PS4_GCN_PHYSICAL_SRVS];
    UCHAR SamplerSlots[PS4_3D_MAX_PS_SAMPLERS];
    UINT UsesKill;
    UINT UsesVolumeMipLoads;
    UINT UsedUavCounterMask;
    UINT UsedUavMask;
    PS4_GCN_PS_UAV PsUavs[PS4_GCN_PHYSICAL_UAVS];
    UINT UsesDepthOut;
    UINT IteratesSamples;
    UINT ExportsSampleMask;
    UINT ForceEarlyDepthStencil;
    UINT ColorOutputMask;
    ULONG Mrt0Export;
    UINT UsesInstanceId;
    UINT ThreadGroupSize[3];
    UINT LdsBytes;
    UINT ScratchBytesPerWave; /* 0 if no register is spilled. */
    UINT64 LastQueuedBatch;
    BOOL SeparateSrvs;
} PS4_D3D11_SHADER_VARIANT;

/* The copy VS of a GS for one layer of targets that a draw cannot bind as layers. */
typedef struct _PS4_D3D11_LAYER_COPY
{
    struct _PS4_D3D11_LAYER_COPY *Next;
    UINT Layer;
    PS4_D3D11_SHADER_VARIANT CopyVs;
} PS4_D3D11_LAYER_COPY;

typedef struct _PS4_D3D11_SHADER
{
    PS4_GCN_STAGE Stage;
    BOOL IsSupportedStage; /* FALSE for a GS, HS or DS that the compiler rejects. */
    BOOL HasVertexInputs;

    UINT *CodeCopy;
    UINT CodeDwords;

    PS4_GCN_SIG_ENTRY InputSig[PS4_GCN_MAX_SIG_ENTRIES];
    UINT InputSigCount;
    PS4_GCN_SIG_ENTRY OutputSig[PS4_GCN_MAX_SIG_ENTRIES];
    UINT OutputSigCount;
    PS4_GCN_LINKAGE_SIGNATURE LinkageSignature;
    PS4_GCN_SO_ENTRY *SoEntries;
    UINT SoEntryCount;
    UINT SoStrideBytes[PS4_GCN_SO_SLOTS];
    UINT SoRasterizedStream;
    BOOL IsSoGeometry;
    struct _PS4_D3D11_SHADER *SoRasterGs; /* The same code without stream output, made on first use. */
    BOOL SoNeedsFullRecord; /* A VS that a plain point-list record cannot describe. */
    PS4_GCN_ADVANCED_STAGE_INFO AdvancedInfo;
    UINT InterfaceCount;         /* dynamic linkage slots, 0 if none */
    BOOL InterfacesBound;
    UINT InterfaceTableIds[PS4_GCN_MAX_INTERFACE_SLOTS];
    UINT InterfacePointerData[PS4_GCN_MAX_INTERFACE_SLOTS];

    /* Default compiled variant (used for PS and input-less VS) */
    PS4_D3D11_SHADER_VARIANT DefaultVariant;
    PS4_D3D11_SHADER_VARIANT PackedMrt0Variant;
    PS4_D3D11_SHADER_VARIANT DualSourceVariant;
    PS4_D3D11_SHADER_VARIANT PackedDualSourceVariant;
    PS4_D3D11_SHADER_VARIANT GsCopyVsVariant;
    PS4_GCN_POINT_GS_LAYOUT PointGsLayout;
    const struct _PS4_D3D11_SHADER *GsSource; /* The owner of the code of a rasterizing GS. */
    UINT GsStream;
    struct _PS4_D3D11_LAYER_COPY *LayerCopies; /* Made on first use. */

    /* Per-input-layout VS or per-export-layout PS variants. */
    PS4_D3D11_SHADER_VARIANT Variants[PS4_D3D11_VS_CACHE_SIZE];
    UINT NextEvictSlot;
} PS4_D3D11_SHADER;

/* What Ps4LinkDrawInterpolators returned for the shaders of a draw. */
typedef struct _PS4_D3D11_LINK
{
    UINT64 Epoch;                               /* Of PS4_D3D11_DEVICE.LinkEpoch. */
    const PS4_D3D11_SHADER *Vs, *Ds, *Gs;
    const PS4_D3D11_SHADER_VARIANT *ExportVar, *PsIn;
    PS4_D3D11_SHADER_VARIANT *PsOut;
    UINT Count;
    ULONG Controls[PS4_GCN_MAX_INTERP_PARAMS];
} PS4_D3D11_LINK;

typedef struct _PS4_D3D11_BLEND_TARGET
{
    BOOL BlendEnable;
    PS4_3D_BLEND_DESC Blend;
    ULONG ColorWriteMask;
} PS4_D3D11_BLEND_TARGET;

typedef struct _PS4_D3D11_BLEND_STATE
{
    BOOL AlphaToCoverage;
    PS4_D3D11_BLEND_TARGET Targets[PS4_D3D11_MAX_RTVS];
} PS4_D3D11_BLEND_STATE;

typedef struct _PS4_D3D11_DEPTH_STENCIL_STATE
{
    BOOL DepthEnable;
    BOOL DepthWrite;
    ULONG DepthFunc;
    BOOL StencilEnable;
    ULONG StencilReadMask;
    ULONG StencilWriteMask;
    PS4_3D_STENCIL_FACE FrontStencil;
    PS4_3D_STENCIL_FACE BackStencil;
} PS4_D3D11_DEPTH_STENCIL_STATE;

typedef struct _PS4_D3D11_RASTERIZER_STATE
{
    BOOL Wireframe;
    ULONG CullMode;
    BOOL FrontCounterClockwise;
    BOOL DepthClipEnable;
    BOOL ScissorEnable;
    INT DepthBias;
    FLOAT SlopeScaledDepthBias;
    FLOAT DepthBiasClamp;
} PS4_D3D11_RASTERIZER_STATE;

typedef struct _PS4_D3D11_SAMPLER_STATE
{
    PS4_3D_SAMPLER_DESC Desc;
} PS4_D3D11_SAMPLER_STATE;

typedef struct _PS4_D3D11_EVENT_BATCH
{
    struct _PS4_D3D11_EVENT_BATCH *Next;
    D3DKMT_HANDLE Allocation;
    UINT References;
    HRESULT Error;
} PS4_D3D11_EVENT_BATCH;

typedef struct _PS4_D3D11_QUERY
{
    D3D10DDI_QUERY Type;
    UINT MiscFlags;
    BOOL Active;
    BOOL Ended;
    PS4_D3D11_EVENT_BATCH *EventBatch;
    HRESULT EventError;
    UINT64 StartPrimitives;
    UINT64 StartVertices;
    UINT64 EndPrimitives;
    UINT64 EndVertices;
    UINT64 StartCsInvocations;
    UINT64 EndCsInvocations;
    LARGE_INTEGER Timestamp;
    UINT64 GpuTimestamp;
    ULONG StartResets; /* of the GFX engine, at Begin of a disjoint query */
    BOOL StartResetsKnown;
    BOOL Disjoint;      /* Fixed by the first answer after End. */
    BOOL DisjointKnown;
    struct _PS4_D3D11_QUERY *NextSampleQuery;
    UINT64 FirstSample;
    UINT64 EndSample;
    UINT64 FirstMissed;
    BOOL Missed; /* Not every draw has a sample. */
    UINT64 SamplesPassed;
    HRESULT SampleError;
    D3DKMT_HANDLE PredicateAllocation;
    UINT64 PredicateBatch;
    BOOL PredicateReady;
    PS4_3D_PIPELINE_SNAPSHOT PipelineTotals;
    UINT64 SoWritten;
    UINT64 SoNeeded;
} PS4_D3D11_QUERY;

typedef struct _PS4_D3D11_QUERY_PAGE
{
    struct _PS4_D3D11_QUERY_PAGE *Next;
    D3DKMT_HANDLE Allocation;
    UINT64 FirstSample;
    UINT64 Batch;
    UINT64 PredicateReadBatch;
    UINT Count;
    UINT NoPixelShaderSamples;
    UCHAR SoStreams[PS4_D3D11_PAGE_SIZE / sizeof(PS4_3D_SO_STATS_RESULT)]; /* Streams in each sample. */
    HRESULT Error;
} PS4_D3D11_QUERY_PAGE;

typedef struct _PS4_D3D11_QUERY_STREAM
{
    PS4_D3D11_QUERY *Queries;
    PS4_D3D11_QUERY_PAGE *Head, *Tail, *Spare;
    UINT ActiveQueries;
    UINT64 Samples;
    UINT64 Missed; /* Draws of the kinds that Ps4SampleQuery leaves out. */
} PS4_D3D11_QUERY_STREAM;

typedef struct _PS4_D3D11_VIDEO_DECODER
{
    D3D11_1DDI_VIDEO_DECODER_DESC Desc;
    D3D11_1DDI_VIDEO_DECODER_CONFIG Config;
    PS4KMT_UVD_DECODER Decoder;
    PS4_UVD_DXVA_SEQUENCE Sequence;
    UCHAR SequenceData[PS4_UVD_H264_SEQUENCE_BYTES];
    BYTE *PackedNv12;
    ULONG PackedNv12Bytes;
    D3D11_1DDI_HVIDEODECODEROUTPUTVIEW OutputView;
    BOOL Begun;
    HRESULT FrameResult;
} PS4_D3D11_VIDEO_DECODER;

typedef struct _PS4_D3D11_VIDEO_OUTPUT_VIEW
{
    D3D10DDI_HRESOURCE ResourceHandle;
    PS4_D3D11_RESOURCE *Resource;
    UINT Subresource;
    GUID DecodeProfile;
} PS4_D3D11_VIDEO_OUTPUT_VIEW;

typedef struct _PS4_D3D11_COMMAND_LIST
{
    UINT Dummy;
} PS4_D3D11_COMMAND_LIST;

typedef struct _PS4_D3D11_DEVICE
{
    PS4_D3D11_ADAPTER *Adapter;
    D3D10DDI_HRTDEVICE hRTDevice;
    D3D10DDI_HRTCORELAYER hRTCoreLayer;
    UINT Interface;
    UINT Version;
    UINT Flags;
    PS4_D3D11_RESOURCE_LIMITS Limits;

    D3DDDI_DEVICECALLBACKS KTCallbacks;
    D3D11DDI_CORELAYER_DEVICECALLBACKS UMCallbacks;
    const DXGI_DDI_BASE_CALLBACKS *DXGICallbacks;
    PPS4KMT_DEVICE UvdTransport;
    PS4_D3D11_VIDEO_DECODER *ActiveVideoDecoder;

    /* WDDM Node 0 context & active DMA command buffer */
    HANDLE hContext;
    BYTE *pCommandBuffer;
    UINT CommandBufferSize;
    UINT CommandOffset;
    D3DDDI_ALLOCATIONLIST *pAllocationList;
    UINT AllocationListSize;
    UINT AllocationCount;
    D3DDDI_PATCHLOCATIONLIST *pPatchLocationList;
    UINT PatchLocationListSize;
    UINT PatchLocationCount;
    /* The allocation list by handle, as chains of 1-based indices. */
    USHORT AllocationHeads[256];
    USHORT AllocationNext[SOFTGPU_CONTEXT_LARGE_ALLOCATIONS];
    UINT64 CurrentBatch;
    UINT64 QueuedBytes; /* resources that the queued commands use */
    UINT RenameBytes;   /* rename slots beyond the first PS4_D3D11_DYNAMIC_RING_SIZE */

    PS4_D3D11_EVENT_BATCH *QueuedEventBatch;
    PS4_D3D11_EVENT_BATCH *LastEventBatch;
    PS4_D3D11_EVENT_BATCH *SpareEventBatches;
    HRESULT LastEventError;

    /* Bound Output Merger targets */
    PS4_D3D11_RTV *Rtvs[PS4_D3D11_MAX_RTVS];
    UINT NumRtvs;
    PS4_D3D11_DSV *Dsv;

    /* Bound Shaders */
    PS4_D3D11_SHADER *Vs;
    PS4_D3D11_SHADER *Hs;
    PS4_D3D11_SHADER *Ds;
    PS4_D3D11_SHADER *Gs;
    PS4_D3D11_SHADER *Ps;
    PS4_D3D11_SHADER *Cs;

    PS4_D3D11_LINK Links[64];
    UINT64 LinkEpoch; /* Grows when a program goes away, as its address can come back. */
    BOOL DumpDraws;   /* PS4_D3D11_DXBC_DUMP_DIR */

    /* Bound Input Assembler state */
    PS4_D3D11_ELEMENT_LAYOUT *InputLayout;
    PS4_D3D11_RESOURCE *VertexBuffers[PS4_D3D11_MAX_VBS];
    UINT VertexStrides[PS4_D3D11_MAX_VBS];
    UINT VertexOffsets[PS4_D3D11_MAX_VBS];
    PS4_D3D11_RESOURCE *IndexBuffer;
    DXGI_FORMAT IndexFormat;
    UINT IndexOffset;
    D3D10_DDI_PRIMITIVE_TOPOLOGY Topology;

    /* Bound Constant Buffers, SRVs, Samplers, UAVs */
    PS4_D3D11_RESOURCE *VsConstantBuffers[PS4_D3D11_MAX_CBS];
    UINT VsConstantFirst[PS4_D3D11_MAX_CBS];
    UINT VsConstantCount[PS4_D3D11_MAX_CBS];
    PS4_D3D11_SRV *VsSrvs[PS4_D3D11_MAX_SRVS];
    PS4_D3D11_SAMPLER_STATE *VsSamplers[PS4_D3D11_MAX_SAMPLERS];
    PS4_D3D11_RESOURCE *PsConstantBuffers[PS4_D3D11_MAX_CBS];
    UINT PsConstantFirst[PS4_D3D11_MAX_CBS];
    UINT PsConstantCount[PS4_D3D11_MAX_CBS];
    PS4_D3D11_SRV *PsSrvs[PS4_D3D11_MAX_SRVS];
    PS4_D3D11_SAMPLER_STATE *PsSamplers[PS4_D3D11_MAX_SAMPLERS];
    PS4_D3D11_RESOURCE *CsConstantBuffers[PS4_D3D11_MAX_CBS];
    UINT CsConstantFirst[PS4_D3D11_MAX_CBS];
    UINT CsConstantCount[PS4_D3D11_MAX_CBS];
    PS4_D3D11_SRV *CsSrvs[PS4_D3D11_MAX_SRVS];
    PS4_D3D11_SAMPLER_STATE *CsSamplers[PS4_D3D11_MAX_SAMPLERS];
    PS4_D3D11_RESOURCE *GsConstantBuffers[PS4_D3D11_MAX_CBS];
    UINT GsConstantFirst[PS4_D3D11_MAX_CBS];
    UINT GsConstantCount[PS4_D3D11_MAX_CBS];
    PS4_D3D11_SRV *GsSrvs[PS4_D3D11_MAX_SRVS];
    PS4_D3D11_SAMPLER_STATE *GsSamplers[PS4_D3D11_MAX_SAMPLERS];
    PS4_D3D11_RESOURCE *HsConstantBuffers[PS4_D3D11_MAX_CBS];
    UINT HsConstantFirst[PS4_D3D11_MAX_CBS];
    UINT HsConstantCount[PS4_D3D11_MAX_CBS];
    PS4_D3D11_SRV *HsSrvs[PS4_D3D11_MAX_SRVS];
    PS4_D3D11_SAMPLER_STATE *HsSamplers[PS4_D3D11_MAX_SAMPLERS];
    PS4_D3D11_RESOURCE *DsConstantBuffers[PS4_D3D11_MAX_CBS];
    UINT DsConstantFirst[PS4_D3D11_MAX_CBS];
    UINT DsConstantCount[PS4_D3D11_MAX_CBS];
    PS4_D3D11_SRV *DsSrvs[PS4_D3D11_MAX_SRVS];
    PS4_D3D11_SAMPLER_STATE *DsSamplers[PS4_D3D11_MAX_SAMPLERS];
    PS4_D3D11_UAV *CsUavs[PS4_D3D11_MAX_UAVS];
    PS4_D3D11_UAV *PsUavs[PS4_D3D11_MAX_UAVS];

    /* Viewports and Scissor Rects */
    D3D10_DDI_VIEWPORT Viewports[PS4_D3D11_MAX_VIEWPORTS];
    UINT NumViewports;
    D3D10_DDI_RECT ScissorRects[PS4_D3D11_MAX_SCISSORS];
    UINT NumScissors;

    /* Bound Pipeline State Objects + embedded D3D11 defaults */
    PS4_D3D11_BLEND_STATE *BlendState;
    PS4_D3D11_BLEND_STATE DefaultBlendState;
    FLOAT BlendFactor[4];
    UINT SampleMask;

    PS4_D3D11_DEPTH_STENCIL_STATE *DepthStencilState;
    PS4_D3D11_DEPTH_STENCIL_STATE DefaultDepthStencilState;
    UINT StencilRef;

    PS4_D3D11_RASTERIZER_STATE *RasterizerState;
    PS4_D3D11_RASTERIZER_STATE DefaultRasterizerState;

    PS4_D3D11_SAMPLER_STATE DefaultSamplerState;

    /* Predication & Counters */
    PS4_D3D11_QUERY *PredicationQuery;   /* The GPU or Ps4PredicateAllows still has to decide. */
    PS4_D3D11_QUERY *PredicateSkipQuery; /* Predicated commands do nothing. */
    BOOL PredicateValue;
    BOOL HasGpuPredication;
    BOOL HasExperimentalPredication;
    BOOL HasMsaaRgba8;
    BOOL HasUvdDecode;
    BOOL HasExperimentalMsaaArray;
    BOOL HasExperimentalMsaaSrgb;
    BOOL HasExperimentalMsaaInteger;
    BOOL HasExperimentalMsaaFormats; /* Every Ps4WddmIsMsaaExtendedFormat. */
    BOOL HasExperimentalMsaaOpaqueFormats; /* Every Ps4WddmIsMsaaOpaqueFormat. */
    BOOL HasMsaaBgra8;
    BOOL HasExperimentalMsaaPackedColor;
    BOOL HasExperimentalMsaaColor64;
    BOOL HasExperimentalMsaaColor128;
    BOOL HasExperimentalMsaaColorNarrow;
    BOOL HasExperimentalMsaaCenter;
    BOOL HasGpuPredicatedMsaaResolve;
    BOOL HasExperimentalMsaaPerSample;
    BOOL HasExperimentalMsaaCoverage;
    BOOL HasExperimentalMsaaDepth;
    BOOL HasExperimentalMsaaDepthSrv;
    BOOL HasExperimentalMsaaD16Srv;
    BOOL HasExperimentalMsaaD32S8Srvs;
    BOOL HasExperimentalMsaaD24S8;
    BOOL HasExperimentalMsaaDepthCopy;
    BOOL HasMsaaTargets; /* PS4GPU_UMD_FEATURE_MSAA_TARGETS */
    BOOL HasGpuPredicatedClear;
    BOOL HasGpuPredicatedCopy;
    D3DKMT_HANDLE PredicateUpload;
    UINT PredicateUploadBytes;
    UINT64 PredicateUploadBatch;
    BOOL StageUpdates; /* UmdStagedUpdates */
    PS4_D3D11_UPLOAD Uploads[PS4_D3D11_UPLOAD_CHUNKS];
    UINT UploadIndex;
    UINT UploadBytes;  /* of all chunks */
    UINT StagedCopies; /* in StagedBatch */
    UINT64 StagedBatch;
    PS4_D3D11_QUERY_STREAM Occlusion, PipelineStats, Timestamps, SoStats;
    UINT ExperimentalTimestampHz;
    BOOL HasHardwarePipelineStats;
    BOOL HasExperimentalQuerySamples;
    BOOL HasSoStats;
    BOOL HasPrivateVsSrvs;
    BOOL HasExperimentalSrvExt;
    BOOL HasExperimentalPsUavs;
    BOOL HasPrivateSo;
    BOOL HasPrivateSoSlots;
    BOOL HasPrivatePointGs;
    BOOL HasPrivateGeometryGs;
    BOOL HasPrivateGsSo;
    BOOL HasPrivateDrawAuto;
    BOOL HasHardwareCompute;
    PS4_D3D11_SHADER *SoVariantVs;
    UINT SoVariantSlots;
    PS4_D3D11_SHADER_VARIANT SoVariant;
    PS4_D3D11_RESOURCE *SoTargets[PS4_GCN_SO_SLOTS];
    UINT SoOffsetBytes[PS4_GCN_SO_SLOTS];
    BOOL SoBatchQueued;
    HRESULT SoWriteError;
    UINT SlicePass; /* 1 + the layer of the record of a draw that takes one for each, else 0. */
    BOOL SoHalfDraw; /* Only the stream output of a draw in two records. */
    BOOL TrialDraw; /* E_NOTIMPL only sets TrialFailed; the caller draws in another way. */
    BOOL TrialFailed;
    PS4_D3D11_RESOURCE *DrawAutoSource;
    D3DKMT_HANDLE hPointGsRing;
    UINT PointGsRingBytes;
    UINT64 PointGsRingBatch;
    D3DKMT_HANDLE hTessRing; /* PS4_GFX7_TESS_RING_BYTES, shared by all draws. */
    D3DKMT_HANDLE hScratchRing; /* Shared by all draws and dispatches. */
    UINT ScratchRingBytes;
    UINT64 ScratchRingBatch;
    BOOL HasShaderScratch;
    BOOL HasDepthPlanes;    /* Records have DsvStencilOffset. */
    BOOL HasDepthMips;      /* PS4_3D_SRV_FLAG_NATIVE_MIPS views of depth planes. */
    BOOL HasHtile;          /* GfxHiZ: records may have PS4_3D_DRAW_HTILE. */
    UINT HtileEpoch;        /* From 1; changes if a batch is lost. */
    BOOL DepthInVram;       /* UmdDepthInVram: private depth textures prefer local memory. */
    BOOL HasTextureFormats; /* Textures of the PS4_DXGI_EXTRA formats can be read by shaders. */
    BOOL HasHardwareResourceMinLod;
    BOOL HasTessellation;
    BOOL HasTessellationGs; /* With a geometry shader or stream output behind it. */
    UINT64 TotalVertices;
    UINT64 TotalPrimitives;
    UINT64 TotalDraws;
    UINT64 TotalCsInvocations;
} PS4_D3D11_DEVICE;

/* Entry points exported via ps4d3d11.spec */
HRESULT APIENTRY
OpenAdapter10(
    D3D10DDIARG_OPENADAPTER *pOpenData);

HRESULT APIENTRY
OpenAdapter10_2(
    D3D10DDIARG_OPENADAPTER *pOpenData);

#ifdef __cplusplus
}
#endif
