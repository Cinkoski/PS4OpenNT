/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Fixture for the P43D record capture of the PS4 display miniport
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _In_reads_(n)
#define _Inout_
#define _Out_
#define _Out_writes_(count)
#define TRUE true
#define FALSE false
#define NTAPI
#define UNALIGNED
#define MAXULONG UINT32_MAX
#define MAXULONGLONG UINT64_MAX
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define FIELD_OFFSET(type, member) offsetof(type, member)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlCopyMemory(d, s, n) memcpy(d, s, n)
#define PsGetCurrentProcessId() NULL
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_INVALID_PARAMETER (-2)
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER (-4)
#define STATUS_INVALID_USER_BUFFER (-5)
#define STATUS_INVALID_HANDLE (-6)
#define STATUS_INVALID_BUFFER_SIZE (-7)
#define NT_SUCCESS(status) ((status) >= 0)
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

typedef bool BOOLEAN, *PBOOLEAN;
typedef void VOID, *PVOID, *HANDLE;
typedef unsigned char UCHAR, *PUCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, UINT, *PULONG;
typedef int32_t LONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef size_t SIZE_T;
typedef float FLOAT;
typedef int NTSTATUS;

#include <ps4/ps4_wddm_3d_ext.h>
#include <ps4/ps4_formats.h>
#include <ps4/ps4gfx7_mip.h>
#include <ps4/ps4gfx7_bc.h>

#define SOFTGPU_DEVICE_MAGIC 1U
#define SOFTGPU_KMD_DEVICE_MAGIC 2U
#define SOFTGPU_OPENALLOC_MAGIC 3U
#define PS4_HW_RING_NONE 0

typedef struct
{
    BOOLEAN ExperimentalSrvExtEnabled, ShaderScratchEnabled, ExperimentalPsUavsEnabled, ExperimentalMsaaArrayEnabled;
    BOOLEAN MsaaTargetsEnabled;
    BOOLEAN TextureFormatsEnabled;
    BOOLEAN DepthMipsEnabled;
    BOOLEAN HtileEnabled;
    BOOLEAN MsaaResolveProbePassed, MsaaDepthProbePassed, SeparateVsSrvsProbePassed;
    BOOLEAN CompiledVsSoProbePassed, MultiSlotSoProbePassed, GsSoProbePassed, SoStatsProbePassed;
    BOOLEAN DrawAutoProbePassed, TessProbePassed, TessGsProbePassed;
    BOOLEAN DrawPredicateProbePassed, DispatchPredicateProbePassed, ResourcePredicateProbePassed;
    BOOLEAN LinearCopyPredicateProbePassed, RectCopyPredicateProbePassed;
} PS4_GFX3D_STATE;
typedef struct { BOOLEAN Initialized; PS4_GFX3D_STATE Gfx3d; } PS4_HW_STATE, *PPS4_HW_STATE;
typedef struct
{
    BOOLEAN StartupDmaQuarantined;
    struct { BOOLEAN Enabled; } WddmDma;
    PS4_HW_STATE Hw;
} PS4GPU_CONTEXT, *PPS4GPU_CONTEXT;
typedef struct { ULONGLONG GpuMcAddr, Size; } PS4_GPU_ALLOC;
typedef struct { ULONG Magic; PVOID PlatformContext; SIZE_T FrameBufferSize; } SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct _SOFTGPU_KMD_DEVICE { ULONG Magic; PSOFTGPU_DEVICE Adapter; } SOFTGPU_KMD_DEVICE, *PSOFTGPU_KMD_DEVICE;
typedef struct
{
    ULONG Magic;
    PSOFTGPU_KMD_DEVICE Device;
    ULONG SegmentId;
    SIZE_T Size;
} SOFTGPU_OPENALLOC, *PSOFTGPU_OPENALLOC;
typedef struct { PVOID hDeviceSpecificAllocation; UINT WriteOperation; ULONGLONG Address; } DXGK_ALLOCATIONLIST;
typedef struct { UINT AllocationIndex, AllocationOffset, PatchOffset; } D3DDDI_PATCHLOCATIONLIST;
typedef struct
{
    const void *pCommand;
    UINT CommandLength;
    PVOID pDmaBuffer;
    UINT DmaSize;
    DXGK_ALLOCATIONLIST *pAllocationList;
    UINT AllocationListSize;
    D3DDDI_PATCHLOCATIONLIST *pPatchLocationListIn;
    UINT PatchLocationListInSize;
    D3DDDI_PATCHLOCATIONLIST *pPatchLocationListOut;
    UINT PatchLocationListOutSize;
    UINT MultipassOffset;
} DXGKARG_RENDER, *PDXGKARG_RENDER;

/* Paths that these cases do not reach. */
#define UNREACHED(name) static BOOLEAN name(const void *First, ...) \
    { fprintf(stderr, "unexpected call of " #name "\n"); exit(1); return First != NULL; }
UNREACHED(Ps4TranslateBo3dCmd)
UNREACHED(Ps4HwAcquireBoEx)
UNREACHED(Ps4HwReleaseBo)
UNREACHED(Ps4HwPrepareWaitGfxForSdma)
UNREACHED(Ps4Gfx3dVolumeBlitSpans)
UNREACHED(Ps4Gfx3dVolumeSrvSpan)
UNREACHED(Ps4Gfx3dMsaaSrvFormatQualified)
UNREACHED(Ps4Gfx3dMsaaArrayEnabled)
/* As on a console whose probes have not passed B8G8R8A8_SRGB. */
static BOOLEAN Ps4Gfx3dMsaaFormatQualified(const PS4_GFX3D_STATE *Gfx3d, ULONG Format)
{
    return Gfx3d != NULL && Format != PS4_3D_FMT_B8G8R8A8_SRGB;
}
static BOOLEAN Ps4Gfx3dMrtColorSpan(ULONG Format, ULONG Width, ULONG Height, ULONG Pitch, PULONGLONG Span)
{
    *Span = 0;
    return FALSE;
}
static NTSTATUS SoftGpuResolveRenderPlacement(PSOFTGPU_DEVICE Device, const DXGK_ALLOCATIONLIST *Allocation,
                                              const D3DDDI_PATCHLOCATIONLIST *Patch, PSOFTGPU_OPENALLOC Open,
                                              PULONGLONG Address)
{
    *Address = Allocation->Address + Patch->AllocationOffset;
    return STATUS_SUCCESS;
}

/* KMD implementation */

enum { Words = 8192 };
static UINT AllocationSize = 65536;
static ULONGLONG User[Words], Dma[Words];
static D3DDDI_PATCHLOCATIONLIST Patches[600], PatchesOut[600];
static UINT CommandBytes, PatchCount, WriteOperation;
static PS4GPU_CONTEXT Context;
static SOFTGPU_DEVICE Device = {SOFTGPU_DEVICE_MAGIC, &Context, 1U << 24};
static SOFTGPU_KMD_DEVICE KmdDevice = {SOFTGPU_KMD_DEVICE_MAGIC, &Device};

static PS4_WDDM_3D_CMD *BeginRecord(ULONG op)
{
    PS4_WDDM_3D_CMD *cmd = (PS4_WDDM_3D_CMD *)((PUCHAR)User + CommandBytes);

    memset(cmd, 0, sizeof(*cmd));
    cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    cmd->Size = sizeof(*cmd);
    cmd->Op = op;
    return cmd;
}

static void AddPatch(const void *address, UINT offset)
{
    Patches[PatchCount++] = (D3DDDI_PATCHLOCATIONLIST){0, offset, (UINT)((const UCHAR *)address - (PUCHAR)User)};
}

static PS4_3D_SRV_BINDING *AddSection(PS4_WDDM_3D_CMD *cmd, ULONG stage, ULONG first, ULONG count)
{
    PS4_3D_EXT_HEADER *header = (PS4_3D_EXT_HEADER *)(cmd + 1);
    PS4_3D_EXT_SECTION *section;
    PS4_3D_SRV_BINDING *srvs;
    ULONG i;

    if (cmd->Size == sizeof(*cmd))
    {
        *header = (PS4_3D_EXT_HEADER){PS4_3D_EXT_MAGIC, 0};
        cmd->Size += sizeof(*header);
    }
    section = (PS4_3D_EXT_SECTION *)((PUCHAR)cmd + cmd->Size);
    *section = (PS4_3D_EXT_SECTION){stage, first, count, 0};
    header->SectionCount++;
    srvs = (PS4_3D_SRV_BINDING *)(section + 1);
    cmd->Size += sizeof(*section) + count * sizeof(*srvs);
    for (i = 0; i < count; ++i)
    {
        /* A user-mode address must never survive the capture. */
        srvs[i] = (PS4_3D_SRV_BINDING){.Address = 0xdeadbeef00ULL, .Format = PS4_3D_FMT_R8G8B8A8_UNORM,
            .Width = 64, .Height = 4, .PitchBytes = 256, .ByteSize = 1024, .DepthOrArray = 1, .MipLevels = 1};
        AddPatch(&srvs[i].Address, 256 * i);
    }
    return srvs;
}

static NTSTATUS Render(void)
{
    SOFTGPU_OPENALLOC open = {SOFTGPU_OPENALLOC_MAGIC, &KmdDevice, 0, AllocationSize};
    DXGK_ALLOCATIONLIST allocation = {&open, WriteOperation, 0x100000};
    DXGKARG_RENDER render = {
        .pCommand = User, .CommandLength = CommandBytes, .pDmaBuffer = Dma, .DmaSize = sizeof(Dma),
        .pAllocationList = &allocation, .AllocationListSize = 1,
        .pPatchLocationListIn = Patches, .PatchLocationListInSize = PatchCount,
        .pPatchLocationListOut = PatchesOut, .PatchLocationListOutSize = RTL_NUMBER_OF(PatchesOut)};
    NTSTATUS status;

    memset(Dma, 0xcc, sizeof(Dma));
    status = Ps4RenderP43d(&Device, &KmdDevice, &render);
    if (NT_SUCCESS(status))
        CHECK(render.pDmaBuffer == (PUCHAR)Dma + CommandBytes &&
              render.pPatchLocationListOut == PatchesOut + PatchCount);
    return status;
}

/* A stream-output draw takes a statistics result only after its probe. */
static void TestSoStats(void)
{
    PS4_WDDM_3D_CMD *cmd;
    const UINT end = AllocationSize - (UINT)sizeof(PS4_3D_SO_STATS_RESULT);

    CommandBytes = PatchCount = 0;
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    CommandBytes = cmd->Size;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION_GS_SO;
    cmd->DrawFlags = PS4_3D_DRAW_SO_STATS;
    cmd->Topology = PS4_3D_TOPO_POINTLIST;
    cmd->VertexOrIndexCount = cmd->InstanceCount = 1;
    cmd->Vs.CodeSizeBytes = 256;
    cmd->Vs.PgmRsrc2 = 0x1f20;
    cmd->GsSo.RasterizedStream = 0xFFFFFFFFU;
    cmd->GsSo.Targets[0].Enabled = 1;
    cmd->GsSo.Targets[0].BufferBytes = 256;
    cmd->GsSo.Targets[0].StrideBytes = 16;
    AddPatch(&cmd->DstAddress, end);
    Context.Hw.Gfx3d.CompiledVsSoProbePassed = Context.Hw.Gfx3d.MultiSlotSoProbePassed =
        Context.Hw.Gfx3d.GsSoProbePassed = TRUE;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.SoStatsProbePassed = TRUE;
    CHECK(Render() == STATUS_INVALID_PARAMETER); /* The GPU writes the result. */
    WriteOperation = 1;
    CHECK(Render() == STATUS_SUCCESS && ((PS4_WDDM_3D_CMD *)Dma)->DstAddress == 0x100000 + end);
    Patches[0].AllocationOffset = end + 8;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[0].AllocationOffset = 4;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[0].AllocationOffset = 0;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION; /* Other draws have no such result. */
    CHECK(Render() == STATUS_INVALID_PARAMETER);
}

/* The scratch ring is written, whichever shaders use it, and has a gate of its own. */
static void TestScratch(void)
{
    const BOOLEAN srv_ext = Context.Hw.Gfx3d.ExperimentalSrvExtEnabled;
    const ULONG ops[] = {PS4_3D_OP_DRAW, PS4_3D_OP_DISPATCH};
    PS4_WDDM_3D_CMD *cmd;
    PS4_3D_SRV_BINDING *ring;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(ops); ++i)
    {
        CommandBytes = PatchCount = 0;
        WriteOperation = 1;
        cmd = BeginRecord(ops[i]);
        CommandBytes = cmd->Size;
        if (ops[i] == PS4_3D_OP_DRAW)
            cmd->Ps.PgmRsrc2 = PS4_3D_RSRC2_SCRATCH_EN;
        else
            cmd->Cs.PgmRsrc2 = PS4_3D_RSRC2_SCRATCH_EN;
        CHECK(Render() == STATUS_INVALID_PARAMETER); /* No ring. */
        ring = AddSection(cmd, PS4_3D_EXT_STAGE_SCRATCH, 0, 1);
        CommandBytes = cmd->Size;
        *ring = (PS4_3D_SRV_BINDING){.Address = 0xdeadbeef00ULL, .Flags = PS4_3D_SRV_FLAG_BUFFER,
                                     .Width = 2048, .ByteSize = 16 * 2048};
        Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = TRUE;
        Context.Hw.Gfx3d.ShaderScratchEnabled = FALSE;
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = FALSE;
        Context.Hw.Gfx3d.ShaderScratchEnabled = TRUE;
        CHECK(Render() == STATUS_SUCCESS);
        CHECK(Ps4WddmScratchRing((PS4_WDDM_3D_CMD *)Dma)->Address == 0x100000);
        Patches[0].AllocationOffset = AllocationSize - 16 * 2048;
        CHECK(Render() == STATUS_SUCCESS);
        Patches[0].AllocationOffset += 256;
        CHECK(Render() == STATUS_INVALID_PARAMETER);
        Patches[0].AllocationOffset = 128;
        CHECK(Render() == STATUS_INVALID_PARAMETER);
        Patches[0].AllocationOffset = 0;
        ring->ByteSize -= 2048;
        CHECK(Render() == STATUS_INVALID_PARAMETER); /* Less than one thread group. */
        ring->ByteSize += 2048;
        WriteOperation = 0;
        CHECK(Render() == STATUS_INVALID_PARAMETER);
        WriteOperation = 1;
        /* The gate of the ring does not open the SRV sections. */
        ring = NULL;
        cmd->Size = sizeof(*cmd);
        PatchCount = 0;
        AddSection(cmd, ops[i] == PS4_3D_OP_DRAW ? PS4_3D_EXT_STAGE_PS : PS4_3D_EXT_STAGE_CS, 16, 1);
        *AddSection(cmd, PS4_3D_EXT_STAGE_SCRATCH, 0, 1) = (PS4_3D_SRV_BINDING){
            .Flags = PS4_3D_SRV_FLAG_BUFFER, .Width = 1024, .ByteSize = 16 * 1024};
        CommandBytes = cmd->Size;
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = TRUE;
        CHECK(Render() == STATUS_SUCCESS);
    }
    Context.Hw.Gfx3d.ShaderScratchEnabled = FALSE;
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = srv_ext;
}

/* Several targets with samples need their gate; each gets a layout, a format check and a span. */
static void TestMsaaMrt(void)
{
    const PS4_GFX3D_STATE saved = Context.Hw.Gfx3d;
    const UINT old_size = AllocationSize;
    PS4_GFX7_MSAA_COLOR_LAYOUT layout, layout64;
    PS4_WDDM_3D_CMD *cmd, *out = (PS4_WDDM_3D_CMD *)Dma;

    CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 8, 4, &layout) &&
          Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 8, 8, &layout64));
    const UINT second = (layout64.AllocationBytes + 4095) & ~4095U;
    CommandBytes = PatchCount = 0;
    WriteOperation = 1;
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    CommandBytes = cmd->Size;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    cmd->RtvSampleCount = 8;
    cmd->RtvSampleMask = MAXULONG;
    cmd->Mrt.Rtvs[0] = (PS4_3D_RTV_BINDING){.Format = PS4_3D_FMT_R16G16B16A16_FLOAT, .Width = 137, .Height = 65,
                                            .PitchBytes = layout64.Color.Pitch * 8};
    cmd->Mrt.Rtvs[6] = (PS4_3D_RTV_BINDING){.Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 137, .Height = 65,
                                            .PitchBytes = layout.Color.Pitch * 4};
    AddPatch(&cmd->Mrt.Rtvs[0].Address, 0);
    AddPatch(&cmd->Mrt.Rtvs[6].Address, second);
    AllocationSize = second + layout.AllocationBytes;
    Context.Hw.Gfx3d.MsaaResolveProbePassed = TRUE;
    Context.Hw.Gfx3d.MsaaTargetsEnabled = FALSE;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.MsaaTargetsEnabled = TRUE;
    CHECK(Render() == STATUS_SUCCESS && out->RtvAddress == 0 && out->Mrt.Rtvs[0].Address == 0x100000 &&
          out->Mrt.Rtvs[6].Address == 0x100000 + second);
    --AllocationSize;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    ++AllocationSize;
    cmd->Mrt.Rtvs[6].Format = PS4_3D_FMT_B8G8R8A8_SRGB;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    cmd->Mrt.Rtvs[6].Format = PS4_3D_FMT_R16G16B16A16_FLOAT;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Mrt.Rtvs[6].Format = PS4_3D_FMT_R8G8B8A8_UNORM;
    cmd->Mrt.Rtvs[6].PitchBytes += 256;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Context.Hw.Gfx3d = saved;
    AllocationSize = old_size;
}

/* HTILE: its gate, its records, its place in the allocation, and that the GPU writes it. */
static void TestHtile(void)
{
    static const struct { ULONG Format, Width, Height, Pitch; ULONGLONG Offset, Bytes; } layouts[] = {
        {PS4_3D_FMT_D32_FLOAT, 1920, 1080, 7680, 7680 * 1080 + 0, 2048 * 1536 / 16},
        {PS4_3D_FMT_D16_UNORM, 1920, 1080, 3840, 3840 * 1080 + 0, 2048 * 1536 / 16},
        {PS4_3D_FMT_D24_UNORM_S8_UINT, 1920, 1080, 7680, 7680 * 1080 / 4 * 5, 2048 * 1536 / 16},
        {PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 1, 1, 256, 256 * 8 + 64 * 8, 16384},
        {PS4_3D_FMT_D32_FLOAT, 512, 512, 2048, 1 << 20, 16384},
        {PS4_3D_FMT_D32_FLOAT, 513, 513, 2304, 2304 * 520, 65536},
        {PS4_3D_FMT_D32_FLOAT, 4096, 4096, 16384, 1 << 26, 1 << 20},
        {PS4_3D_FMT_D32_FLOAT, 4097, 4096, 16640, 0, 0},
        {PS4_3D_FMT_D32_FLOAT, 65, 8, 256, 0, 0},
        {PS4_3D_FMT_D32_FLOAT, 8, 8, 240, 0, 0},
        {PS4_3D_FMT_D32_FLOAT, 0, 8, 256, 0, 0},
        {PS4_3D_FMT_R32_FLOAT, 64, 8, 256, 0, 0}};
    const UINT old_size = AllocationSize;
    ULONGLONG offset, bytes;
    PS4_WDDM_3D_CMD *cmd;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(layouts); ++i)
    {
        const BOOLEAN valid = Ps4WddmHtileLayout(layouts[i].Format, layouts[i].Width, layouts[i].Height,
                                                 layouts[i].Pitch, &offset, &bytes);

        CHECK(valid == (layouts[i].Bytes != 0));
        CHECK(!valid || (offset == ((layouts[i].Offset + 2047) & ~2047ULL) && bytes == layouts[i].Bytes));
    }

    CommandBytes = PatchCount = 0;
    WriteOperation = 1;
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    CommandBytes = cmd->Size;
    cmd->DrawFlags = PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_HTILE;
    cmd->DsvFormat = PS4_3D_FMT_D32_FLOAT;
    cmd->DsvWidth = cmd->DsvHeight = 64;
    cmd->DsvPitchBytes = 256;
    AddPatch(&cmd->DsvAddress, 4096);
    AllocationSize = 4096 + 16384 + 16384; /* 16 KB of depth, and one HTILE block. */
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.HtileEnabled = TRUE;
    CHECK(Render() == STATUS_SUCCESS && ((PS4_WDDM_3D_CMD *)Dma)->DsvAddress == 0x101000);
    --AllocationSize;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->DrawFlags &= ~PS4_3D_DRAW_HTILE;
    CHECK(Render() == STATUS_SUCCESS);
    WriteOperation = 0;
    CHECK(Render() == STATUS_SUCCESS); /* The depth is read-only. */
    ++AllocationSize;
    cmd->DrawFlags |= PS4_3D_DRAW_HTILE;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    WriteOperation = 1;
    Patches[0].AllocationOffset = 1024;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[0].AllocationOffset = 2048;
    CHECK(Render() == STATUS_SUCCESS);

    /* Only a clear resets, and only with HTILE. */
    cmd->DrawFlags |= PS4_3D_DRAW_HTILE_RESET;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Op = PS4_3D_OP_CLEAR_DSV;
    cmd->ClearFlags = PS4_3D_CLEAR_DEPTH;
    CHECK(Render() == STATUS_SUCCESS);
    cmd->DrawFlags = PS4_3D_DRAW_HTILE_RESET;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->DrawFlags = PS4_3D_DRAW_HTILE;
    cmd->DsvStencilOffset = 64;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->DsvStencilOffset = 0;
    cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
    CHECK(Render() != STATUS_SUCCESS);
    cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    cmd->Op = PS4_3D_OP_CLEAR_RTV;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Context.Hw.Gfx3d.HtileEnabled = FALSE;
    AllocationSize = old_size;
}

/* Images of the formats without hardware proof need their gate in every table, and are never written. */
static void TestTextureFormats(void)
{
    const BOOLEAN srv_ext = Context.Hw.Gfx3d.ExperimentalSrvExtEnabled;
    const PS4_3D_SRV_BINDING rgb32 = {.Format = PS4_3D_FMT_R32G32B32_FLOAT, .Width = 20, .Height = 2,
                                      .PitchBytes = 768, .DepthOrArray = 1, .MipLevels = 1};
    PS4_WDDM_3D_CMD *cmd;
    PS4_3D_SRV_BINDING *srv;
    ULONG i;

    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = TRUE;
    for (i = 0; i < 3; ++i)
    {
        CommandBytes = PatchCount = 0;
        cmd = BeginRecord(i == 2 ? PS4_3D_OP_DISPATCH : PS4_3D_OP_DRAW);
        CommandBytes = cmd->Size;
        if (i == 1)
        {
            srv = AddSection(cmd, PS4_3D_EXT_STAGE_PS, 16, 1);
            CommandBytes = cmd->Size;
            *srv = rgb32;
        }
        else
        {
            srv = &cmd->PsSrvs[3];
            *srv = rgb32;
            AddPatch(&srv->Address, 0);
        }
        Context.Hw.Gfx3d.TextureFormatsEnabled = FALSE;
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        Context.Hw.Gfx3d.TextureFormatsEnabled = TRUE;
        CHECK(Render() == STATUS_SUCCESS);
        srv->PitchBytes = 1024;
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        srv->Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS;
        srv->PitchBytes = PS4_3D_SRV_NATIVE_SLICES(0, 1);
        srv->ByteSize = 512;
        CHECK(Render() == STATUS_SUCCESS);
        srv->Flags = PS4_3D_SRV_FLAG_NATIVE_MIP2D;
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        srv->Flags = srv->ByteSize = 0;
        srv->PitchBytes = 256;
        srv->Format = PS4_3D_FMT_R8G8_B8G8_UNORM;
        CHECK(Render() == STATUS_SUCCESS);
        Context.Hw.Gfx3d.TextureFormatsEnabled = FALSE;
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        /* So do the mips of depth planes. */
        *srv = (PS4_3D_SRV_BINDING){.Format = PS4_3D_FMT_D32_FLOAT, .Width = 20, .Height = 2, .DepthOrArray = 1,
                                    .MipLevels = 2, .PitchBytes = PS4_3D_SRV_NATIVE_SLICES(0, 1), .ByteSize = 1536,
                                    .Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_DEPTH_1D_TILED};
        CHECK(Render() == STATUS_NOT_SUPPORTED);
        Context.Hw.Gfx3d.DepthMipsEnabled = TRUE;
        CHECK(Render() == STATUS_SUCCESS);
        Context.Hw.Gfx3d.DepthMipsEnabled = FALSE;
        /* A typed buffer has no gate. */
        *srv = (PS4_3D_SRV_BINDING){.Format = PS4_3D_FMT_R32G32B32_FLOAT, .Width = 4, .PitchBytes = 12, .ByteSize = 48,
                                    .Flags = PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER};
        CHECK(Render() == STATUS_SUCCESS);
    }
    PatchCount = 0;
    Context.Hw.Gfx3d.TextureFormatsEnabled = TRUE;
    cmd->CsUavs[0] = rgb32;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.TextureFormatsEnabled = FALSE;
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = srv_ext;
}

/* The UAVs of a pixel shader: written by the GPU, behind their own gate. */
static void TestPixelUavs(void)
{
    const BOOLEAN srv_ext = Context.Hw.Gfx3d.ExperimentalSrvExtEnabled;
    PS4_WDDM_3D_CMD *cmd;
    PS4_3D_SRV_BINDING *uav, saved;

    CommandBytes = PatchCount = 0;
    WriteOperation = 1;
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    cmd->Ps.CodeSizeBytes = 256;
    uav = AddSection(cmd, PS4_3D_EXT_STAGE_PS_UAV, 0, 2);
    CommandBytes = cmd->Size;
    PatchCount = 0;
    memset(uav, 0, 2 * sizeof(*uav));
    uav[1] = (PS4_3D_SRV_BINDING){.Address = 1, .Format = PS4_3D_FMT_R32_UINT, .Width = 16, .Height = 1,
        .PitchBytes = 4, .ByteSize = 64, .Flags = PS4_3D_SRV_FLAG_BUFFER, .DepthOrArray = 1, .MipLevels = 1};
    AddPatch(&uav[1].Address, 260);
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = FALSE; /* Not the gate of these views. */
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.ExperimentalPsUavsEnabled = TRUE;
    CHECK(Render() == STATUS_SUCCESS);
    CHECK(((PS4_3D_SRV_BINDING *)((PUCHAR)Dma + ((PUCHAR)&uav[1] - (PUCHAR)User)))->Address == 0x100000 + 260);
    CHECK(((PS4_3D_SRV_BINDING *)((PUCHAR)Dma + ((PUCHAR)&uav[0] - (PUCHAR)User)))->Address == 0);
    WriteOperation = 0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    WriteOperation = 1;
    Patches[0].AllocationOffset = 258;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[0].AllocationOffset = AllocationSize - 60;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[0].AllocationOffset = AllocationSize - 64;
    CHECK(Render() == STATUS_SUCCESS);
    saved = uav[1];
    uav[1].Flags = 0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    uav[1] = saved;
    uav[1].Width = 17;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    /* A texture covers whole rows of all its slices. */
    uav[1] = (PS4_3D_SRV_BINDING){.Address = 1, .Format = PS4_3D_FMT_R32_UINT, .Width = 16, .Height = 2,
        .PitchBytes = 256, .ByteSize = 256, .DepthOrArray = 2, .MipLevels = 1,
        .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY)};
    uav[0].Flags = PS4_3D_PS_UAV_NULL_IMAGE;
    Patches[0].AllocationOffset = AllocationSize - 1024;
    CHECK((AllocationSize & 255) == 0 && Render() == STATUS_SUCCESS);
    Patches[0].AllocationOffset += 256;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[0].AllocationOffset = 260;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    uav[0].Flags = 0;
    uav[1] = saved;
    cmd->Ps.CodeSizeBytes = 0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Context.Hw.Gfx3d.ExperimentalPsUavsEnabled = FALSE;
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = srv_ext;
}

/* A tessellation draw, with its ring in the same allocation as its programs. */
static void TestTess(void)
{
    enum { HS, DS, RING };
    const UINT ring = 0x10100;
    PS4_WDDM_3D_CMD *cmd;
    const PS4_WDDM_3D_CMD *copy = (const PS4_WDDM_3D_CMD *)Dma;
    UINT i;

    CommandBytes = PatchCount = 0;
    WriteOperation = 1;
    AllocationSize = ring + PS4_GFX7_TESS_RING_BYTES;
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    CommandBytes = cmd->Size;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    cmd->Topology = PS4_3D_TOPO_PATCHLIST;
    cmd->VertexOrIndexCount = 12;
    cmd->InstanceCount = 1;
    cmd->Vs.CodeSizeBytes = cmd->Tess.Hs.CodeSizeBytes = cmd->Tess.Ds.CodeSizeBytes = 256;
    cmd->Tess.Hs.PgmRsrc2 = cmd->Tess.Ds.PgmRsrc2 = 0xa0;
    cmd->Tess.Ds.PgmRsrc1 = 2UL << 24;
    cmd->Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    cmd->Tess.Config = Ps4WddmTessConfig(2, 1, 3, 3, 3);
    cmd->Tess.Ds.CodeAddress = 0xdeadbeef00ULL;
    cmd->IndexBufferAddress = 0xdeadbeef00ULL;
    AddPatch(&cmd->Tess.Hs.CodeAddress, 0x200);
    AddPatch(&cmd->Tess.Ds.CodeAddress, 0x300);
    AddPatch(&cmd->Tess.RingAddress, ring);
    AddPatch(&cmd->Vs.CodeAddress, 0x100);

    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.TessProbePassed = TRUE;
    CHECK(Render() == STATUS_SUCCESS);
    CHECK(copy->Vs.CodeAddress == 0x100100 && copy->Tess.Hs.CodeAddress == 0x100200 &&
          copy->Tess.Ds.CodeAddress == 0x100300 && copy->Tess.RingAddress == 0x100000 + ring &&
          !copy->IndexBufferAddress);
    CHECK(Ps4WddmValidTessDraw(copy));

    /* A missing patch leaves no address; the DMA path refuses the draw then. */
    PatchCount--;
    CHECK(Render() == STATUS_SUCCESS && !copy->Vs.CodeAddress && !Ps4WddmValidTessDraw(copy));
    PatchCount++;

    for (i = HS; i <= RING; ++i)
    {
        Patches[i].AllocationOffset += 0x80;
        CHECK(Render() == STATUS_INVALID_PARAMETER);
        Patches[i].AllocationOffset -= 0x80;
    }
    /* The whole ring has to be in the allocation, and the GPU writes it. */
    AllocationSize--;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    AllocationSize++;
    WriteOperation = 0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    WriteOperation = 1;
    cmd->Tess.RingBytes = 4096;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    cmd->DrawFlags = PS4_3D_DRAW_SO_STATS;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    /* An indexed indirect draw adds two buffers. */
    cmd->DrawFlags = PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDIRECT;
    cmd->VertexOrIndexCount = cmd->InstanceCount = 0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->IndirectBufferByteSize = 20;
    CHECK(Render() == STATUS_SUCCESS && !Ps4WddmValidTessDraw(copy));
    cmd->IndexBufferByteSize = 64;
    AddPatch(&cmd->IndexBufferAddress, 0x400);
    AddPatch(&cmd->IndirectBufferAddress, 0x500);
    CHECK(Render() == STATUS_SUCCESS && Ps4WddmValidTessDraw(copy));
    CHECK(copy->IndexBufferAddress == 0x100400 && copy->IndirectBufferAddress == 0x100500);
    Patches[PatchCount - 1].AllocationOffset = AllocationSize - 16;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    PatchCount -= 2;
    cmd->DrawFlags = cmd->IndirectBufferByteSize = cmd->IndexBufferByteSize = 0;
    cmd->VertexOrIndexCount = 12;
    cmd->InstanceCount = 1;
    /* Patches into bytes that another layout has as an address. */
    AddPatch(&cmd->IndexBufferAddress, 0);
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[PatchCount - 1].PatchOffset = PS4_3D_TESS_RING_PATCH_OFFSET(cmd) + 8;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    PatchCount--;
    /* HS and DS tables take addresses only from sections of their stage. */
    cmd->Tess.Flags = PS4_3D_TESS_VOLUME_MIPS << 1;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Tess.Flags = PS4_3D_TESS_TABLES;
    CHECK(Render() == STATUS_SUCCESS); /* All zero maps name entry 0. */
    cmd->Tess.Flags = PS4_3D_TESS_TABLES | PS4_3D_TESS_VOLUME_MIPS;
    CHECK(Render() == STATUS_SUCCESS);
    cmd->Tess.Flags = PS4_3D_TESS_TABLES;
    cmd->Tess.Ds.Bindings.Srvs[15] = PS4_3D_MAX_PS_SRVS;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Tess.Ds.Bindings.Srvs[15] = PS4_3D_GS_BINDING_UNUSED;
    cmd->Tess.Hs.Bindings.Cbs[13] = PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Tess.Hs.Bindings.Cbs[13] = PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS - 1;
    CHECK(Render() == STATUS_SUCCESS);
    AddSection(cmd, PS4_3D_EXT_STAGE_HS, 5, 1);
    AddSection(cmd, PS4_3D_EXT_STAGE_DS, 16, 1);
    CommandBytes = cmd->Size;
    CHECK(Render() == STATUS_SUCCESS);
    CHECK(Ps4WddmExtSrvs(Ps4WddmFirstExtSection(copy))->Address == 0x100000);
    cmd->Tess.Flags = PS4_3D_TESS_HS_TABLE;
    CHECK(Render() == STATUS_INVALID_PARAMETER); /* The DS map is not empty, and it has a section. */
    memset(&cmd->Tess.Ds.Bindings, 0, sizeof(cmd->Tess.Ds.Bindings));
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Tess.Flags = PS4_3D_TESS_TABLES;
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = FALSE;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = TRUE;
    cmd->Size = CommandBytes = sizeof(*cmd);
    cmd->Tess.Flags = 0;
    memset(&cmd->Tess.Hs.Bindings, 0, sizeof(cmd->Tess.Hs.Bindings));
    PatchCount -= 2;
    CHECK(Render() == STATUS_SUCCESS);
    /* A truncated record. */
    CommandBytes -= 8;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    CommandBytes += 8;
    CHECK(Render() == STATUS_SUCCESS);
}

/* Stream output from the DS: the patch moves behind the stream-output part of the record. */
static void TestTessSo(void)
{
    const UINT ring = 0x10100;
    const PS4_WDDM_3D_CMD *copy = (const PS4_WDDM_3D_CMD *)Dma;
    PS4_WDDM_3D_CMD *cmd;
    PS4_3D_TESS_DRAW *tess;

    CommandBytes = PatchCount = 0;
    WriteOperation = 1;
    AllocationSize = ring + PS4_GFX7_TESS_RING_BYTES;
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    tess = &cmd->TessGs.Tess;
    CommandBytes = cmd->Size;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS_SO;
    cmd->Topology = PS4_3D_TOPO_PATCHLIST;
    cmd->VertexOrIndexCount = 12;
    cmd->InstanceCount = 1;
    cmd->Vs.PgmRsrc2 = 0x20;
    cmd->Vs.CodeSizeBytes = tess->Hs.CodeSizeBytes = tess->Ds.CodeSizeBytes = 256;
    tess->Hs.PgmRsrc2 = 0xa0;
    tess->Ds.PgmRsrc2 = 0x1fa0;
    tess->Ds.PgmRsrc1 = 2UL << 24;
    tess->RingBytes = PS4_GFX7_TESS_RING_BYTES;
    tess->Config = Ps4WddmTessConfig(2, 1, 3, 3, 3);
    cmd->GsSo.RasterizedStream = 0xFFFFFFFFUL;
    cmd->GsSo.Targets[0].BufferBytes = 256;
    cmd->GsSo.Targets[0].StrideBytes = 16;
    cmd->GsSo.Targets[0].Enabled = 1;
    AddPatch(&cmd->Vs.CodeAddress, 0x100);
    AddPatch(&tess->Hs.CodeAddress, 0x200);
    AddPatch(&tess->Ds.CodeAddress, 0x300);
    AddPatch(&tess->RingAddress, ring);
    AddPatch(&cmd->GsSo.Targets[0].BufferAddress, 0x400);
    AddPatch(&cmd->GsSo.Targets[0].CursorAddress, 0x500);

    CHECK(Render() == STATUS_NOT_SUPPORTED); /* The probe of plain patches is not enough. */
    Context.Hw.Gfx3d.TessGsProbePassed = TRUE;
    CHECK(Render() == STATUS_SUCCESS && Ps4WddmValidTessDraw(copy) && Ps4WddmValidSoDraw(copy));
    CHECK(copy->TessGs.Tess.Ds.CodeAddress == 0x100300 && copy->TessGs.Tess.RingAddress == 0x100000 + ring &&
          copy->GsSo.Targets[0].BufferAddress == 0x100400);
    Context.Hw.Gfx3d.TessProbePassed = FALSE;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.TessProbePassed = TRUE;
    /* The DS of a draw without stream output takes the off-chip offset from another SGPR. */
    tess->Ds.PgmRsrc2 = 0xa0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    tess->Ds.PgmRsrc2 = 0x1fa0;
    AllocationSize--;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    AllocationSize++;
    WriteOperation = 0;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    WriteOperation = 1;
    CHECK(Render() == STATUS_SUCCESS);
}

/* The computed slots are those that a scan of every address in the record finds. */
static void TestPatchIndexes(void)
{
    static PS4_WDDM_3D_CMD Cmd;
    const struct { UINT First, Stride, Count; } Arrays[] = {
        { FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs[0].Address), sizeof(Cmd.VsCbs[0]), PS4_3D_MAX_VS_CBS },
        { FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs[0].Address), sizeof(Cmd.PsCbs[0]), PS4_3D_MAX_PS_CBS },
        { FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs[0].Address), sizeof(Cmd.PsSrvs[0]), PS4_3D_MAX_PS_SRVS },
        { FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address), sizeof(Cmd.CsUavs[0]), PS4_3D_MAX_CS_UAVS },
    };
    UINT offset, array, i, index, extended;

    for (offset = 0; offset < sizeof(Cmd) + 64; ++offset)
    {
        for (array = 0; array < RTL_NUMBER_OF(Arrays); ++array)
        {
            for (i = 0; i < Arrays[array].Count && offset != Arrays[array].First + i * Arrays[array].Stride; ++i)
                ;
            CHECK(Ps4BindingPatchIndex(offset, Arrays[array].First, Arrays[array].Stride, Arrays[array].Count,
                                       &index) == (i < Arrays[array].Count));
            CHECK(i == Arrays[array].Count || index == i);
        }
        for (extended = 0; extended < 2; ++extended)
        {
            Cmd.Version = extended ? PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS : 0;
            for (i = 0; i < Ps4WddmVbCount(&Cmd) &&
                        offset != PS4_3D_VB_PATCH_OFFSET(i) + FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address); ++i)
                ;
            CHECK(Ps4VbPatchIndex(&Cmd, offset, &index) == (i < Ps4WddmVbCount(&Cmd)));
            CHECK(i == Ps4WddmVbCount(&Cmd) || index == i);
        }
    }
}

int main(void)
{
    PS4_WDDM_3D_CMD *cmd, *next;
    PS4_3D_SRV_BINDING *vs, *ps, *cs, *copy, saved;
    D3DDDI_PATCHLOCATIONLIST swap;
    ULONG first, i;

    Context.WddmDma.Enabled = TRUE;
    TestPatchIndexes();

    /* Plain records keep working without the opt-in. */
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    cmd->PsSrvs[15] = (PS4_3D_SRV_BINDING){.Address = 1, .Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 64,
        .Height = 4, .PitchBytes = 256, .DepthOrArray = 1, .MipLevels = 1};
    AddPatch(&cmd->PsSrvs[15].Address, 512);
    CommandBytes = cmd->Size;
    CHECK(Render() == STATUS_SUCCESS && ((PS4_WDDM_3D_CMD *)Dma)->PsSrvs[15].Address == 0x100200);

    /* An extended draw between plain records, then a dispatch. */
    cmd = BeginRecord(PS4_3D_OP_DRAW);
    vs = AddSection(cmd, PS4_3D_EXT_STAGE_VS, 0, 2);
    ps = AddSection(cmd, PS4_3D_EXT_STAGE_PS, 16, 112);
    CommandBytes += cmd->Size;
    next = BeginRecord(PS4_3D_OP_DISPATCH);
    cs = AddSection(next, PS4_3D_EXT_STAGE_CS, 127, 1);
    CommandBytes += next->Size;
    CHECK(Render() == STATUS_NOT_SUPPORTED);
    Context.Hw.Gfx3d.ExperimentalSrvExtEnabled = TRUE;
    CHECK(Render() == STATUS_SUCCESS);
#define COPY(ptr) ((PS4_3D_SRV_BINDING *)((PUCHAR)Dma + ((PUCHAR)(ptr) - (PUCHAR)User)))
    CHECK(COPY(&vs[1])->Address == 0x100100 && COPY(cs)->Address == 0x100000 && COPY(cs)->Width == 64);
    for (i = 0; i < 112; ++i)
        CHECK(COPY(&ps[i])->Address == 0x100000 + 256 * i);

    /* The patch list has no order. An unpatched binding reads as unbound. */
    for (i = 0; i < PatchCount / 2; ++i)
    {
        swap = Patches[i];
        Patches[i] = Patches[PatchCount - 1 - i];
        Patches[PatchCount - 1 - i] = swap;
    }
    PatchCount--; /* PsSrvs[15] of the first record */
    CHECK(Render() == STATUS_SUCCESS && COPY(cs)->Address == 0x100000 && COPY(&ps[111])->Address == 0x106f00);
    CHECK(((PS4_WDDM_3D_CMD *)Dma)->PsSrvs[15].Address == 0);

    /* Spans are checked against the allocation, whatever ByteSize claims. */
    first = PatchCount;
    saved = *cs;
    AddPatch(&cs->Address, AllocationSize - 1024);
    CHECK(Render() == STATUS_SUCCESS);
    cs->Height = 5;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cs->Height = 4;
    cs->DepthOrArray = 2;
    cs->Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY);
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    *cs = saved;
    cs->PitchBytes = 128;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    *cs = saved;
    cs->Flags = PS4_3D_SRV_FLAG_BUFFER;
    cs->ByteSize = 1025;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    *cs = saved;
    Patches[first].AllocationOffset = 128;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[first].AllocationOffset = 0;
    Patches[first].PatchOffset += 8; /* Format and Width */
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    Patches[first].PatchOffset = CommandBytes - (UINT)sizeof(*cs) - (UINT)sizeof(PS4_3D_EXT_SECTION);
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    PatchCount = first;
    CHECK(Render() == STATUS_SUCCESS);

    /* Malformed records and layouts whose tables do not leave the room. */
    next->Size += 8;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    next->Size -= 8;
    CommandBytes -= 8;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    CommandBytes += 8;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    cmd->Op = PS4_3D_OP_CLEAR_RTV;
    CHECK(Render() == STATUS_INVALID_PARAMETER);
    cmd->Op = PS4_3D_OP_DRAW;
    copy = (PS4_3D_SRV_BINDING *)&((PS4_WDDM_3D_CMD *)User)->PsSrvs[15];
    CHECK(copy->Address == 1 && Render() == STATUS_SUCCESS);
    TestScratch();
    TestMsaaMrt();
    TestTextureFormats();
    TestHtile();
    TestPixelUavs();
    WriteOperation = 0;
    TestSoStats();
    TestTess();
    TestTessSo();
    puts("PASS: P43D records with SRV sections or tessellation are captured, zeroed, patched and span-checked");
    return 0;
}
